// Copyright 2026 Jeff Koftinoff <jeff.koftinoff@statusbar.com>
// SPDX-License-Identifier: MIT

/// The entity's media work on the loop: see media.hpp. Nothing on its path
/// allocates, prints or waits. Its counters are atomics the shell takes and
/// clears (app_media_take).

#include "media.hpp"

#include "entity_control.h"
#include "gptp_control.hpp"
#include "hist.hpp"
#include "probe.hpp"
#include "statusbar/avb_entity/avb_entity_start_gate.hpp"
#include "statusbar/avb_entity/avb_entity_tone_controls.hpp"
#include "statusbar/ieee/ieee_base.hpp"
#include "statusbar/net/net_ethernet_driver_port.hpp"
#include "statusbar/realtime/realtime_clock.hpp"
#include "statusbar/sm/sm.hpp"
#include "steps.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <optional>

namespace {

using namespace statusbar;
using avb_entity::AvbEntityTones;

/// A packet run this late is made and dropped, not sent. A listener plays it 2 ms after it was due,
/// so one sent up to this late still arrives well before that, where a dropped one is a hole.
constexpr int64_t LATE_LIMIT_NS = 500'000;
/// How long the clock must have gone unchanged, after gPTP went live, before
/// the media runs: a listener may clock itself from our stream, so nothing
/// goes out while the clock settles (avb_entity_start_gate.hpp).
constexpr int64_t SETTLE_NS = 2'000'000'000;

/// Stream frames the ring holds: about 1.9 ms of two 8,000 and a 500 frame/s
/// stream, where the media step drains it every 50 us.
constexpr size_t RING_FRAMES = 32;
/// Stream frames a wake drains at most. The inputs bring about one a wake; a burst is worked off over
/// several wakes, so it does not hold up the packet due after it.
constexpr uint32_t DRAIN_PER_WAKE = 4;
/// The longest stream frame the ring holds: an 8-channel AAF frame is 426
/// octets with its tag.
constexpr size_t RING_FRAME_OCTETS = 512;

constexpr uint16_t VLAN_TPID = 0x8100;
constexpr uint16_t AVTP_ETHERTYPE = 0x22F0;
/// AVTP subtypes up to here are stream data; above are control (ADP, AECP, ACMP, MAAP).
constexpr uint8_t LAST_STREAM_SUBTYPE = 0x7F;

template <typename T>
void count(std::atomic<T>& counter, T const by = 1)
{
    (void)counter.fetch_add(by, std::memory_order_relaxed);  // the old value is not wanted
}

struct Counters
{
    std::atomic<uint32_t> ticks{0};
    std::atomic<uint32_t> late_ticks{0};
    std::atomic<uint32_t> restarts{0};
    std::atomic<uint32_t> anchors{0};
    std::atomic<uint32_t> held_wakes{0};
    std::atomic<uint32_t> held_frames{0};
    std::atomic<uint32_t> sends_held{0};
    std::atomic<uint32_t> drained{0};
    std::atomic<uint32_t> drains_skipped{0};
    std::atomic<uint32_t> ring_frames{0};
    std::atomic<uint32_t> ring_drops{0};
    std::atomic<uint32_t> ring_peak{0};
    std::atomic<uint32_t> sends{0};
    std::atomic<uint32_t> send_refused{0};
    std::atomic<uint32_t> off_loop_sends{0};
    own::Hist late{250};
};
Counters counters;

struct RingFrame
{
    uint16_t length{0};
    int64_t stamp_ns{0};
    std::array<uint8_t, RING_FRAME_OCTETS> octets{};
};

/// Only the loop reads or writes this.
struct State
{
    AvbEntityTones* entity{nullptr};
    std::array<RingFrame, RING_FRAMES> ring{};
    uint32_t head{0};
    uint32_t held{0};
    /// Frames this wake may still take from the ring.
    uint32_t drain_left{0};
    avb_entity::StartGate gate{avb_entity::StartGate::Config{.settle_ns = SETTLE_NS, .late_limit_ns = LATE_LIMIT_NS}};
    uint32_t clock_steps_seen{0};
    /// The gate holds the media: a frame sent now is counted (it should be none).
    bool holding{true};
    /// The media has run since boot: an anchor after this is a restart.
    bool started{false};
};
State state;

// ------------------------------------------------------------ the bench's probes

/// Where a packet's time goes, cut at the driver's send calls (probe.hpp): until the first send
/// (the media clock, the tones, the mix, the AAF encode and the frame), each send, between sends
/// (the CRF frame), after the last; and where a drain's goes, cut at the ring's takes: until the
/// first take, and each received frame's decode, listener bookkeeping and mix queueing.
OWN_PROBE_PLACE own::Probe packet_probe{"media packet", 960};
OWN_PROBE_PLACE own::Probe make_probe{"media packet until first send", 960};
OWN_PROBE_PLACE own::Probe send_probe{"media send", 48};
OWN_PROBE_PLACE own::Probe between_probe{"media between sends", 240};
OWN_PROBE_PLACE own::Probe after_probe{"media after last send", 240};
OWN_PROBE_PLACE own::Probe drain_probe{"media drain", 960};
OWN_PROBE_PLACE own::Probe rx_frame_probe{"media rx frame", 240};
OWN_PROBE_PLACE own::Probe rx_other_probe{"media rx setup and tail", 48};
OWN_PROBE_PLACE own::Probe pop_probe{"media ring pop", 48};

/// Where the packet or the drain in hand has got to. Only the loop touches it.
struct Marks
{
    uint32_t at{0};
    uint32_t sends{0};
    bool in_packet{false};
    bool in_drain{false};
    bool took{false};
};
Marks marks;

void mark_send_begin()
{
    if (!marks.in_packet) {
        return;
    }
    uint32_t const now = own::probe_cycles();
    (marks.sends == 0 ? make_probe : between_probe).add(now - marks.at);
    marks.at = now;
}

void mark_send_end()
{
    if (!marks.in_packet) {
        return;
    }
    uint32_t const now = own::probe_cycles();
    send_probe.add(now - marks.at);
    marks.at = now;
    ++marks.sends;
}

void mark_take(bool const got)
{
    if (!marks.in_drain) {
        return;
    }
    uint32_t const now = own::probe_cycles();
    (marks.took ? rx_frame_probe : rx_other_probe).add(now - marks.at);
    marks.took = got;
    marks.at = now;
}

// ------------------------------------------------------------ the ring

[[nodiscard]] auto doublet_at(std::span<uint8_t const> const octets, size_t const at) -> uint16_t
{
    ieee::doublet_t value{};
    (void)ieee::load_unchecked(octets.subspan(at, 2), &value);  // the caller checked the length
    return static_cast<uint16_t>(value);
}

/// A stream data frame: tagged, AVTP after the tag, a stream subtype.
[[nodiscard]] auto is_stream_frame(std::span<uint8_t const> const octets) -> bool
{
    return octets.size() > 18 && doublet_at(octets, 12) == VLAN_TPID && doublet_at(octets, 16) == AVTP_ETHERTYPE &&
        octets[18] <= LAST_STREAM_SUBTYPE;
}

void put(h7::ReceivedFrame const& frame)
{
    auto& slot = state.ring[(state.head + state.held) % RING_FRAMES];
    slot.length = static_cast<uint16_t>(frame.octets.size());
    slot.stamp_ns = frame.stamp_ns.value_or(0);
    std::ranges::copy(frame.octets, slot.octets.begin());
    ++state.held;
    count(counters.ring_frames);
}

/// The bench's watchers shown a received stream frame (steps.hpp).
void watch_received(h7::ReceivedFrame const& frame)
{
    app::watch_stream_frame(frame.octets, frame.stamp_ns.value_or(0));
    app::watch_rx_cut(frame.octets);
}

[[nodiscard]] auto on_stream(h7::ReceivedFrame const& frame) -> bool
{
    if (!is_stream_frame(frame.octets)) {
        return false;
    }
    bool const room = state.held < RING_FRAMES && frame.octets.size() <= RING_FRAME_OCTETS;
    watch_received(frame);
    if (room) {
        put(frame);
    } else {
        count(counters.ring_drops);
    }
    counters.ring_peak.store(std::max(counters.ring_peak.load(std::memory_order_relaxed), state.held), std::memory_order_relaxed);
    return true;
}

[[nodiscard]] auto pop_into(std::span<uint8_t> const into) -> net::DriverFrame
{
    auto const& slot = state.ring[state.head];
    size_t const length = std::min<size_t>(slot.length, into.size());
    std::copy_n(slot.octets.begin(), length, into.begin());
    state.head = (state.head + 1) % RING_FRAMES;
    --state.held;
    return net::DriverFrame{.length = length, .hardware_ns = slot.stamp_ns};
}

[[nodiscard]] auto take(std::span<uint8_t> const into) -> std::optional<net::DriverFrame>
{
    if (!own::on_loop_thread() || state.held == 0 || state.drain_left == 0) {
        mark_take(false);
        return std::nullopt;
    }
    --state.drain_left;
    mark_take(true);
    own::ProbeScope const scope{pop_probe};
    return pop_into(into);
}

// ------------------------------------------------------------ sending

/// A send's start marked, and its frame shown to the bench's cut watcher.
void begin_send(std::span<uint8_t const> const frame)
{
    mark_send_begin();
    app::watch_tx_cut(frame);
}

/// A send counted, as the MAC took it or refused it.
void note_send(bool const sent)
{
    count(sent ? counters.sends : counters.send_refused);
    count(counters.sends_held, state.holding ? 1U : 0U);
    if (sent) {
        own::loop_note_stream_sent();
    }
}

[[nodiscard]] auto send(std::span<uint8_t const> const frame) -> Status
{
    if (!own::on_loop_thread()) {
        count(counters.off_loop_sends);
        return failure(std::errc::operation_not_permitted);
    }
    begin_send(frame);
    auto sent = own::loop_mac().send(frame, app::tx_tag_of(frame), false);
    mark_send_end();
    note_send(static_cast<bool>(sent));
    return sent;
}

// ------------------------------------------------------------ the media step

[[nodiscard]] auto point(int64_t const ns) -> sm::TimePoint
{
    return sm::TimePoint{std::chrono::nanoseconds{ns}};
}

/// A packet made and sent, its parts timed (the bench's probes).
void finish_packet(uint32_t const begun)
{
    uint32_t const end = own::probe_cycles();
    (marks.sends > 0 ? after_probe : make_probe).add(end - marks.at);  // with no send, all of it was making
    packet_probe.add(end - begun);
    marks.in_packet = false;
}

void timed_packet(
    sm::TimePoint const due, realtime::MonotonicRawClock::time_point const raw_now, AvbEntityTones::PacketSend const send)
{
    uint32_t const begun = own::probe_cycles();
    marks = Marks{.at = begun, .sends = 0, .in_packet = true};
    state.entity->process_audio(due, raw_now, send);
    finish_packet(begun);
}

void run_packet(
    sm::TimePoint const due, realtime::MonotonicRawClock::time_point const raw_now, AvbEntityTones::PacketSend const send)
{
    if (packet_probe.recording()) {
        timed_packet(due, raw_now, send);
        return;
    }
    state.entity->process_audio(due, raw_now, send);
}

void finish_drain(uint32_t const begun)
{
    mark_take(false);
    marks.in_drain = false;
    drain_probe.add(own::probe_cycles() - begun);
}

/// The received stream frames drained, their parts timed (the bench's probes).
[[nodiscard]] auto timed_drain(int64_t const now_ns, realtime::MonotonicRawClock::time_point const raw_now) -> size_t
{
    uint32_t const begun = own::probe_cycles();
    marks = Marks{.at = begun, .in_drain = true};
    size_t const drained = state.entity->drain_stream_rx(realtime::GptpClock0::from_ns(now_ns), raw_now);
    finish_drain(begun);
    return drained;
}

[[nodiscard]] auto run_drain(int64_t const now_ns, realtime::MonotonicRawClock::time_point const raw_now) -> size_t
{
    if (drain_probe.recording()) {
        return timed_drain(now_ns, raw_now);
    }
    return state.entity->drain_stream_rx(realtime::GptpClock0::from_ns(now_ns), raw_now);
}

/// The packet due at @p due, @p late_ns after it: sent, or dropped when too late.
void run_due(sm::TimePoint const due, int64_t const late_ns, realtime::MonotonicRawClock::time_point const raw_now)
{
    bool const too_late = late_ns >= LATE_LIMIT_NS;
    app::timeline_packet(own::loop_uptime_ns(), late_ns, too_late);
    counters.late.add(late_ns);
    count(counters.late_ticks, too_late ? 1U : 0U);
    run_packet(due, raw_now, too_late ? AvbEntityTones::PacketSend::drop_late : AvbEntityTones::PacketSend::now);
}

/// The packet the media clock says is due, as the start gate rules (avb_entity_start_gate.hpp): held
/// while the clock settles; the first after a hold anchors the media clock, told the wake's time; then
/// each runs told its due time, dropped when too late. Whether one ran.
[[nodiscard]] auto serve_tick(int64_t const now_ns, realtime::MonotonicRawClock::time_point const raw_now) -> bool
{
    auto const due = state.entity->next_packet_due();
    std::optional<int64_t> const late_ns = due ? std::optional<int64_t>{now_ns - due->time_since_epoch().count()} : std::nullopt;
    switch (state.gate.action(own::loop_uptime_ns(), late_ns)) {
        case avb_entity::PacketAction::hold:
        case avb_entity::PacketAction::wait:
            return false;
        case avb_entity::PacketAction::anchor:
            app::timeline_anchor(own::loop_uptime_ns());
            count(counters.anchors);
            count(counters.restarts, state.started ? 1U : 0U);
            state.started = true;
            run_packet(point(now_ns), raw_now, AvbEntityTones::PacketSend::now);
            return true;
        case avb_entity::PacketAction::send:
        case avb_entity::PacketAction::drop_late:
            break;
    }
    run_due(*due, *late_ns, raw_now);
    return true;
}

/// serve_tick(), counted.
[[nodiscard]] auto tick(int64_t const now_ns, realtime::MonotonicRawClock::time_point const raw_now) -> bool
{
    bool const ticked = serve_tick(now_ns, raw_now);
    count(counters.ticks, ticked ? 1U : 0U);
    return ticked;
}

/// run_drain(), counted and on the timeline.
[[nodiscard]] auto drain(int64_t const now_ns, realtime::MonotonicRawClock::time_point const raw_now) -> size_t
{
    size_t const drained = run_drain(now_ns, raw_now);
    count(counters.drained, static_cast<uint32_t>(drained));
    app::timeline_drained(own::loop_uptime_ns(), static_cast<uint32_t>(drained));
    return drained;
}

/// Whether the packet after the one just run is due already: the media is behind its clock.
[[nodiscard]] auto behind(int64_t const now_ns) -> bool
{
    auto const due = state.entity->next_packet_due();
    return due && now_ns - due->time_since_epoch().count() >= 0;
}

/// The inputs' turn, once the output has had its own. While the media is behind its clock the inputs
/// wait, and the ring drops what it has no room for: an overload costs input frames, which the mix
/// mutes, and not the output's packets, which a listener may take its clock from.
[[nodiscard]] auto drain_unless_behind(int64_t const now_ns, realtime::MonotonicRawClock::time_point const raw_now) -> size_t
{
    if (behind(now_ns)) {
        count(counters.drains_skipped);
        return 0;
    }
    state.drain_left = DRAIN_PER_WAKE;
    return drain(now_ns, raw_now);
}

/// The gate told what changed: gPTP live or not, and any step of the clock since the last wake.
void tell_gate()
{
    int64_t const uptime = own::loop_uptime_ns();
    state.gate.gptp_live(own::gptp_live(), uptime);
    uint32_t const steps = own::loop_clock_steps();
    if (steps != state.clock_steps_seen) {
        state.clock_steps_seen = steps;
        state.gate.clock_changed(uptime);
    }
    state.holding = !state.gate.settled(uptime);
}

/// While the media holds, what the inputs brought is let go uncounted by the listener: its frames'
/// times mean nothing against a clock still settling.
void let_go_held_frames()
{
    count(counters.held_wakes);
    count(counters.held_frames, state.held);
    state.head = (state.head + state.held) % RING_FRAMES;
    state.held = 0;
}

[[nodiscard]] auto media(int64_t const now_ns) -> bool
{
    tell_gate();
    if (state.holding) {
        (void)state.gate.action(own::loop_uptime_ns(), std::nullopt);  // the gate forgets its anchor
        let_go_held_frames();
        return false;
    }
    auto const raw_now = realtime::read_monotonic_raw();
    bool const ticked = tick(now_ns, raw_now);
    size_t const drained = drain_unless_behind(now_ns, raw_now);
    return ticked || drained > 0;
}

}  // namespace

