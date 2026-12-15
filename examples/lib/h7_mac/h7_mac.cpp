// Copyright 2026 Jeff Koftinoff <jeff.koftinoff@statusbar.com>
// SPDX-License-Identifier: MIT

/// The STM32H7's Ethernet MAC: see h7_mac.hpp. Register and descriptor bits
/// are from RM0433 Rev 9, chapter 58.

#include "h7_mac.hpp"

#include <soc.h>

#include <algorithm>
#include <cstdlib>
#include <system_error>
#include <utility>

#include <zephyr/kernel.h>

namespace h7 {

namespace {

constexpr int64_t NS_PER_SECOND = 1'000'000'000;

// Descriptor word 3, both directions (58.10.3, 58.10.4).
constexpr uint32_t DESC_OWN = 1U << 31;
constexpr uint32_t DESC_CTXT = 1U << 30;
constexpr uint32_t DESC_FD = 1U << 29;
constexpr uint32_t DESC_LD = 1U << 28;
// Receive: RDES3 read format, RDES3 and RDES1 write-back.
constexpr uint32_t RDES3_BUF1V = 1U << 24;
constexpr uint32_t RDES3_ES = 1U << 15;
constexpr uint32_t RDES3_PL = 0x7FFFU;
constexpr uint32_t RDES1_TD = 1U << 15;
constexpr uint32_t RDES1_TSA = 1U << 14;
// Transmit: TDES2 read format, TDES3 write-back.
constexpr uint32_t TDES2_TTSE = 1U << 30;
constexpr uint32_t TDES3_TTSS = 1U << 17;
constexpr uint32_t TDES3_ES = 1U << 15;

// ETH_MACSSIR: the sub-second increment, in ns with digital roll-over.
constexpr uint32_t MACSSIR_SSINC_SHIFT = 16;

// LAN8742A (and IEEE 802.3 clause 22) registers and bits.
constexpr uint32_t PHY_BMCR = 0;
constexpr uint32_t PHY_BSR = 1;
constexpr uint32_t PHY_PSCSR = 31;
constexpr uint16_t BMCR_RESET = 0x8000;
constexpr uint16_t BMCR_AUTONEG = 0x1000;
constexpr uint16_t BMCR_POWER_DOWN = 0x0800;
constexpr uint16_t BMCR_RESTART_AUTONEG = 0x0200;
constexpr uint16_t BSR_LINK = 0x0004;
constexpr uint16_t PSCSR_100 = 0x0008;
constexpr uint16_t PSCSR_FULL_DUPLEX = 0x0010;

// Bounds on the waits start() makes.
constexpr int RESET_WAIT_US = 100'000;
constexpr int PHY_RESET_WAIT_MS = 500;
constexpr int MDIO_WAIT_US = 10'000;
constexpr int CLOCK_WAIT_US = 1'000;

constexpr uint32_t RX_SLOTS = H7_MAC_RX_DESCRIPTORS;
constexpr uint32_t TX_SLOTS = H7_MAC_TX_DESCRIPTORS;
// The transmit tail pointer names the slot after the last one given: with
// every slot given it would name the oldest, and the DMA would see none.
constexpr uint32_t TX_ROOM = TX_SLOTS - 1;

template <typename T>
void count(std::atomic<T>& counter, T const by = 1)
{
    (void)counter.fetch_add(by, std::memory_order_relaxed);  // the old value is not wanted
}

template <typename T>
void raise_to(std::atomic<T>& counter, T const value)
{
    if (value > counter.load(std::memory_order_relaxed)) {
        counter.store(value, std::memory_order_relaxed);  // the owner is the only writer
    }
}

[[nodiscard]] auto address_of(void const volatile* const p) -> uint32_t
{
    return static_cast<uint32_t>(reinterpret_cast<uintptr_t>(p));
}

[[nodiscard]] auto stamp_of(uint32_t const seconds, uint32_t const nanoseconds) -> int64_t
{
    return (static_cast<int64_t>(seconds) * NS_PER_SECOND) + nanoseconds;
}

/// ETH_MACMDIOAR's CR field for an AHB clock of @p hz: MDC must stay at or
/// under 2.5 MHz (ST's HAL_ETH_SetMDIOClockRange).
[[nodiscard]] auto mdio_clock_range(uint32_t const hz) -> uint32_t
{
    struct Range
    {
        uint32_t below_hz;
        uint32_t cr;
    };
    constexpr std::array<Range, 5> ranges{
        {{35'000'000, ETH_MACMDIOAR_CR_DIV16},
         {60'000'000, ETH_MACMDIOAR_CR_DIV26},
         {100'000'000, ETH_MACMDIOAR_CR_DIV42},
         {150'000'000, ETH_MACMDIOAR_CR_DIV62},
         {250'000'000, ETH_MACMDIOAR_CR_DIV102}}};
    auto const found = std::ranges::find_if(ranges, [hz](Range const& r) { return hz < r.below_hz; });
    return found != ranges.end() ? found->cr : ETH_MACMDIOAR_CR_DIV124;
}

[[nodiscard]] auto encode(LinkState const& s) -> uint32_t
{
    return (s.up ? 1U : 0U) | (s.full_duplex ? 2U : 0U) | (static_cast<uint32_t>(s.mbps) << 16);
}

[[nodiscard]] auto decode(uint32_t const word) -> LinkState
{
    return LinkState{.up = (word & 1U) != 0, .full_duplex = (word & 2U) != 0, .mbps = static_cast<uint16_t>(word >> 16)};
}

/// Waits, bounded, for @p bits of @p reg to clear: start() only.
[[nodiscard]] auto wait_clear(uint32_t const volatile& reg, uint32_t const bits, int const limit_us) -> Status
{
    int waited = 0;
    while ((reg & bits) != 0 && waited < limit_us) {
        k_busy_wait(1);
        ++waited;
    }
    return (reg & bits) == 0 ? statusbar::success() : statusbar::failure(std::errc::timed_out);
}

}  // namespace

// ---------------------------------------------------------------- start

auto Mac::start(MacConfig const& config, h7_mac_memory const& memory, uint32_t const ahb_hz) -> Status
{
    config_ = config;
    memory_ = memory;
    ahb_hz_ = ahb_hz;
    auto status = reset_blocking();
    status = status.and_then([this] {
        configure();
        return configure_clock();
    });
    return status.and_then([this] {
        run();
        return phy_start_blocking();
    });
}

auto Mac::reset_blocking() noexcept -> Status
{
    ETH->DMAMR |= ETH_DMAMR_SWR;
    return wait_clear(ETH->DMAMR, ETH_DMAMR_SWR, RESET_WAIT_US);
}

void Mac::configure() noexcept
{
    configure_mac();
    configure_mtl();
    configure_dma();
    configure_rings();
    configure_filter();
}

void Mac::configure_mac() noexcept
{
    ETH->MACMDIOAR = mdio_clock_range(ahb_hz_);
    ETH->MAC1USTCR = (ahb_hz_ / 1'000'000U) - 1U;
    // 100 Mb/s full duplex until the PHY says otherwise; pad and CRC
    // stripped on receive; no checksum offload, no flow control.
    ETH->MACCR = ETH_MACCR_FES | ETH_MACCR_DM | ETH_MACCR_ACS | ETH_MACCR_CST;
    ETH->MACECR = 0;
    ETH->MACIER = 0;
}

void Mac::configure_mtl() noexcept
{
    // Store and forward both ways. On receive it is also errata 2.26.7's
    // answer: in threshold mode a context descriptor can carry a wrong
    // timestamp status.
    ETH->MTLTQOMR = (ETH->MTLTQOMR & ~(ETH_MTLTQOMR_TTC | ETH_MTLTQOMR_FTQ)) | ETH_MTLTQOMR_TSF;
    ETH->MTLRQOMR = (ETH->MTLRQOMR & ~(ETH_MTLRQOMR_RTC | ETH_MTLRQOMR_FEP | ETH_MTLRQOMR_FUP)) | ETH_MTLRQOMR_RSF;
}

void Mac::configure_dma() noexcept
{
    ETH->DMASBMR = ETH_DMASBMR_AAL | ETH_DMASBMR_FB;
    // Descriptors back to back, 16 octets each.
    ETH->DMACCR = ETH_DMACCR_DSL_0BIT;
    // Operate-on-second-packet stays off: errata 2.26.1 and 2.26.3 are
    // about OSP mode.
    ETH->DMACTCR = ETH_DMACTCR_TPBL_32PBL;
    ETH->DMACRCR = ETH_DMACRCR_RPBL_32PBL | ((H7_MAC_BUFFER_BYTES << ETH_DMACRCR_RBSZ_Pos) & ETH_DMACRCR_RBSZ);
    ETH->DMACIER = 0;
}

void Mac::configure_rings() noexcept
{
    configure_rx_ring();
    configure_tx_ring();
}

void Mac::configure_rx_ring() noexcept
{
    for (uint32_t i = 0; i < RX_SLOTS; ++i) {
        rearm(i);
    }
    rx_next_ = 0;
    ETH->DMACRDRLR = RX_SLOTS - 1;
    ETH->DMACRDLAR = address_of(memory_.rx_descriptors);
    // The receive tail names the last slot given, as ST's HAL does.
    ETH->DMACRDTPR = address_of(&memory_.rx_descriptors[RX_SLOTS - 1]);
}

void Mac::configure_tx_ring() noexcept
{
    for (uint32_t i = 0; i < TX_SLOTS; ++i) {
        memory_.tx_descriptors[i] = h7_mac_descriptor{};
    }
    tx_next_ = tx_oldest_ = tx_in_flight_ = 0;
    tx_slots_ = {};  // a reset's lost frames were kept first (keep_lost)
    ETH->DMACTDRLR = TX_SLOTS - 1;
    ETH->DMACTDLAR = address_of(memory_.tx_descriptors);
    ETH->DMACTDTPR = address_of(&memory_.tx_descriptors[0]);
}

void Mac::configure_filter() noexcept
{
    auto const& a = config_.address.value;
    ETH->MACA0HR = (uint32_t{a[5]} << 8) | a[4];
    ETH->MACA0LR = (uint32_t{a[3]} << 24) | (uint32_t{a[2]} << 16) | (uint32_t{a[1]} << 8) | a[0];
    ETH->MACHT0R = hash_[0];
    ETH->MACHT1R = hash_[1];
    // Unicast to us, broadcast, and multicast through the hash.
    ETH->MACPFR = ETH_MACPFR_HMC;
}

namespace {

/// The MACTSCR bits that pick the frames stamped (RM0433 Table 549).
/// SNAPTYPSEL 01 with TSEVNTENA set and TSMSTRENA clear stamps Sync,
/// Pdelay_Req and Pdelay_Resp of PTP carried in Ethernet, version 2.
[[nodiscard]] auto rx_stamp_bits(RxStamps const stamps) -> uint32_t
{
    if (stamps == RxStamps::all) {
        return ETH_MACTSCR_TSENALL;
    }
    return ETH_MACTSCR_TSIPENA | ETH_MACTSCR_TSVER2ENA | ETH_MACTSCR_TSEVNTENA | (1U << ETH_MACTSCR_SNAPTYPSEL_Pos);
}

}  // namespace

auto Mac::configure_clock() noexcept -> Status
{
    ETH->MACTSCR = ETH_MACTSCR_TSENA;
    nominal_addend_ = static_cast<uint32_t>((uint64_t{config_.ptp_hz} << 32) / ahb_hz_);
    write_increment();
    ETH->MACTSCR |= ETH_MACTSCR_TSADDREG;
    return wait_clear(ETH->MACTSCR, ETH_MACTSCR_TSADDREG, CLOCK_WAIT_US).and_then([this] {
        // Fine update, ns roll-over, and the received frames the config stamps.
        ETH->MACTSCR |= ETH_MACTSCR_TSCFUPDT | ETH_MACTSCR_TSCTRLSSR | rx_stamp_bits(config_.rx_stamps);
        ETH->MACSTSUR = 0;
        ETH->MACSTNUR = 0;
        ETH->MACTSCR |= ETH_MACTSCR_TSINIT;
        return wait_clear(ETH->MACTSCR, ETH_MACTSCR_TSINIT, CLOCK_WAIT_US);
    });
}

void Mac::write_increment() noexcept
{
    ETH->MACSSIR = static_cast<uint32_t>(NS_PER_SECOND / config_.ptp_hz) << MACSSIR_SSINC_SHIFT;
    ETH->MACTSAR = static_cast<uint32_t>(nominal_addend_ * rate_);
}

void Mac::run() noexcept
{
    // The DMA first, then the MAC (58.9.3): a MAC receiving with its DMA
    // stopped fills its FIFO.
    ETH->DMACTCR |= ETH_DMACTCR_ST;
    ETH->DMACRCR |= ETH_DMACRCR_SR;
    ETH->MACCR |= ETH_MACCR_TE | ETH_MACCR_RE;
}

auto Mac::mdio_blocking(uint32_t const reg, std::optional<uint16_t> const write) noexcept -> std::optional<uint16_t>
{
    mdio_begin(reg, write);
    auto const done = wait_clear(ETH->MACMDIOAR, ETH_MACMDIOAR_MB, MDIO_WAIT_US);
    if (!done) {
        return std::nullopt;
    }
    return static_cast<uint16_t>(ETH->MACMDIODR & 0xFFFFU);
}

auto Mac::phy_start_blocking() noexcept -> Status
{
    if (!mdio_blocking(PHY_BMCR, BMCR_RESET)) {
        return statusbar::failure(std::errc::io_error);
    }
    std::optional<uint16_t> bmcr = BMCR_RESET;
    for (int waited = 0; bmcr && (*bmcr & BMCR_RESET) != 0 && waited < PHY_RESET_WAIT_MS; ++waited) {
        k_busy_wait(1000);
        bmcr = mdio_blocking(PHY_BMCR, std::nullopt);
    }
    bmcr_ = BMCR_AUTONEG;
    auto const begun = mdio_blocking(PHY_BMCR, uint16_t{BMCR_AUTONEG | BMCR_RESTART_AUTONEG});
    return begun ? statusbar::success() : statusbar::failure(std::errc::io_error);
}

// ---------------------------------------------------------------- time

auto Mac::now_ns() const noexcept -> int64_t
{
    uint32_t const before = ETH->MACSTSR;
    uint32_t nanoseconds = ETH->MACSTNR;
    uint32_t const after = ETH->MACSTSR;
    if (after != before) {
        nanoseconds = ETH->MACSTNR;  // the second turned between the reads
    }
    return stamp_of(after, nanoseconds & 0x7FFF'FFFFU);
}

auto Mac::clock_busy() const noexcept -> bool
{
    return recovery_ != Recovery::None || (ETH->MACTSCR & (ETH_MACTSCR_TSUPDT | ETH_MACTSCR_TSADDREG | ETH_MACTSCR_TSINIT)) != 0;
}

auto Mac::step_clock(int64_t const delta_ns) noexcept -> Status
{
    if (clock_busy()) {
        return statusbar::failure(std::errc::device_or_resource_busy);
    }
    bool const subtract = delta_ns < 0;
    auto const magnitude = static_cast<uint64_t>(subtract ? -delta_ns : delta_ns);
    auto const nanoseconds = static_cast<uint32_t>(magnitude % NS_PER_SECOND);
    write_update(static_cast<uint32_t>(magnitude / NS_PER_SECOND), nanoseconds, subtract);
    return statusbar::success();
}

void Mac::write_update(uint32_t const seconds, uint32_t const nanoseconds, bool const subtract) noexcept
{
    // Subtracting, the field takes 1e9 less the ns, and never 0 (58.11.4): a
    // whole number of seconds is taken 1 ns further.
    uint32_t const field = subtract ? static_cast<uint32_t>(NS_PER_SECOND) - std::max(nanoseconds, 1U) : nanoseconds;
    ETH->MACSTSUR = seconds;
    ETH->MACSTNUR = field | (subtract ? ETH_MACSTNUR_ADDSUB : 0U);
    ETH->MACTSCR |= ETH_MACTSCR_TSUPDT;
}

auto Mac::set_rate(double const ratio) noexcept -> Status
{
    double const addend = static_cast<double>(nominal_addend_) * ratio;
    if (clock_busy()) {
        return statusbar::failure(std::errc::device_or_resource_busy);
    }
    if (!(addend > 0.0 && addend < 4294967295.0)) {
        return statusbar::failure(std::errc::result_out_of_range);
    }
    rate_ = ratio;
    write_addend(static_cast<uint32_t>(addend));
    return statusbar::success();
}

void Mac::write_addend(uint32_t const addend) noexcept
{
    ETH->MACTSAR = addend;
    ETH->MACTSCR |= ETH_MACTSCR_TSADDREG;
}

// ---------------------------------------------------------------- receive

void Mac::rearm(uint32_t const index) noexcept
{
    auto& d = memory_.rx_descriptors[index];
    d.word[0] = address_of(memory_.rx_buffers + (size_t{index} * H7_MAC_BUFFER_BYTES));
    d.word[1] = 0;
    d.word[2] = 0;
    __DMB();
    d.word[3] = DESC_OWN | RDES3_BUF1V;
}

auto Mac::rx_backlog_at_least(uint32_t const slots) const noexcept -> bool
{
    if (slots == 0 || slots > RX_SLOTS) {
        return slots == 0;
    }
    // The DMA fills the ring in order from rx_next_, so the descriptor
    // slots - 1 past it is filled only when all before it are.
    uint32_t const word3 = memory_.rx_descriptors[(rx_next_ + slots - 1) % RX_SLOTS].word[3];
    return (word3 & DESC_OWN) == 0;
}

auto Mac::next_received() noexcept -> Found
{
    uint32_t const word3 = memory_.rx_descriptors[rx_next_].word[3];
    if ((word3 & DESC_OWN) != 0) {
        return Found{};
    }
    if ((word3 & DESC_CTXT) != 0) {
        // A context descriptor with no frame before it: one written after a
        // dropped stamp (errata 2.26.8), found after its frame was taken.
        count(counters_.rx_stray_contexts);
        return Found{.frame = std::nullopt, .more = true, .slots = 1};
    }
    return take_frame(memory_.rx_descriptors[rx_next_].word[1], word3);
}

auto Mac::take_stamp(uint32_t const word1, uint32_t const word3) noexcept -> Stamp
{
    uint32_t const next3 = memory_.rx_descriptors[(rx_next_ + 1) % RX_SLOTS].word[3];
    bool const next_context = (next3 & (DESC_OWN | DESC_CTXT)) == DESC_CTXT;
    if ((word3 & DESC_LD) == 0 || (word1 & RDES1_TSA) == 0) {
        return Stamp{.kind = StampKind::None};
    }
    if ((word1 & RDES1_TD) != 0) {
        // Dropped in the MAC's queue: no stamp, and errata 2.26.8 says a
        // context descriptor may follow anyway; skip it if it is there.
        return Stamp{.kind = StampKind::Dropped, .slots = next_context ? 1U : 0U};
    }
    if ((next3 & DESC_OWN) != 0) {
        return Stamp{.kind = StampKind::Wait};  // the DMA has not written it yet
    }
    return next_context ? context_stamp() : Stamp{.kind = StampKind::None};
}

auto Mac::context_stamp() const noexcept -> Stamp
{
    auto const& context = memory_.rx_descriptors[(rx_next_ + 1) % RX_SLOTS];
    int64_t const at_mac = stamp_of(context.word[1], context.word[0]);
    return Stamp{.kind = StampKind::Taken, .slots = 1, .ns = at_mac - config_.rx_latency_ns};
}

auto Mac::take_frame(uint32_t const word1, uint32_t const word3) noexcept -> Found
{
    auto const stamp = take_stamp(word1, word3);
    if (stamp.kind == StampKind::Wait) {
        count(counters_.rx_context_waits);
        return Found{};
    }
    note_stamp(stamp.kind);
    bool const whole = (word3 & (DESC_FD | DESC_LD)) == (DESC_FD | DESC_LD) && (word3 & RDES3_ES) == 0;
    count(counters_.rx_errors, whole ? 0U : 1U);
    return Found{.frame = whole ? frame_at(word3, stamp) : std::nullopt, .more = true, .slots = 1 + stamp.slots};
}

void Mac::note_stamp(StampKind const kind) noexcept
{
    if (kind == StampKind::Dropped) {
        count(counters_.rx_stamp_dropped);
    }
    if (kind == StampKind::None) {
        count(counters_.rx_no_stamp);
    }
}

auto Mac::frame_at(uint32_t const word3, Stamp const& stamp) noexcept -> std::optional<ReceivedFrame>
{
    uint8_t const* const buffer = memory_.rx_buffers + (size_t{rx_next_} * H7_MAC_BUFFER_BYTES);
    size_t const length = std::min<size_t>(word3 & RDES3_PL, H7_MAC_BUFFER_BYTES);
    count(counters_.rx_frames);
    std::optional<int64_t> ns = stamp.kind == StampKind::Taken ? std::optional<int64_t>{stamp.ns} : std::nullopt;
    return ReceivedFrame{.octets = std::span<uint8_t const>{buffer, length}, .stamp_ns = ns};
}

void Mac::release(uint32_t const slots) noexcept
{
    for (uint32_t i = 0; i < slots; ++i) {
        rearm(rx_next_);
        rx_next_ = (rx_next_ + 1) % RX_SLOTS;
    }
    rx_released_ += slots;
}

void Mac::finish_receive() noexcept
{
    if (rx_released_ == 0) {
        return;
    }
    raise_to(counters_.rx_ring_peak, rx_released_);
    rx_released_ = 0;
    __DSB();
    ETH->DMACRDTPR = address_of(&memory_.rx_descriptors[(rx_next_ + RX_SLOTS - 1) % RX_SLOTS]);
}

// ---------------------------------------------------------------- send

auto Mac::tx_room() const noexcept -> uint32_t
{
    return TX_ROOM - tx_in_flight_;
}

auto Mac::can_send(size_t const length) noexcept -> Status
{
    if (length == 0 || length > H7_MAC_BUFFER_BYTES) {
        return statusbar::failure(std::errc::message_size);
    }
    if (tx_in_flight_ >= TX_ROOM || recovery_ != Recovery::None) {
        count(counters_.tx_ring_full);
        return statusbar::failure(std::errc::no_buffer_space);
    }
    return statusbar::success();
}

auto Mac::send(std::span<uint8_t const> const frame, uint32_t const tag, bool const stamp) noexcept -> Status
{
    Status ok = can_send(frame.size());
    if (ok) {
        uint8_t* const buffer = memory_.tx_buffers + (size_t{tx_next_} * H7_MAC_BUFFER_BYTES);
        std::ranges::copy(frame, buffer);
        give_tx(buffer, static_cast<uint32_t>(frame.size()), stamp);
        advance_tx(tag, stamp, {});
    }
    return ok;
}

auto Mac::send(statusbar::mem::PoolBlock frame, uint32_t const tag, bool const stamp) noexcept -> Status
{
    if (config_.send_blocks == nullptr || !frame.is_from(*config_.send_blocks)) {
        count(counters_.tx_errors);
        return statusbar::failure(std::errc::invalid_argument);
    }
    Status ok = can_send(frame.size());
    if (ok) {
        give_tx(frame.bytes().data(), static_cast<uint32_t>(frame.size()), stamp);
        advance_tx(tag, stamp, std::move(frame));
    }
    return ok;
}

void Mac::give_tx(uint8_t const* const buffer, uint32_t const length, bool const stamp) noexcept
{
    auto& d = memory_.tx_descriptors[tx_next_];
    d.word[0] = address_of(buffer);
    d.word[1] = 0;
    d.word[2] = length | (stamp ? TDES2_TTSE : 0U);
    __DMB();
    d.word[3] = DESC_OWN | DESC_FD | DESC_LD | length;
}

void Mac::advance_tx(uint32_t const tag, bool const stamp, statusbar::mem::PoolBlock frame) noexcept
{
    tx_slots_[tx_next_] = TxSlot{.tag = tag, .stamped = stamp, .frame = std::move(frame)};
    tx_next_ = (tx_next_ + 1) % TX_SLOTS;
    raise_to(counters_.tx_ring_peak, ++tx_in_flight_);
    __DSB();
    ETH->DMACTDTPR = address_of(&memory_.tx_descriptors[tx_next_]);
}

auto Mac::take_sent() noexcept -> std::optional<SentFrame>
{
    if (tx_lost_taken_ < tx_lost_count_) {
        return take_lost();
    }
    return take_finished();
}

/// The oldest frame in flight, when the DMA has finished with it.
auto Mac::take_finished() noexcept -> std::optional<SentFrame>
{
    uint32_t const word3 = memory_.tx_descriptors[tx_oldest_].word[3];
    if (tx_in_flight_ == 0 || (word3 & DESC_OWN) != 0) {
        return std::nullopt;
    }
    SentFrame const sent = sent_at(tx_oldest_, word3);
    retire_oldest();
    count(sent.error ? counters_.tx_errors : counters_.tx_frames);
    return sent;
}

void Mac::retire_oldest() noexcept
{
    tx_slots_[tx_oldest_] = TxSlot{};
    tx_oldest_ = (tx_oldest_ + 1) % TX_SLOTS;
    --tx_in_flight_;
}

auto Mac::sent_at(uint32_t const index, uint32_t const word3) const noexcept -> SentFrame
{
    auto const& d = memory_.tx_descriptors[index];
    TxSlot const& slot = tx_slots_[index];
    bool const stamped = slot.stamped && (word3 & TDES3_TTSS) != 0;
    auto const stamp = stamped ? std::optional<int64_t>{stamp_of(d.word[1], d.word[0]) + config_.tx_latency_ns} : std::nullopt;
    return SentFrame{.tag = slot.tag, .stamp_ns = stamp, .error = (word3 & TDES3_ES) != 0};
}

/// The oldest frame a reset lost; counted when it was lost.
auto Mac::take_lost() noexcept -> SentFrame
{
    SentFrame const lost = tx_lost_[tx_lost_taken_++];
    if (tx_lost_taken_ == tx_lost_count_) {
        tx_lost_taken_ = tx_lost_count_ = 0;
    }
    return lost;
}

/// The frames in flight, counted as errors and kept for reclaim() before a
/// reset forgets them, so a stamp asked for is known not to come. Their
/// blocks go back to their pools when the slots are cleared, the DMA reset
/// by then. reclaim() runs every wake, before service(), so the last
/// reset's are given back before the next reset can begin.
void Mac::keep_lost() noexcept
{
    count(counters_.tx_errors, tx_in_flight_);
    for (uint32_t i = 0; i < tx_in_flight_ && tx_lost_count_ < TX_SLOTS; ++i) {
        TxSlot const& slot = tx_slots_[(tx_oldest_ + i) % TX_SLOTS];
        tx_lost_[tx_lost_count_++] = SentFrame{.tag = slot.tag, .stamp_ns = std::nullopt, .error = true};
    }
}

// ---------------------------------------------------------------- service

void Mac::service(uint32_t const phy_every) noexcept
{
    if (recovery_ != Recovery::None) {
        service_recovery();
        return;
    }
    service_dma();
    service_mdio(phy_every);
}

void Mac::service_dma() noexcept
{
    uint32_t const status = ETH->DMACSR;
    if ((status & ETH_DMACSR_RBU) != 0) {
        // The receive DMA found no descriptor of its own and stopped: the
        // tail pointer, written again, starts it.
        count(counters_.rx_suspends);
        ETH->DMACRDTPR = address_of(&memory_.rx_descriptors[(rx_next_ + RX_SLOTS - 1) % RX_SLOTS]);
    }
    ETH->DMACSR = status;  // each status bit is cleared by writing it back
    count_mtl_drops();
    begin_recovery_if((status & ETH_DMACSR_FBE) != 0);
}

void Mac::count_mtl_drops() noexcept
{
    uint32_t const mtl = ETH->MTLRQMPOCR;  // cleared by the read
    count(counters_.mtl_missed, static_cast<uint32_t>((mtl & ETH_MTLRQMPOCR_MISPKTCNT) >> ETH_MTLRQMPOCR_MISPKTCNT_Pos));
    count(counters_.mtl_overflow, static_cast<uint32_t>(mtl & ETH_MTLRQMPOCR_OVFPKTCNT));
}

void Mac::begin_recovery_if(bool const bus_error) noexcept
{
    if (!bus_error) {
        return;
    }
    // Errata 2.26.2 and 2.26.12: after a fatal bus error the receive DMA
    // may not restart, so the whole peripheral is reset and set up again.
    // The PTP clock goes on from the time it had.
    count(counters_.bus_errors);
    resume_ns_ = now_ns();
    recovery_ = Recovery::Resetting;
    ETH->DMAMR |= ETH_DMAMR_SWR;
}

void Mac::service_recovery() noexcept
{
    if ((ETH->DMAMR & ETH_DMAMR_SWR) != 0) {
        return;  // the reset is not done: look again next call
    }
    count(counters_.resets);
    keep_lost();  // what was in flight is lost
    configure();
    resume_clock();
    run();
}

void Mac::resume_clock() noexcept
{
    // The reset cleared the clock's set-up: it is made again without
    // waiting, and the waits of configure_clock() are the next calls'
    // clock_busy().
    ETH->MACTSCR = ETH_MACTSCR_TSENA | ETH_MACTSCR_TSCFUPDT | ETH_MACTSCR_TSCTRLSSR | rx_stamp_bits(config_.rx_stamps);
    write_increment();
    ETH->MACSTSUR = static_cast<uint32_t>(resume_ns_ / NS_PER_SECOND);
    ETH->MACSTNUR = static_cast<uint32_t>(resume_ns_ % NS_PER_SECOND);
    ETH->MACTSCR |= ETH_MACTSCR_TSINIT | ETH_MACTSCR_TSADDREG;
    recovery_ = Recovery::None;
}

// ---------------------------------------------------------------- PHY

void Mac::mdio_begin(uint32_t const reg, std::optional<uint16_t> const write) noexcept
{
    uint32_t const op = write ? ETH_MACMDIOAR_MOC_WR : ETH_MACMDIOAR_MOC_RD;
    if (write) {
        ETH->MACMDIODR = *write;
    }
    uint32_t const keep = ETH->MACMDIOAR & ETH_MACMDIOAR_CR;
    ETH->MACMDIOAR =
        keep | (uint32_t{config_.phy_address} << ETH_MACMDIOAR_PA_Pos) | (reg << ETH_MACMDIOAR_RDA_Pos) | op | ETH_MACMDIOAR_MB;
}

void Mac::request_phy_power(bool const on) noexcept
{
    power_request_.store(on ? 1 : 0, std::memory_order_relaxed);
}

void Mac::service_mdio(uint32_t const phy_every) noexcept
{
    if (mdio_ != Mdio::Idle) {
        if ((ETH->MACMDIOAR & ETH_MACMDIOAR_MB) == 0) {
            mdio_collect(static_cast<uint16_t>(ETH->MACMDIODR & 0xFFFFU));
        }
        return;
    }
    if (++mdio_calls_ >= phy_every) {
        mdio_calls_ = 0;
        mdio_next();
    }
}

void Mac::mdio_next() noexcept
{
    int const power = power_request_.exchange(-1, std::memory_order_relaxed);
    if (power < 0) {
        mdio_ = Mdio::ReadStatus;
        mdio_begin(PHY_BSR, std::nullopt);
        return;
    }
    // Powered down the PHY drops the link; powered up it negotiates again.
    bmcr_ = power != 0 ? uint16_t{BMCR_AUTONEG | BMCR_RESTART_AUTONEG} : uint16_t{BMCR_POWER_DOWN};
    mdio_ = Mdio::WritePower;
    mdio_begin(PHY_BMCR, bmcr_);
}

void Mac::mdio_collect(uint16_t const value) noexcept
{
    switch (mdio_) {
        case Mdio::ReadStatus:
            // The link bit latches low: the second read is the link now.
            mdio_ = Mdio::ReadStatusAgain;
            mdio_begin(PHY_BSR, std::nullopt);
            return;
        case Mdio::ReadStatusAgain:
            mdio_after_status(value);
            return;
        case Mdio::ReadSpeed:
            apply_link(LinkState{
                .up = true,
                .full_duplex = (value & PSCSR_FULL_DUPLEX) != 0,
                .mbps = (value & PSCSR_100) != 0 ? uint16_t{100} : uint16_t{10}});
            mdio_ = Mdio::Idle;
            return;
        default:
            mdio_ = Mdio::Idle;
            return;
    }
}

void Mac::mdio_after_status(uint16_t const status) noexcept
{
    if ((status & BSR_LINK) != 0) {
        mdio_ = Mdio::ReadSpeed;
        mdio_begin(PHY_PSCSR, std::nullopt);
        return;
    }
    apply_link(LinkState{});
    mdio_ = Mdio::Idle;
}

void Mac::apply_link(LinkState const state) noexcept
{
    LinkState const was = link();
    if (state.up != was.up) {
        count(state.up ? counters_.link_ups : counters_.link_downs);
    }
    if (state.up && (state.mbps != was.mbps || state.full_duplex != was.full_duplex)) {
        set_mac_speed(state);
    }
    link_word_.store(encode(state), std::memory_order_relaxed);
}

void Mac::set_mac_speed(LinkState const state) noexcept
{
    // The link has just come up, so nothing is in flight: the MAC is
    // stopped while its speed and duplex change (58.9.5).
    uint32_t const keep = ETH->MACCR & ~(ETH_MACCR_FES | ETH_MACCR_DM | ETH_MACCR_TE | ETH_MACCR_RE);
    ETH->MACCR = keep;
    uint32_t const speed = (state.mbps == 100 ? ETH_MACCR_FES : 0U) | (state.full_duplex ? ETH_MACCR_DM : 0U);
    ETH->MACCR = keep | speed | ETH_MACCR_TE | ETH_MACCR_RE;
}

auto Mac::link() const noexcept -> LinkState
{
    return decode(link_word_.load(std::memory_order_relaxed));
}

// ---------------------------------------------------------------- filter

void Mac::pass_all_multicast() noexcept
{
    ETH->MACPFR |= ETH_MACPFR_PM;
}

void Mac::add_multicast(Eui48 const& group) noexcept
{
    // The DWMAC's bin: the top six bits of the bit-reversed CRC-32 of the
    // address (Zephyr's eth_stm32_mcast_filter, Linux's dwmac4).
    uint32_t crc = 0xFFFF'FFFFU;
    for (uint8_t const octet : group.value) {
        crc ^= octet;
        for (int bit = 0; bit < 8; ++bit) {
            crc = (crc >> 1) ^ (0xEDB8'8320U & (0U - (crc & 1U)));
        }
    }
    uint32_t const bin = __RBIT(~crc) >> 26;
    hash_[bin / 32] |= 1U << (bin % 32);
    ETH->MACHT0R = hash_[0];
    ETH->MACHT1R = hash_[1];
}

}  // namespace h7
