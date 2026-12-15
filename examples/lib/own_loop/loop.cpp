// Copyright 2026 Jeff Koftinoff <jeff.koftinoff@statusbar.com>
// SPDX-License-Identifier: MIT

/// The loop: see loop.hpp. Nothing on its path allocates, prints or waits.

#include "loop.hpp"

#include "hist.hpp"
#include "lse.hpp"
#include "own_loop.h"
#include "pdelay_answer.hpp"
#include "probe.hpp"
#include "statusbar/ieee/ieee_base.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <iterator>
#include <optional>
#include <span>
#include <utility>

namespace own {

namespace {

/// The timer's period, in the system clock's microseconds.
constexpr int WAKE_US = 50;
static_assert(
    int64_t{CONFIG_SYS_CLOCK_TICKS_PER_SEC} * WAKE_US % 1'000'000 == 0,
    "the wake period must be whole kernel ticks: see CONFIG_SYS_CLOCK_TICKS_PER_SEC");

/// Frames taken in one wake, at most.
constexpr uint32_t RX_PER_WAKE = 8;
/// The receive ring is behind when this many descriptors are filled and
/// not taken: half the ring.
constexpr uint32_t RX_HIGH_WATER = H7_MAC_RX_DESCRIPTORS / 2;
/// Frames taken in a wake that found the ring behind, at most: a whole
/// ring, so one such wake catches up and no wake runs unbounded.
constexpr uint32_t RX_PER_BEHIND_WAKE = H7_MAC_RX_DESCRIPTORS;
/// The last slots of control_in, kept for the frames that are never shed:
/// MSRP, MVRP and MAAP, and any stream frame the stream hook passed on.
constexpr uint32_t CONTROL_IN_KEPT = 2;
/// The driver reads the PHY every this many wakes (100 ms).
constexpr uint32_t PHY_EVERY = 2'000;
/// A stream frame went out this recently: the loop is streaming, and the
/// control thread's frames go one at a time, each after a stream frame.
constexpr int64_t STREAMING_NS = 1'000'000;
/// Not streaming, this many control frames a wake.
constexpr uint32_t CONTROL_PER_IDLE_WAKE = 4;

constexpr uint16_t GPTP_ETHERTYPE = 0x88F7;
constexpr uint16_t AVTP_ETHERTYPE = 0x22F0;
constexpr uint16_t MSRP_ETHERTYPE = 0x22EA;
constexpr uint16_t MVRP_ETHERTYPE = 0x88F5;
constexpr size_t ETHERNET_HEADER = 14;
/// AVTP's subtypes (IEEE 1722-2016 Table 6): the stream subtypes are the
/// ones below 0x80; then ADP, AECP, ACMP and MAAP.
constexpr uint8_t LAST_STREAM_SUBTYPE = 0x7F;
constexpr uint8_t ADP_SUBTYPE = 0xFA;
constexpr uint8_t AECP_SUBTYPE = 0xFB;
constexpr uint8_t ACMP_SUBTYPE = 0xFC;
constexpr uint8_t MAAP_SUBTYPE = 0xFE;

/// What a frame for the control thread is, for shedding: kept frames are
/// never shed; the rest may be when the loop is behind.
enum class Kind : uint8_t
{
    adp,
    aecp,
    acmp,
    other,
    kept,
};
constexpr size_t SHED_KINDS = 4;

K_SEM_DEFINE(wake, 0, 1);
K_THREAD_STACK_DEFINE(loop_stack, 8192);
k_thread loop_thread;

void on_timer(k_timer* /*timer*/)
{
    k_sem_give(&wake);
}
K_TIMER_DEFINE(loop_timer, on_timer, nullptr);

template <typename T>
void count(std::atomic<T>& counter, T const by = 1)
{
    (void)counter.fetch_add(by, std::memory_order_relaxed);  // the old value is not wanted
}

struct Stats
{
    std::atomic<uint32_t> wakes{0};
    std::atomic<uint32_t> missed{0};
    Hist work{250};
    Hist media_work{250};
    std::atomic<uint32_t> other_frames{0};
    std::atomic<uint32_t> control_dropped{0};
    std::atomic<uint32_t> control_sent{0};
    /// Frames shed, by Kind, without a copy: the ring was behind or
    /// control_in was down to its kept slots.
    std::array<std::atomic<uint32_t>, SHED_KINDS> shed{};
    /// Kept frames dropped all the same: control_in was full, or no block
    /// of the control pools was free.
    std::atomic<uint32_t> kept_dropped{0};
    /// Frames for the control thread that found no block free.
    std::atomic<uint32_t> no_block{0};
    /// Wakes that found the receive ring behind.
    std::atomic<uint32_t> behind_wakes{0};
};
Stats stats;

LoopQueues queues;

/// The control frames' blocks, by size class, from the frames seen on the
/// wire: ADP 82 octets, ACMP 70, MAAP, MVRP and AECP commands 60 to 64,
/// MSRP 64 to 122, so most fit 128; the AECP counters notification (174)
/// and most READ_DESCRIPTOR replies (60 to 190) fit 256; the largest
/// descriptors (354, 494) and any AECP frame (at most 550) fit 640; and a
/// bridge's MSRP may pack a whole frame. A class that is full spills into
/// the next one up. Together they hold at once what the two control
/// queues and the owned interface's contexts can (8 + 8 + 16). The 640
/// class has 6 because a flood of AECP commands filled all of 4.
///
/// The blocks are in H7_MAC_DMA_MEMORY, so a frame to send goes to the
/// DMA from its block (h7::Mac::send_held()); their bitmaps are in .bss.
/// Each block starts on a 32-octet line.
using statusbar::mem::PoolClass;
constexpr size_t BLOCK_ALIGN = 32;
template <size_t Count>
using Bitmap = std::array<std::atomic<uint32_t>, PoolClass::words_for(Count)>;
alignas(BLOCK_ALIGN) std::array<uint8_t, size_t{128} * 24> small_blocks H7_MAC_DMA_MEMORY;
alignas(BLOCK_ALIGN) std::array<uint8_t, size_t{256} * 8> medium_blocks H7_MAC_DMA_MEMORY;
alignas(BLOCK_ALIGN) std::array<uint8_t, size_t{640} * 6> large_blocks H7_MAC_DMA_MEMORY;
constexpr size_t FULL_STRIDE = (FRAME_OCTETS + BLOCK_ALIGN - 1) / BLOCK_ALIGN * BLOCK_ALIGN;
alignas(BLOCK_ALIGN) std::array<uint8_t, FULL_STRIDE * 4> full_blocks H7_MAC_DMA_MEMORY;
Bitmap<24> small_used{};
Bitmap<8> medium_used{};
Bitmap<6> large_used{};
Bitmap<4> full_used{};
PoolClass small_class{small_blocks, 128, BLOCK_ALIGN, small_used};
PoolClass medium_class{medium_blocks, 256, BLOCK_ALIGN, medium_used};
PoolClass large_class{large_blocks, 640, BLOCK_ALIGN, large_used};
PoolClass full_class{full_blocks, FRAME_OCTETS, BLOCK_ALIGN, full_used};
std::array<PoolClass*, 4> const frame_classes{&small_class, &medium_class, &large_class, &full_class};
statusbar::mem::Pools frame_pools{frame_classes};

/// The wake in parts (probe.hpp), in the order the loop runs them.
OWN_PROBE_PLACE Probe wake_probe{"loop wake", 960};
OWN_PROBE_PLACE Probe reclaim_probe{"loop reclaim", 48};
OWN_PROBE_PLACE Probe receive_probe{"loop receive", 120};
OWN_PROBE_PLACE Probe media_probe{"loop media step", 960};
OWN_PROBE_PLACE Probe send_probe{"loop send step", 48};
OWN_PROBE_PLACE Probe service_probe{"loop service", 120};

/// A step the shell asked for (`eth step`), for the bench: 0 is none.
std::atomic<int64_t> bench_step_ns{0};
/// An overload the shell asked for (`eth burn`), for the bench: the loop
/// spends this long busy at each wake until the uptime given. Never in a
/// product: only the bench shell sets it.
std::atomic<uint32_t> bench_burn_us{0};
std::atomic<int64_t> bench_burn_until_ns{0};

/// The loop's own state: only the loop reads or writes it.
struct State
{
    h7::Mac* mac{nullptr};
    LoopHooks hooks{};
    int64_t now_ns{0};
    /// The kernel's uptime at the wake: the loop's own timing. The PTP clock
    /// is stepped, by as much as years when the grandmaster changes, so it
    /// times nothing of the loop's.
    int64_t uptime_ns{0};
    int64_t last_stream_uptime_ns{INT64_MIN / 2};
    bool stream_sent{false};
    bool woke_control{false};
    /// This wake found the receive ring behind (RX_HIGH_WATER).
    bool rx_behind{false};
    /// The rate gPTP last asked for, before the LSE's correction.
    double commanded_rate{1.0};
    /// The steps of the PTP clock applied so far: the media step holds its
    /// media while one settles (avb_entity_start_gate.hpp).
    uint32_t clock_steps{0};
};
State state;

// ------------------------------------------------------------ receive

[[nodiscard]] auto ethertype_of(std::span<uint8_t const> const octets) -> uint16_t
{
    statusbar::ieee::doublet_t type{};
    (void)statusbar::ieee::load_unchecked(octets.subspan(12, 2), &type);  // the caller checked the length
    return static_cast<uint16_t>(type);
}

void publish_or_count(bool const published)
{
    count(published ? stats.control_sent : stats.control_dropped);
    state.woke_control = state.woke_control || published;
}

/// The first FRAME_OCTETS of @p octets copied into a block of the control
/// pools, the one copy a frame gets on its way to the control thread:
/// empty when none is free.
[[nodiscard]] auto block_of(std::span<uint8_t const> const octets) -> statusbar::mem::PoolBlock
{
    auto const kept = octets.first(std::min(octets.size(), FRAME_OCTETS));
    auto block = statusbar::mem::PoolBlock::allocate(frame_pools, kept.size());
    if (block) {
        std::ranges::copy(kept, block.bytes().begin());
    } else {
        count(stats.no_block);
    }
    return block;
}

/// @p frame's payload copied into a block and handed to gptp_in with its
/// stamp, or counted dropped. Nothing is copied when gptp_in is full.
void to_gptp(h7::ReceivedFrame const& frame)
{
    bool published = false;
    if (queues.gptp_in.can_publish()) {  // this thread is its only producer
        auto const payload = frame.octets.subspan(ETHERNET_HEADER);
        auto block = block_of(payload);
        GptpFrame g{
            .block = block.bytes().data(),
            .length = static_cast<uint16_t>(std::min(payload.size(), FRAME_OCTETS)),
            .stamped = frame.stamp_ns.has_value(),
            .stamp_ns = frame.stamp_ns.value_or(0)};
        lse_totals(g.lse_ticks, g.lse_cycles);
        published = block && queues.gptp_in.try_publish(g);
        if (published) {
            (void)block.let_go();  // the control thread adopts it
        }
    }
    publish_or_count(published);
}

[[nodiscard]] auto avtp_kind(uint8_t const subtype) -> Kind
{
    switch (subtype) {
        case ADP_SUBTYPE:
            return Kind::adp;
        case AECP_SUBTYPE:
            return Kind::aecp;
        case ACMP_SUBTYPE:
            return Kind::acmp;
        case MAAP_SUBTYPE:
            return Kind::kept;
        default:
            return subtype <= LAST_STREAM_SUBTYPE ? Kind::kept : Kind::other;
    }
}

/// The kind of a frame longer than its Ethernet header.
[[nodiscard]] auto kind_of(std::span<uint8_t const> const octets) -> Kind
{
    uint16_t const type = ethertype_of(octets);
    if (type == AVTP_ETHERTYPE) {
        return avtp_kind(octets[ETHERNET_HEADER]);
    }
    return type == MSRP_ETHERTYPE || type == MVRP_ETHERTYPE ? Kind::kept : Kind::other;
}

/// How many frames control_in holds: the loop's puts less the control
/// thread's takes.
[[nodiscard]] auto control_in_held() -> uint32_t
{
    return queues.control_in_put.load(std::memory_order_relaxed) - queues.control_in_taken.load(std::memory_order_acquire);
}

/// Whether a frame of @p kind is shed rather than copied: never a kept
/// one; another when the ring is behind or control_in is down to the slots
/// kept for kept frames.
[[nodiscard]] auto shed(Kind const kind) -> bool
{
    if (kind == Kind::kept) {
        return false;
    }
    return state.rx_behind || control_in_held() >= CONTROL_QUEUE - CONTROL_IN_KEPT;
}

/// @p frame, of @p kind, copied into a block and the block handed to
/// control_in, or counted dropped. Nothing is copied when control_in is full.
void publish(h7::ReceivedFrame const& frame, Kind const kind)
{
    bool published = false;
    if (queues.control_in.can_publish()) {  // this thread is its only producer
        auto block = block_of(frame.octets);
        auto const length = static_cast<uint16_t>(std::min(frame.octets.size(), FRAME_OCTETS));
        published = block &&
            queues.control_in.try_publish(ControlFrame{.block = block.bytes().data(), .length = length, .stamp = false, .tag = 0});
        if (published) {
            (void)block.let_go();  // the control thread adopts it
        }
    }
    if (published) {
        queues.control_in_put.fetch_add(1, std::memory_order_release);
    }
    count(stats.kept_dropped, !published && kind == Kind::kept ? 1U : 0U);
    publish_or_count(published);
}

void to_control(h7::ReceivedFrame const& frame)
{
    if (!state.hooks.deliver_control) {
        count(stats.other_frames);
        return;
    }
    Kind const kind = kind_of(frame.octets);
    if (shed(kind)) {
        count(stats.shed[static_cast<size_t>(kind)]);
        return;
    }
    publish(frame, kind);
}

void on_frame(h7::ReceivedFrame const& frame)
{
    if (frame.octets.size() <= ETHERNET_HEADER) {
        count(stats.other_frames);
        return;
    }
    if (ethertype_of(frame.octets) == GPTP_ETHERTYPE) {
        if (!pdelay_take(*state.mac, frame, state.uptime_ns)) {
            to_gptp(frame);
        }
        return;
    }
    if (!state.hooks.on_stream || !state.hooks.on_stream(frame)) {
        to_control(frame);
    }
}

// ------------------------------------------------------------ send

void on_sent(h7::SentFrame const& sent)
{
    if (sent.held != nullptr) {
        // A control frame's block, sent or lost: adopted, and given back
        // to the pools as the handle goes.
        (void)statusbar::mem::PoolBlock::adopt(frame_pools, sent.held);
    }
    if (sent.tag == PDELAY_RESP_TAG || sent.tag == PDELAY_FOLLOW_UP_TAG) {
        pdelay_sent(sent);
        return;
    }
    if ((sent.tag & CONTROL_TAG) == 0) {
        if (state.hooks.on_sent) {
            state.hooks.on_sent(sent);
        }
        return;
    }
    // Only a frame that asked for its stamp hands one back: the control
    // thread drains the queue only while it waits for a stamp, so every
    // other frame's entry would fill it, and the stamp it waits for would
    // find no room.
    if ((sent.tag & STAMP_TAG) == 0) {
        return;
    }
    if (queues.stamps.try_publish(
            SentStamp{.tag = sent.tag, .ok = sent.stamp_ns.has_value(), .stamp_ns = sent.stamp_ns.value_or(0)})) {
        k_sem_give(&queues.stamp_wake);
    }
}

/// @p frame sent from its block, not copied: the driver holds the block
/// until reclaim gives it back to on_sent(). A refusal is counted by the
/// driver, and the block goes back here.
void send_held(ControlFrame const& frame)
{
    auto block = statusbar::mem::PoolBlock::adopt(frame_pools, frame.block);
    auto const octets = block.bytes().first(std::min<size_t>(frame.length, block.bytes().size()));
    uint32_t const tag = (frame.tag & TAG_BITS) | CONTROL_TAG | (frame.stamp ? STAMP_TAG : 0U);
    if (state.mac->send_held(octets, tag, frame.stamp)) {
        (void)block.let_go();  // on_sent() adopts it
    }
}

[[nodiscard]] auto control_allowed() -> uint32_t
{
    bool const streaming = state.uptime_ns - state.last_stream_uptime_ns < STREAMING_NS;
    uint32_t const allowed = streaming ? (state.stream_sent ? 1U : 0U) : CONTROL_PER_IDLE_WAKE;
    return std::min(allowed, state.mac->tx_room());
}

void control_step()
{
    uint32_t const allowed = control_allowed();
    for (uint32_t i = 0; i < allowed; ++i) {
        auto const frame = queues.control_out.try_consume();
        if (!frame) {
            return;
        }
        queues.control_out_taken.fetch_add(1, std::memory_order_release);
        send_held(*frame);
    }
}

/// The clock's rate set to @p rate, and the change told to the Pdelay
/// answer (pdelay_answer.hpp).
void set_rate(double const rate)
{
    double const before = state.mac->rate();
    (void)state.mac->set_rate(rate);  // only an out-of-range rate is refused, and the servo asks again
    pdelay_note_clock_change(state.mac->now_ns(), state.mac->rate() / before, 0);
}

/// A step, or the rate gPTP asked for, which the main clock's rate by the
/// LSE divides when it is fed forward (lse.hpp).
void apply_command(ClockCommand const& command)
{
    if (command.step) {
        lse_note_step(state.now_ns, command.step_ns);
        (void)state.mac->step_clock(command.step_ns);  // the MAC was free: it cannot refuse
        ++state.clock_steps;
        pdelay_note_clock_change(state.mac->now_ns(), 1.0, command.step_ns);
        return;
    }
    state.commanded_rate = command.rate();
    set_rate(lse_rate_for(command.rate()));
}

/// The shell's step first, else the control thread's next command.
[[nodiscard]] auto next_clock_command() -> std::optional<ClockCommand>
{
    int64_t const step_ns = bench_step_ns.exchange(0, std::memory_order_relaxed);
    if (step_ns != 0) {
        return ClockCommand{.step = true, .step_ns = step_ns, .rate_less_1 = 0.0};
    }
    return queues.clock.try_consume();
}

/// A clock change when the MAC is free for one and no Pdelay answer is
/// between its two stamps.
void clock_step()
{
    if (state.mac->clock_busy() || pdelay_holds_clock(state.uptime_ns)) {
        return;
    }
    if (auto const command = next_clock_command()) {
        apply_command(*command);
    } else if (lse_rate_changed()) {
        set_rate(lse_rate_for(state.commanded_rate));
    }
}

[[nodiscard]] auto media_step() -> bool
{
    ProbeScope const scope{media_probe};
    state.stream_sent = false;
    return state.hooks.media && state.hooks.media(state.now_ns);
}

void wake_control_if_queued()
{
    if (state.woke_control && state.hooks.wake_control) {
        state.hooks.wake_control();
    }
    state.woke_control = false;
}

/// The driver's link and faults, the LSE's capture, and the control thread
/// woken if anything was queued for it.
void service_step()
{
    ProbeScope const scope{service_probe};
    state.mac->service(PHY_EVERY);
    lse_wake(state.now_ns);
    wake_control_if_queued();
}

void send_step()
{
    ProbeScope const scope{send_probe};
    pdelay_follow_up(*state.mac);
    control_step();
    clock_step();
}

void read_clocks()
{
    probe_sampling.store(stats.wakes.load(std::memory_order_relaxed) % PROBE_SAMPLE_EVERY == 0, std::memory_order_relaxed);
    state.now_ns = state.mac->now_ns();
    state.uptime_ns = static_cast<int64_t>(k_ticks_to_ns_floor64(k_uptime_ticks()));
}

void reclaim_step()
{
    ProbeScope const scope{reclaim_probe};
    (void)state.mac->reclaim(on_sent);  // each frame is handled in on_sent
}

void receive_step()
{
    ProbeScope const scope{receive_probe};
    state.rx_behind = state.mac->rx_backlog_at_least(RX_HIGH_WATER);
    count(stats.behind_wakes, state.rx_behind ? 1U : 0U);
    uint32_t const most = state.rx_behind ? RX_PER_BEHIND_WAKE : RX_PER_WAKE;
    (void)state.mac->receive(on_frame, most);  // each frame is handled in on_frame
}

/// The bench's forced overload (`eth burn`): this wake made as long as asked.
void burn_step()
{
    uint32_t const us = bench_burn_us.load(std::memory_order_relaxed);
    if (us != 0 && state.uptime_ns < bench_burn_until_ns.load(std::memory_order_relaxed)) {
        k_busy_wait(us);
    }
}

/// The wake's sends, then the bench's overload if one is asked for.
void finish_wake()
{
    send_step();
    burn_step();
}

[[nodiscard]] auto run_wake() -> bool
{
    read_clocks();
    reclaim_step();
    receive_step();
    bool const media = media_step();
    finish_wake();
    return media;
}

void note_work(uint32_t const work_cycles, bool const media)
{
    auto const work_ns = static_cast<int64_t>(k_cyc_to_ns_floor64(work_cycles));
    stats.work.add(work_ns);
    if (wake_probe.recording()) {
        wake_probe.add(work_cycles);
    }
    if (media) {
        stats.media_work.add(work_ns);
    }
}

void note_wake(uint32_t const work_cycles, bool const media)
{
    uint32_t const expiries = k_timer_status_get(&loop_timer);
    count(stats.wakes);
    count(stats.missed, expiries > 1 ? expiries - 1 : 0U);
    note_work(work_cycles, media);
}

void run(void* /*p1*/, void* /*p2*/, void* /*p3*/)
{
    while (true) {
        (void)k_sem_take(&wake, K_FOREVER);  // waits for ever, so it never times out
        uint32_t const begun = k_cycle_get_32();
        bool const media = run_wake();
        service_step();
        note_wake(k_cycle_get_32() - begun, media);
    }
}

void start_thread()
{
    k_tid_t const thread = k_thread_create(
        &loop_thread,
        loop_stack,
        K_THREAD_STACK_SIZEOF(loop_stack),
        run,
        nullptr,
        nullptr,
        nullptr,
        K_PRIO_COOP(0),
        K_FP_REGS,
        K_NO_WAIT);
    (void)k_thread_name_set(thread, "loop");  // a name for the shell's thread list only
    k_timer_start(&loop_timer, K_USEC(WAKE_US), K_USEC(WAKE_US));
}

/// One more frame in control_out, and the most it held just after one was put.
void note_control_out_put()
{
    ++queues.control_out_put;
    uint32_t const held = queues.control_out_put - queues.control_out_taken.load(std::memory_order_acquire);
    queues.control_out_most = std::max(queues.control_out_most, held);
}

}  // namespace

auto loop_queues() -> LoopQueues&
{
    return queues;
}

auto control_pools() -> statusbar::mem::Pools&
{
    return frame_pools;
}

auto queue_control_out(statusbar::mem::PoolBlock&& block, uint16_t const length, bool const stamp, uint32_t const tag) -> bool
{
    statusbar::mem::PoolBlock frame = std::move(block);  // given back here when it is not queued
    bool const queued = frame && length <= frame.bytes().size() &&
        queues.control_out.try_publish(ControlFrame{.block = frame.bytes().data(), .length = length, .stamp = stamp, .tag = tag});
    if (queued) {
        (void)frame.let_go();  // the loop adopts it
        note_control_out_put();
    }
    return queued;
}

auto loop_mac() -> h7::Mac&
{
    return *state.mac;
}

auto loop_wakes() -> uint32_t
{
    return stats.wakes.load(std::memory_order_relaxed);
}

auto loop_clock_steps() -> uint32_t
{
    return state.clock_steps;
}

auto loop_uptime_ns() -> int64_t
{
    return state.uptime_ns;
}

auto on_loop_thread() -> bool
{
    return k_current_get() == &loop_thread;
}

void loop_note_stream_sent()
{
    state.last_stream_uptime_ns = state.uptime_ns;
    state.stream_sent = true;
}

void loop_start(h7::Mac& mac, LoopHooks hooks)
{
    probes_start();
    state.mac = &mac;
    state.hooks = std::move(hooks);
    k_sem_init(&queues.stamp_wake, 0, 1);
    start_thread();
}

}  // namespace own