namespace app {

void media_register_driver(ieee::Eui48 const& address)
{
    net::set_ethernet_driver(net::EthernetDriver{
        .address = address,
        .interface_index = 1,
        .send = [](std::span<uint8_t const> const frame) { return send(frame); },
        .take = [](uint16_t /*ethertype*/, std::span<uint8_t> const into) { return take(into); }});
}

auto media_hooks(AvbEntityTones& entity, sg14::inplace_function<void(), 16> wake_control) -> own::LoopHooks
{
    state.entity = &entity;
    return own::LoopHooks{
        .on_stream = [](h7::ReceivedFrame const& f) { return on_stream(f); },
        .media = [](int64_t const now_ns) { return media(now_ns); },
        .on_sent = [](h7::SentFrame const& sent) { app::watch_tx_sent(sent.tag); },
        .wake_control = std::move(wake_control),
        .deliver_control = true};
}

}  // namespace app

namespace {

template <typename T>
[[nodiscard]] auto take_count(std::atomic<T>& counter) -> T
{
    return counter.exchange(0, std::memory_order_relaxed);
}

void take_ring(app_media_stats& out)
{
    out.ring_frames = take_count(counters.ring_frames);
    out.ring_drops = take_count(counters.ring_drops);
    out.ring_peak = take_count(counters.ring_peak);
    out.sends = take_count(counters.sends);
    out.send_refused = take_count(counters.send_refused);
    out.off_loop_sends = take_count(counters.off_loop_sends);
}

void take_ticks(app_media_stats& out)
{
    out.ticks = take_count(counters.ticks);
    out.late_ticks = take_count(counters.late_ticks);
    out.restarts = take_count(counters.restarts);
    out.anchors = take_count(counters.anchors);
    out.drained = take_count(counters.drained);
    out.drains_skipped = take_count(counters.drains_skipped);
}

void take_holds(app_media_stats& out)
{
    out.held_wakes = take_count(counters.held_wakes);
    out.held_frames = take_count(counters.held_frames);
    out.sends_held = take_count(counters.sends_held);
}

}  // namespace

extern "C" void app_media_take(app_media_stats* const out)
{
    take_ticks(*out);
    take_holds(*out);
    take_ring(*out);
    counters.late.take(out->late);
}
