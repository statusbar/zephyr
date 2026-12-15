// Copyright 2026 Jeff Koftinoff <jeff.koftinoff@statusbar.com>
// SPDX-License-Identifier: MIT

/// The bench's test streams: see test_stream.hpp. Everything here runs on
/// the loop, and nothing allocates, prints or waits.

#include "test_stream.hpp"

#include "eth_control.h"
#include "hist.hpp"
#include "test_frames.hpp"

#include <array>
#include <atomic>
#include <cstdint>
#include <optional>

namespace app {

namespace {

/// The test stream's period, and how late a frame may go before it is dropped.
constexpr int64_t PERIOD_NS = 125'000;
constexpr int64_t LATE_LIMIT_NS = 100'000;
/// A due time this far behind means the clock stepped: the grid starts again.
constexpr int64_t REGRID_NS = 1'000'000;
/// The test frames' AVTP time: the due time and this.
constexpr int64_t TRANSIT_NS = 2'000'000;
/// A test frame this long after the last starts a new run.
constexpr int64_t NEW_RUN_NS = 100'000'000;

template <typename T>
void count(std::atomic<T>& counter, T const by = 1)
{
    (void)counter.fetch_add(by, std::memory_order_relaxed);  // the old value is not wanted
}

struct Stats
{
    std::atomic<uint32_t> rx_frames{0};
    std::atomic<uint32_t> rx_lost{0};
    std::atomic<uint32_t> rx_out_of_order{0};
    std::atomic<uint32_t> rx_no_stamp{0};
    std::atomic<uint32_t> rx_first{0};
    std::atomic<uint32_t> rx_last{0};
    own::Hist rx_gap{250};

    std::atomic<uint32_t> tx_sent{0};
    std::atomic<uint32_t> tx_late_dropped{0};
    std::atomic<uint32_t> tx_ring_full{0};
    std::atomic<uint32_t> tx_regrids{0};
    own::Hist tx_wake_late{250};
    own::Hist tx_wire_late{250};

    std::atomic<uint32_t> talker_request{0};
    std::atomic<uint32_t> talker_remaining{0};
};
Stats stats;

/// Only the loop reads or writes this.
struct State
{
    int64_t now_ns{0};

    bool rx_started{false};
    uint32_t rx_expected{0};
    bool rx_have_stamp{false};
    int64_t rx_last_stamp{0};

