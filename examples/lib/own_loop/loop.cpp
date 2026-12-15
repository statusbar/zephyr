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
#include <atomic>
#include <cstdint>
#include <iterator>
#include <optional>

namespace own {

namespace {

/// The timer's period, in the system clock's microseconds.
constexpr int WAKE_US = 50;
static_assert(
    int64_t{CONFIG_SYS_CLOCK_TICKS_PER_SEC} * WAKE_US % 1'000'000 == 0,
    "the wake period must be whole kernel ticks: see CONFIG_SYS_CLOCK_TICKS_PER_SEC");

/// Frames taken in one wake, at most.
constexpr uint32_t RX_PER_WAKE = 8;
/// The driver reads the PHY every this many wakes (100 ms).
constexpr uint32_t PHY_EVERY = 2'000;
/// A stream frame went out this recently: the loop is streaming, and the
/// control thread's frames go one at a time, each after a stream frame.
constexpr int64_t STREAMING_NS = 1'000'000;
/// Not streaming, this many control frames a wake.
constexpr uint32_t CONTROL_PER_IDLE_WAKE = 4;

constexpr uint16_t GPTP_ETHERTYPE = 0x88F7;
constexpr size_t ETHERNET_HEADER = 14;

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
};
Stats stats;

LoopQueues queues;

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

[[nodiscard]] auto gptp_frame_of(h7::ReceivedFrame const& frame) -> GptpFrame
{
    auto const payload = frame.octets.subspan(ETHERNET_HEADER);
    GptpFrame g{.payload = {}, .length = 0, .stamped = frame.stamp_ns.has_value(), .stamp_ns = frame.stamp_ns.value_or(0)};
    g.length = static_cast<uint16_t>(std::min(payload.size(), g.payload.size()));
    std::ranges::copy(payload.first(g.length), g.payload.begin());
    lse_totals(g.lse_ticks, g.lse_cycles);
    return g;
}

void publish_or_count(bool const published)
{
    count(published ? stats.control_sent : stats.control_dropped);
    state.woke_control = state.woke_control || published;
}

[[nodiscard]] auto control_frame_of(h7::ReceivedFrame const& frame) -> ControlFrame
{
    ControlFrame c{};
    c.length = static_cast<uint16_t>(std::min(frame.octets.size(), c.octets.size()));
    std::ranges::copy(frame.octets.first(c.length), c.octets.begin());
    return c;
}

void to_control(h7::ReceivedFrame const& frame)
{
    if (!state.hooks.deliver_control) {
        count(stats.other_frames);
        return;
    }
    publish_or_count(queues.control_in.try_publish(control_frame_of(frame)));
}

void on_frame(h7::ReceivedFrame const& frame)
{
    if (frame.octets.size() <= ETHERNET_HEADER) {
        count(stats.other_frames);
        return;
    }
    if (ethertype_of(frame.octets) == GPTP_ETHERTYPE) {
        if (!pdelay_take(*state.mac, frame, state.uptime_ns)) {
            publish_or_count(queues.gptp_in.try_publish(gptp_frame_of(frame)));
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
    if (queues.stamps.try_publish(
            SentStamp{.tag = sent.tag, .ok = sent.stamp_ns.has_value(), .stamp_ns = sent.stamp_ns.value_or(0)})) {
        k_sem_give(&queues.stamp_wake);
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
        auto const octets = std::span{frame->octets}.first(frame->length);
        (void)state.mac->send(octets, frame->tag | CONTROL_TAG, frame->stamp);  // a refusal is counted by the driver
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
    state.commanded_rate = command.rate;
    set_rate(lse_rate_for(command.rate));
}

/// The shell's step first, else the control thread's next command.
[[nodiscard]] auto next_clock_command() -> std::optional<ClockCommand>
{
    int64_t const step_ns = bench_step_ns.exchange(0, std::memory_order_relaxed);
    if (step_ns != 0) {
        return ClockCommand{.step = true, .step_ns = step_ns, .rate = 1.0};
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
    (void)state.mac->receive(on_frame, RX_PER_WAKE);  // each frame is handled in on_frame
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

}  // namespace

auto loop_queues() -> LoopQueues&
{
    return queues;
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

void get_loop(app_mac_stats& out)
{
    out.other_frames = get(own::stats.other_frames);
    out.control_dropped = get(own::stats.control_dropped);
    out.control_sent = get(own::stats.control_sent);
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
