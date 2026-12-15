// Copyright 2026 Jeff Koftinoff <jeff.koftinoff@statusbar.com>
// SPDX-License-Identifier: MIT
#pragma once

/// The STM32H7's Ethernet MAC, driven from one thread with no interrupts.
///
/// One owner calls everything here, on each wake of its timer: it reads the
/// PTP clock, collects sent frames (reclaim), takes received frames
/// (receive), sends, and lets the driver look after its link and its faults
/// (service). Nothing here waits after start(): a full ring is a counted
/// drop, an MDIO read is begun on one call and collected on a later one, and
/// a clock adjustment the MAC is still applying is refused until it is done.
///
/// Receive timestamps come from the context descriptor the DMA writes after
/// a stamped frame, and only once the DMA has written it back and given it
/// up (OWN clear, CTXT set): ST's HAL took the slot while the DMA still
/// owned it, so a frame could carry a buffer address or a stamp from the
/// ring's last lap. The errata sheet's points this driver answers are in
/// docs/OWN_ETHERNET_DRIVER.md.
///
/// Reading the counters and the link from another thread is safe: they are
/// atomics. Nothing else may be called from another thread.

#include "h7_mac_board.h"
#include "statusbar/ieee/ieee_ethernet.hpp"
#include "statusbar/mem/mem_pools.hpp"
#include "statusbar/status/status.hpp"

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

namespace h7 {

using statusbar::Status;
using statusbar::ieee::Eui48;

/// Which received frames the MAC stamps.
enum class RxStamps : uint8_t
{
    /// Every frame: each takes a second descriptor for its stamp, so the
    /// ring holds half as many frames. For the bench, which times streams.
    all,
    /// gPTP's event messages only (Sync, Pdelay_Req, Pdelay_Resp): the
    /// stamps gPTP uses, and one descriptor for any other frame.
    ptp_events,
};

struct MacConfig
{
    Eui48 address{};
    RxStamps rx_stamps{RxStamps::all};
    /// The PHY's latency each way, taken off receive stamps and added to
    /// send stamps, so the stamps are at the wire.
    int64_t rx_latency_ns{0};
    int64_t tx_latency_ns{0};
    /// The PHY's MDIO address.
    uint8_t phy_address{0};
    /// The PTP clock's nominal rate: each of its steps is 1e9 / ptp_hz ns.
    uint32_t ptp_hz{100'000'000};
    /// The pools whose blocks send() hands to the DMA where they are: in
    /// memory the DMA reads and the CPU does not cache (H7_MAC_DMA_MEMORY),
    /// and outliving the MAC. None: only copied frames are sent.
    statusbar::mem::Pools const* send_blocks{nullptr};
};

/// A frame the MAC received. The octets are the DMA's buffer: they are
/// valid only during the call that gives them.
struct ReceivedFrame
{
    std::span<uint8_t const> octets;
    /// The receive stamp in PTP clock ns, at the wire; none when the MAC
    /// gave none.
    std::optional<int64_t> stamp_ns;
};

/// A frame the MAC has finished with.
struct SentFrame
{
    /// What the sender gave send() for it.
    uint32_t tag{0};
    /// The send stamp in PTP clock ns, at the wire, when one was asked for.
    std::optional<int64_t> stamp_ns;
    /// Not sent: the MAC gave an error, or a reset after a bus error lost it.
    bool error{false};
};

struct LinkState
{
    bool up{false};
    bool full_duplex{false};
    uint16_t mbps{0};
};

/// Counts since start(), each written by the owner and read by anyone.
struct MacCounters
{
    std::atomic<uint32_t> rx_frames{0};
    std::atomic<uint32_t> rx_errors{0};
    /// Frames the MAC gave no stamp for, and those whose stamp it dropped
    /// for want of room in its receive queue (TD, errata 2.26.8).
    std::atomic<uint32_t> rx_no_stamp{0};
    std::atomic<uint32_t> rx_stamp_dropped{0};
    /// Context descriptors found with no frame before them, skipped.
    std::atomic<uint32_t> rx_stray_contexts{0};
    /// Frames left for the next call because their context descriptor was
    /// not yet written.
    std::atomic<uint32_t> rx_context_waits{0};
    /// The most descriptors found done in one call: how full the ring got.
    std::atomic<uint32_t> rx_ring_peak{0};
    /// The receive DMA found no descriptor and stopped until given more.
    std::atomic<uint32_t> rx_suspends{0};
    std::atomic<uint32_t> tx_frames{0};
    std::atomic<uint32_t> tx_ring_full{0};
    std::atomic<uint32_t> tx_errors{0};
    std::atomic<uint32_t> tx_ring_peak{0};
    /// Fatal bus errors, each answered with a full reset (errata 2.26.2
    /// and 2.26.12), and the resets done.
    std::atomic<uint32_t> bus_errors{0};
    std::atomic<uint32_t> resets{0};
    std::atomic<uint32_t> link_ups{0};
    std::atomic<uint32_t> link_downs{0};
    /// The MTL's own counts: frames missed for want of a descriptor, and
    /// frames lost to its receive FIFO overflowing.
    std::atomic<uint32_t> mtl_missed{0};
    std::atomic<uint32_t> mtl_overflow{0};
};

class Mac
{
  public:
    /// Brings the MAC up: reset, MAC, MTL, DMA and rings, the PTP clock at
    /// zero, the address filter, and the PHY's auto-negotiation begun. Boot
    /// time only: it waits, bounded, for the reset and the PHY's reset.
    [[nodiscard]] auto start(MacConfig const& config, h7_mac_memory const& memory, uint32_t ahb_hz) -> Status;