    uint32_t tx_count{0};
    int64_t tx_due{0};
    std::array<int64_t, H7_MAC_TX_DESCRIPTORS> tx_due_of{};
};
State state;

// ------------------------------------------------------------ the Pi's stream

void note_gap(int64_t const stamp)
{
    if (state.rx_have_stamp) {
        stats.rx_gap.add(stamp - state.rx_last_stamp);
    }
    state.rx_last_stamp = stamp;
    state.rx_have_stamp = true;
}

void note_count(uint32_t const at)
{
    if (!state.rx_started) {
        stats.rx_first.store(at, std::memory_order_relaxed);
        state.rx_started = true;
    } else if (at > state.rx_expected) {
        count(stats.rx_lost, at - state.rx_expected);
    } else if (at < state.rx_expected) {
        count(stats.rx_out_of_order);
    }
    state.rx_expected = at + 1;
    stats.rx_last.store(at, std::memory_order_relaxed);
}

/// A frame this long after the last one starts a new run of the test: its
/// count starts again and the gap is not a gap in the stream.
void begin_run_if_idle(std::optional<int64_t> const stamp)
{
    if (stamp && state.rx_have_stamp && *stamp - state.rx_last_stamp > NEW_RUN_NS) {
        state.rx_started = false;
        state.rx_have_stamp = false;
    }
}

void note_test_frame(TestStreamHeader const& h, std::optional<int64_t> const stamp)
{
    begin_run_if_idle(stamp);
    count(stats.rx_frames);
    note_count(static_cast<uint32_t>(h.count));
    if (stamp) {
        note_gap(*stamp);
    } else {
        count(stats.rx_no_stamp);
        state.rx_have_stamp = false;
    }
}

[[nodiscard]] auto on_stream(h7::ReceivedFrame const& frame) -> bool
{
    auto const header = read_test_frame(frame.octets);
    if (!header || header->ethernet.dest_mac != PI_TO_BOARD) {
        return false;
    }
    note_test_frame(*header, frame.stamp_ns);
    return true;
}

// ------------------------------------------------------------ the board's stream

void on_sent(h7::SentFrame const& sent)
{
    if (sent.stamp_ns) {
        stats.tx_wire_late.add(*sent.stamp_ns - state.tx_due_of[sent.tag % state.tx_due_of.size()]);
    }
}

void start_talker()
{
    uint32_t const asked = stats.talker_request.exchange(0, std::memory_order_relaxed);
    if (asked == 0) {
        return;
    }
    stats.talker_remaining.store(asked, std::memory_order_relaxed);
    // The first frame on the grid of 125 us a millisecond on.
    state.tx_due = ((state.now_ns / PERIOD_NS) + 8) * PERIOD_NS;
}

void send_test_frame(int64_t const late)
{
    auto& mac = own::loop_mac();
    auto const frame = make_test_frame(mac.address(), state.tx_count, static_cast<uint32_t>(state.tx_due + TRANSIT_NS));
    state.tx_due_of[state.tx_count % state.tx_due_of.size()] = state.tx_due;
    auto const sent = mac.send(frame, state.tx_count, true);
    count(sent ? stats.tx_sent : stats.tx_ring_full);
    stats.tx_wake_late.add(late);
    own::loop_note_stream_sent();
}

void talker_due()
{
    int64_t const late = state.now_ns - state.tx_due;
    if (late >= REGRID_NS) {
        count(stats.tx_regrids);
        state.tx_due = ((state.now_ns / PERIOD_NS) + 1) * PERIOD_NS;
        return;
    }
    if (late >= LATE_LIMIT_NS) {
        count(stats.tx_late_dropped);
    } else {
        send_test_frame(late);
    }
    ++state.tx_count;
    state.tx_due += PERIOD_NS;
    (void)stats.talker_remaining.fetch_sub(1, std::memory_order_relaxed);  // the old count is not wanted
}

[[nodiscard]] auto media(int64_t const now_ns) -> bool
{
    state.now_ns = now_ns;
    start_talker();
    bool const due = stats.talker_remaining.load(std::memory_order_relaxed) > 0 && now_ns >= state.tx_due;
    if (due) {
        talker_due();
    }
    return due;
}

}  // namespace

auto test_stream_hooks(statusbar::sg14::inplace_function<void(), 16> wake_control) -> own::LoopHooks
{
    return own::LoopHooks{
        .on_stream = [](h7::ReceivedFrame const& f) { return on_stream(f); },
        .media = [](int64_t const now_ns) { return media(now_ns); },
        .on_sent = [](h7::SentFrame const& s) { on_sent(s); },
        .wake_control = std::move(wake_control),
        .deliver_control = false};
}

}  // namespace app

// ------------------------------------------------------------ the shell's

namespace {

template <typename T>
[[nodiscard]] auto take(std::atomic<T>& counter) -> T
{
    return counter.exchange(0, std::memory_order_relaxed);
}

void take_counts(app_stream_stats& out)
{
    out.first_count = app::stats.rx_first.load(std::memory_order_relaxed);
    out.last_count = app::stats.rx_last.load(std::memory_order_relaxed);
    app::stats.rx_gap.take(out.gap);
}

void take_talker_spreads(app_talker_stats& out)
{
    out.remaining = app::stats.talker_remaining.load(std::memory_order_relaxed);
    app::stats.tx_wake_late.take(out.wake_late);
    app::stats.tx_wire_late.take(out.wire_late);
}

}  // namespace

extern "C" void app_stream_take(app_stream_stats* const out)
{
    out->frames = take(app::stats.rx_frames);
    out->lost = take(app::stats.rx_lost);
    out->out_of_order = take(app::stats.rx_out_of_order);
    out->no_stamp = take(app::stats.rx_no_stamp);
    take_counts(*out);
}

extern "C" void app_talker_start(uint32_t const frames)
{
    app::stats.talker_request.store(frames, std::memory_order_relaxed);
}

extern "C" void app_talker_take(app_talker_stats* const out)
{
    out->sent = take(app::stats.tx_sent);
    out->late_dropped = take(app::stats.tx_late_dropped);
    out->ring_full = take(app::stats.tx_ring_full);
    out->regrids = take(app::stats.tx_regrids);
    take_talker_spreads(*out);
}