// ------------------------------------------------------------ the shell's

namespace {

template <typename T>
[[nodiscard]] auto take(std::atomic<T>& counter) -> T
{
    return counter.exchange(0, std::memory_order_relaxed);
}

template <typename T>
[[nodiscard]] auto get(std::atomic<T> const& counter) -> T
{
    return counter.load(std::memory_order_relaxed);
}

void get_rx(h7::MacCounters const& c, app_mac_stats& out)
{
    out.rx_frames = get(c.rx_frames);
    out.rx_errors = get(c.rx_errors);
    out.rx_no_stamp = get(c.rx_no_stamp);
    out.rx_stamp_dropped = get(c.rx_stamp_dropped);
    out.rx_stray_contexts = get(c.rx_stray_contexts);
    out.rx_context_waits = get(c.rx_context_waits);
}

void get_tx(h7::MacCounters const& c, app_mac_stats& out)
{
    out.rx_ring_peak = get(c.rx_ring_peak);
    out.rx_suspends = get(c.rx_suspends);
    out.tx_frames = get(c.tx_frames);
    out.tx_ring_full = get(c.tx_ring_full);
    out.tx_errors = get(c.tx_errors);
    out.tx_ring_peak = get(c.tx_ring_peak);
}

void get_faults(h7::MacCounters const& c, app_mac_stats& out)
{
    out.bus_errors = get(c.bus_errors);
    out.resets = get(c.resets);
    out.link_ups = get(c.link_ups);
    out.link_downs = get(c.link_downs);
    out.mtl_missed = get(c.mtl_missed);
    out.mtl_overflow = get(c.mtl_overflow);
}

void get_shed(app_mac_stats& out)
{
    out.shed_adp = get(own::stats.shed[static_cast<size_t>(own::Kind::adp)]);
    out.shed_aecp = get(own::stats.shed[static_cast<size_t>(own::Kind::aecp)]);
    out.shed_acmp = get(own::stats.shed[static_cast<size_t>(own::Kind::acmp)]);
    out.shed_other = get(own::stats.shed[static_cast<size_t>(own::Kind::other)]);
    out.kept_dropped = get(own::stats.kept_dropped);
    out.behind_wakes = get(own::stats.behind_wakes);
}

void get_loop(app_mac_stats& out)
{
    out.other_frames = get(own::stats.other_frames);
    out.control_dropped = get(own::stats.control_dropped);
    out.control_sent = get(own::stats.control_sent);
    out.no_block = get(own::stats.no_block);
    get_shed(out);
}

void get_link(h7::Mac const& mac, app_mac_stats& out)
{
    auto const link = mac.link();
    std::ranges::copy(mac.address().value, std::begin(out.address));
    out.link_up = link.up;
    out.full_duplex = link.full_duplex;
    out.mbps = link.mbps;
}

}  // namespace