    /// The PTP clock now, in ns.
    [[nodiscard]] auto now_ns() const noexcept -> int64_t;

    /// Whether the DMA has filled at least @p slots descriptors that the
    /// loop has not taken yet: how far behind the receive ring is.
    [[nodiscard]] auto rx_backlog_at_least(uint32_t slots) const noexcept -> bool;

    /// Gives each received frame to @p on_frame(ReceivedFrame const&), at
    /// most @p max_frames; returns how many it gave.
    template <typename OnFrame>
    auto receive(OnFrame&& on_frame, uint32_t max_frames) noexcept -> uint32_t
    {
        uint32_t given = 0;
        bool more = true;
        while (more && given < max_frames) {
            more = take_one(on_frame, given);
        }
        finish_receive();
        return given;
    }

    /// Copies @p frame into the next free slot and hands it to the DMA.
    /// Refused, and counted, when the ring is full. @p stamp asks for a
    /// send stamp, which reclaim() gives with @p tag.
    [[nodiscard]] auto send(std::span<uint8_t const> frame, uint32_t tag, bool stamp) noexcept -> Status;
    /// The same for a frame in a block of MacConfig::send_blocks, which the
    /// DMA reads where it is, not copied. The block is the driver's from the
    /// call on: it goes back to its pools once the DMA has finished with it,
    /// or here when the frame is refused. A block of other pools is refused
    /// and counted an error: the DMA might not reach it.
    [[nodiscard]] auto send(statusbar::mem::PoolBlock frame, uint32_t tag, bool stamp) noexcept -> Status;

    /// Gives each frame the MAC has finished with to @p on_sent(SentFrame
    /// const&), oldest first; returns how many. Those a reset lost come
    /// first, each with its error set.
    template <typename OnSent>
    auto reclaim(OnSent&& on_sent) noexcept -> uint32_t
    {
        uint32_t given = 0;
        while (auto const sent = take_sent()) {
            on_sent(*sent);
            ++given;
        }
        return given;
    }

    /// Frames send() can take now.
    [[nodiscard]] auto tx_room() const noexcept -> uint32_t;

    /// Faults and the link: call once a wake. It reads the DMA's status,
    /// gives a suspended receive DMA its ring again, carries a reset after
    /// a bus error a step further, and every @p phy_every calls takes one
    /// step of reading the PHY.
    void service(uint32_t phy_every) noexcept;

    /// The PTP clock is still applying the last step or rate.
    [[nodiscard]] auto clock_busy() const noexcept -> bool;
    /// Adds @p delta_ns to the PTP clock. Refused while busy.
    [[nodiscard]] auto step_clock(int64_t delta_ns) noexcept -> Status;
    /// Runs the PTP clock at @p ratio times its nominal rate. Refused
    /// while busy, or out of range.
    [[nodiscard]] auto set_rate(double ratio) noexcept -> Status;
    [[nodiscard]] auto rate() const noexcept -> double { return rate_; }

    /// Passes frames sent to @p group: the 64-bin hash filter.
    void add_multicast(Eui48 const& group) noexcept;
    /// Passes every multicast frame, as a network stack's driver does: for
    /// an entity whose groups (stream addresses among them) change as it runs.
    void pass_all_multicast() noexcept;

    [[nodiscard]] auto link() const noexcept -> LinkState;
    [[nodiscard]] auto counters() const noexcept -> MacCounters const& { return counters_; }
    [[nodiscard]] auto address() const noexcept -> Eui48 const& { return config_.address; }

    /// Asks the PHY to power down (the link drops) or come back: the bench's
    /// stand-in for a pulled cable. Taken at the next MDIO step.
    void request_phy_power(bool on) noexcept;

  private:
    enum class Mdio : uint8_t
    {
        Idle,
        ReadStatus,
        ReadStatusAgain,
        ReadSpeed,
        WritePower,
    };

    enum class Recovery : uint8_t
    {
        None,
        Resetting,
    };

    enum class StampKind : uint8_t
    {
        None,
        Dropped,
        Wait,
        Taken,
    };

    /// What the slot after a frame says of its stamp, and how many slots
    /// past the frame's own it takes (0 or 1).
    struct Stamp
    {
        StampKind kind{StampKind::None};
        uint32_t slots{0};
        int64_t ns{0};
    };

