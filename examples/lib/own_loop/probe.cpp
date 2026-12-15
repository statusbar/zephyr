// Copyright 2026 Jeff Koftinoff <jeff.koftinoff@statusbar.com>
// SPDX-License-Identifier: MIT

/// Bench timers on the cycle counter: see probe.hpp.

#include "probe.hpp"

#include "own_loop.h"

#include <soc.h>

#include <algorithm>

#include <zephyr/sys_clock.h>

namespace own {

namespace {

constexpr size_t MAX_PROBES = 32;
/// The DWT's lock access key (ARMv7-M, the Cortex-M7's DWT_LAR).
constexpr uint32_t DWT_UNLOCK = 0xC5AC'CE55U;

std::array<Probe*, MAX_PROBES> probes{};
size_t probe_count = 0;

OWN_PROBE_PLACE Probe overhead{"probe overhead", 4, ProbeOn::always};

/// Single writer: a load and a store, no read-modify-write.
template <typename T>
void bump(std::atomic<T>& at, T const by)
{
    at.store(at.load(std::memory_order_relaxed) + by, std::memory_order_relaxed);
}

}  // namespace

std::atomic<bool> probe_sampling{false};

Probe::Probe(char const* const name, uint32_t const step_cycles, ProbeOn const on) noexcept
    : name_{name}
    , step_{step_cycles}
    , on_{on}
{
    if (probe_count < MAX_PROBES) {
        probes[probe_count++] = this;
    }
}

void Probe::add(uint32_t const cycles) noexcept
{
    size_t const bin = std::min<size_t>(cycles / step_, PROBE_BINS - 1);
    bump(bins_[bin], 1U);
    bump(count_, 1U);
    sum_ += cycles;
    min_.store(std::min(min_.load(std::memory_order_relaxed), cycles), std::memory_order_relaxed);
    max_.store(std::max(max_.load(std::memory_order_relaxed), cycles), std::memory_order_relaxed);
}

void Probe::take(app_probe_stats& out) noexcept
{
    out.name = name_;
    out.every = on_ == ProbeOn::always ? 1U : PROBE_SAMPLE_EVERY;
    out.step_cycles = step_;
    take_totals(out);
    take_bins(out);
}

void Probe::take_totals(app_probe_stats& out) noexcept
{
    out.count = count_.exchange(0, std::memory_order_relaxed);
    out.sum_cycles = sum_;
    sum_ = 0;
    out.min_cycles = min_.exchange(UINT32_MAX, std::memory_order_relaxed);
    out.max_cycles = max_.exchange(0, std::memory_order_relaxed);
}

void Probe::take_bins(app_probe_stats& out) noexcept
{
    for (size_t i = 0; i < PROBE_BINS; ++i) {
        out.bins[i] = bins_[i].exchange(0, std::memory_order_relaxed);
    }
}

auto probe_cycles() noexcept -> uint32_t
{
    return DWT->CYCCNT;
}

void probes_start() noexcept
{
    CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk;
    DWT->LAR = DWT_UNLOCK;
    DWT->CTRL |= DWT_CTRL_CYCCNTENA_Msk;
}

}  // namespace own

extern "C" auto app_probe_count() -> uint32_t
{
    return static_cast<uint32_t>(own::probe_count);
}

extern "C" void app_probe_take(uint32_t const index, app_probe_stats* const out)
{
    own::probes[index]->take(*out);
}

extern "C" void app_probe_overhead_sample()
{
    own::ProbeScope const scope{own::overhead};
}

extern "C" auto app_probe_hz() -> uint32_t
{
    return static_cast<uint32_t>(sys_clock_hw_cycles_per_sec());
}
