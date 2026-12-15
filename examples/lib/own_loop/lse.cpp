// Copyright 2026 Jeff Koftinoff <jeff.koftinoff@statusbar.com>
// SPDX-License-Identifier: MIT

/// The main clock's rate by the LSE: see lse.hpp.

#include "lse.hpp"

#include "hist.hpp"
#include "lse_capture.hpp"
#include "own_loop.h"
#include "statusbar/realtime/realtime_rate_reference.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <optional>

namespace own {

namespace {

using statusbar::realtime::RateCounts;
using statusbar::realtime::RateReference;

/// LSE edges per capture: 8 is 244 us, about 58,600 ticks of a 240 MHz
/// counter, inside its 16-bit wrap with room for the RC's 1 %.
constexpr uint32_t PER_CAPTURE = 8;
/// Windows, in 50 us wakes: 1 ms and 10 ms for how fast the rate moves, 10
/// ms for feed-forward, and 125 ms for the log.
constexpr uint32_t WAKES_1MS = 20;
constexpr uint32_t WAKES_10MS = 200;
constexpr uint32_t WAKES_LOG = 2'500;
/// The logs' sizes: an app that keeps a long run's log sets them
/// (own_loop.cmake).
constexpr size_t LOG_ENTRIES = OWN_LOOP_LOG_ENTRIES;
/// Steps are rarer than log entries: about one a second at worst.
constexpr size_t STEP_ENTRIES = std::min<size_t>(OWN_LOOP_LOG_ENTRIES, 1'024);

/// The windows' rate changes, in ppb, in bins of 1 ppm.
struct Window
{
    RateCounts at{};
    std::optional<double> last{};
    Hist changes{1000};
};

struct State
{
    h7::LseCapture capture{};
    std::optional<RateReference> reference;
    uint32_t wakes{0};
    Window ms1{};
    Window ms10{};
    double rate{1.0};
    bool changed{false};
};
State state;

/// Feed-forward, at first as the build chose (OWN_LOOP_LSE_FEED_FORWARD); the
/// shell turns it off and on, so both can be measured on one build.
std::atomic<bool> feed_forward{OWN_LOOP_LSE_FEED_FORWARD != 0};
/// The shell changed feed_forward: the loop gives the MAC its rate again.
std::atomic<bool> switched{false};

std::array<app_lse_sample, LOG_ENTRIES> samples{};
std::atomic<uint32_t> samples_written{0};
std::array<app_lse_step, STEP_ENTRIES> steps{};
std::atomic<uint32_t> steps_written{0};

[[nodiscard]] auto minus(RateCounts const& a, RateCounts const& b) -> RateCounts
{
    return RateCounts{
        .counter_ticks = a.counter_ticks - b.counter_ticks, .reference_cycles = a.reference_cycles - b.reference_cycles};
}

/// The window from @p w's last boundary to now: its rate, and its change
/// from the window before into @p w's histogram.
auto close_window(Window& w) -> std::optional<double>
{
    auto const& totals = state.reference->totals();
    auto const ratio = state.reference->ratio_of(minus(totals, w.at));
    if (ratio && w.last) {
        w.changes.add(std::llround(std::abs(*ratio - *w.last) * 1e9));
    }
    w.at = totals;
    w.last = ratio;
    return ratio;
}

void log_sample(int64_t const now_ns)
{
    auto const& totals = state.reference->totals();
    uint32_t const at = samples_written.load(std::memory_order_relaxed);
    samples[at % LOG_ENTRIES] = app_lse_sample{.ptp_ns = now_ns, .ticks = totals.counter_ticks, .cycles = totals.reference_cycles};
    samples_written.store(at + 1, std::memory_order_release);
}

void read_capture()
{
    auto const value = state.capture.poll();
    if (!value) {
        return;
    }
    if (value->lost_before) {
        state.reference->lost();
    }
    state.reference->capture(value->counter);
}

void close_10ms()
{
    auto const ratio = close_window(state.ms10);
    if (ratio) {
        state.rate = *ratio;
        state.changed = true;
    }
}

}  // namespace

auto lse_start(uint32_t const hclk_hz) -> bool
{
    uint32_t const timer_hz = h7::LseCapture::timer_hz(hclk_hz);
    state.reference.emplace(statusbar::realtime::RateReferenceConfig{
        .reference_hz = 32'768,
        .counter_hz = timer_hz,
        .cycles_per_capture = PER_CAPTURE,
        .counter_bits = 16,
        .max_deviation = 0.05});
    return state.capture.start(PER_CAPTURE);
}

void lse_wake(int64_t const now_ns)
{
    if (!state.reference) {
        return;
    }
    read_capture();
    ++state.wakes;
    if (state.wakes % WAKES_1MS == 0) {
        (void)close_window(state.ms1);  // only its change is wanted
    }
    if (state.wakes % WAKES_10MS == 0) {
        close_10ms();
    }
    if (state.wakes % WAKES_LOG == 0) {
        log_sample(now_ns);
    }
}

auto lse_rate_for(double const commanded) -> double
{
    state.changed = false;
    return feed_forward.load(std::memory_order_relaxed) ? commanded / state.rate : commanded;
}

auto lse_rate_changed() -> bool
{
    bool const now_switched = switched.exchange(false, std::memory_order_relaxed);
    return now_switched || (feed_forward.load(std::memory_order_relaxed) && state.changed);
}

void lse_totals(uint64_t& ticks, uint64_t& cycles)
{
    ticks = state.reference ? state.reference->totals().counter_ticks : 0;
    cycles = state.reference ? state.reference->totals().reference_cycles : 0;
}

void lse_note_step(int64_t const now_ns, int64_t const delta_ns)
{
    uint32_t const at = steps_written.load(std::memory_order_relaxed);
    steps[at % STEP_ENTRIES] = app_lse_step{.ptp_ns = now_ns, .delta_ns = delta_ns};
    steps_written.store(at + 1, std::memory_order_release);
}

}  // namespace own

// ------------------------------------------------------------ the shell's

namespace {

void app_lse_get_counts(app_lse_status* const out)
{
    auto const& r = own::state.reference;
    out->captures = r ? r->captures() : 0;
    out->losses = r ? r->losses() : 0;
    out->glitches = r ? r->glitches() : 0;
}

}  // namespace

extern "C" void app_lse_get(app_lse_status* const out)
{
    auto const& s = own::state;
    out->ready = h7::LseCapture::lse_ready();
    out->drive = h7::LseCapture::lse_drive();
    out->running = s.reference.has_value();
    out->rate_ppm = (s.rate - 1.0) * 1e6;
    out->feed_forward = own::feed_forward.load(std::memory_order_relaxed);
    app_lse_get_counts(out);
}

extern "C" void app_lse_set_feed_forward(bool const on)
{
    own::feed_forward.store(on, std::memory_order_relaxed);
    own::switched.store(true, std::memory_order_relaxed);
}

extern "C" void app_lse_take_changes(app_hist* const ms1, app_hist* const ms10)
{
    own::state.ms1.changes.take(*ms1);
    own::state.ms10.changes.take(*ms10);
}

extern "C" auto app_lse_sample_at(uint32_t const index, app_lse_sample* const out) -> bool
{
    uint32_t const written = own::samples_written.load(std::memory_order_acquire);
    if (index >= written || written - index > own::LOG_ENTRIES) {
        return false;
    }
    *out = own::samples[index % own::LOG_ENTRIES];
    return true;
}

extern "C" auto app_lse_samples_written() -> uint32_t
{
    return own::samples_written.load(std::memory_order_acquire);
}

extern "C" auto app_lse_step_at(uint32_t const index, app_lse_step* const out) -> bool
{
    uint32_t const written = own::steps_written.load(std::memory_order_acquire);
    if (index >= written || written - index > own::STEP_ENTRIES) {
        return false;
    }
    *out = own::steps[index % own::STEP_ENTRIES];
    return true;
}

extern "C" auto app_lse_steps_written() -> uint32_t
{
    return own::steps_written.load(std::memory_order_acquire);
}