    /// One step of receive: a frame or none, whether to look further, and
    /// the slots to give back to the DMA once the frame is used.
    struct Found
    {
        std::optional<ReceivedFrame> frame;
        bool more{false};
        uint32_t slots{0};
    };

    template <typename OnFrame>
    auto take_one(OnFrame& on_frame, uint32_t& given) noexcept -> bool
    {
        auto const found = next_received();
        if (found.frame) {
            on_frame(*found.frame);
            ++given;
        }
        release(found.slots);
        return found.more;
    }

    [[nodiscard]] auto next_received() noexcept -> Found;
    [[nodiscard]] auto take_frame(uint32_t word1, uint32_t word3) noexcept -> Found;
    [[nodiscard]] auto take_stamp(uint32_t word1, uint32_t word3) noexcept -> Stamp;
    [[nodiscard]] auto context_stamp() const noexcept -> Stamp;
    void note_stamp(StampKind kind) noexcept;
    [[nodiscard]] auto frame_at(uint32_t word3, Stamp const& stamp) noexcept -> std::optional<ReceivedFrame>;
    void release(uint32_t slots) noexcept;
    void finish_receive() noexcept;
    void rearm(uint32_t index) noexcept;

    [[nodiscard]] auto can_send(size_t length) noexcept -> Status;
    void give_tx(uint8_t const* buffer, uint32_t length, bool stamp) noexcept;
    void advance_tx(uint32_t tag, bool stamp, statusbar::mem::PoolBlock frame) noexcept;
    [[nodiscard]] auto take_sent() noexcept -> std::optional<SentFrame>;
    [[nodiscard]] auto take_finished() noexcept -> std::optional<SentFrame>;
    void retire_oldest() noexcept;
    [[nodiscard]] auto take_lost() noexcept -> SentFrame;
    void keep_lost() noexcept;
    [[nodiscard]] auto sent_at(uint32_t index, uint32_t word3) const noexcept -> SentFrame;

    void configure() noexcept;
    void configure_mac() noexcept;
    void configure_mtl() noexcept;
    void configure_dma() noexcept;
    void configure_rings() noexcept;
    void configure_rx_ring() noexcept;
    void configure_tx_ring() noexcept;
    void write_increment() noexcept;
    void write_update(uint32_t seconds, uint32_t nanoseconds, bool subtract) noexcept;
    void write_addend(uint32_t addend) noexcept;
    void count_mtl_drops() noexcept;
    void configure_filter() noexcept;
    [[nodiscard]] auto configure_clock() noexcept -> Status;
    void run() noexcept;
    [[nodiscard]] auto reset_blocking() noexcept -> Status;
    [[nodiscard]] auto phy_start_blocking() noexcept -> Status;
    [[nodiscard]] auto mdio_blocking(uint32_t reg, std::optional<uint16_t> write) noexcept -> std::optional<uint16_t>;

    void service_dma() noexcept;
    void begin_recovery_if(bool bus_error) noexcept;
    void service_recovery() noexcept;
    void resume_clock() noexcept;
    void service_mdio(uint32_t phy_every) noexcept;
    void mdio_next() noexcept;
    void mdio_begin(uint32_t reg, std::optional<uint16_t> write) noexcept;
    void mdio_collect(uint16_t value) noexcept;
    void mdio_after_status(uint16_t status) noexcept;
    void apply_link(LinkState state) noexcept;
    void set_mac_speed(LinkState state) noexcept;

    MacConfig config_{};
    h7_mac_memory memory_{};
    uint32_t ahb_hz_{0};
    uint32_t nominal_addend_{0};
    double rate_{1.0};

    uint32_t rx_next_{0};
    uint32_t rx_released_{0};

    uint32_t tx_next_{0};
    uint32_t tx_oldest_{0};
    uint32_t tx_in_flight_{0};
    /// What each send gave, by its slot. The frame is the block the DMA
    /// reads, empty for one copied into the slot's own buffer; it goes back
    /// to its pools when the slot is retired, or cleared after a reset, and
    /// the DMA is done with it by then.
    struct TxSlot
    {
        uint32_t tag{0};
        bool stamped{false};
        statusbar::mem::PoolBlock frame;
    };
    std::array<TxSlot, H7_MAC_TX_DESCRIPTORS> tx_slots_{};
    /// The frames in flight when a reset after a bus error lost them, for
    /// reclaim() to give back: the oldest at tx_lost_taken_.
    std::array<SentFrame, H7_MAC_TX_DESCRIPTORS> tx_lost_{};
    uint32_t tx_lost_count_{0};
    uint32_t tx_lost_taken_{0};

    std::array<uint32_t, 2> hash_{};

    Mdio mdio_{Mdio::Idle};
    uint32_t mdio_calls_{0};
    uint16_t bmcr_{0};
    /// -1 nothing asked, 0 power down, 1 power up: written by the shell.
    std::atomic<int> power_request_{-1};
    std::atomic<uint32_t> link_word_{0};

    Recovery recovery_{Recovery::None};
    int64_t resume_ns_{0};

    MacCounters counters_{};
};

}  // namespace h7