extern "C" void app_mac_get(app_mac_stats* const out)
{
    auto const& mac = own::loop_mac();
    get_rx(mac.counters(), *out);
    get_tx(mac.counters(), *out);
    get_faults(mac.counters(), *out);
    get_loop(*out);
    get_link(mac, *out);
}

extern "C" void app_wake_take(app_wake_stats* const out)
{
    out->wakes = take(own::stats.wakes);
    out->missed = take(own::stats.missed);
    own::stats.work.take(out->work);
    own::stats.media_work.take(out->media_work);
}

extern "C" auto app_ptp_now_ns() -> int64_t
{
    return own::loop_mac().now_ns();
}

extern "C" auto app_ptp_rate() -> double
{
    return own::loop_mac().rate();
}

extern "C" void app_clock_step(int64_t const delta_ns)
{
    own::bench_step_ns.store(delta_ns, std::memory_order_relaxed);
}

extern "C" void app_bench_burn(uint32_t const us_per_wake, uint32_t const seconds)
{
    own::bench_burn_until_ns.store(
        own::loop_uptime_ns() + (static_cast<int64_t>(seconds) * 1'000'000'000), std::memory_order_relaxed);
    own::bench_burn_us.store(us_per_wake, std::memory_order_relaxed);
}

extern "C" void app_phy_power(bool const on)
{
    own::loop_mac().request_phy_power(on);
}
