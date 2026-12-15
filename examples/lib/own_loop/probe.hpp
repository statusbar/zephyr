// Copyright 2026 Jeff Koftinoff <jeff.koftinoff@statusbar.com>
// SPDX-License-Identifier: MIT
#pragma once

/// Bench timers on the Cortex-M7's cycle counter (DWT CYCCNT): where the
/// loop's and the media step's time goes (docs/ZEPHYR_OPTIMIZATION_PLAN).
///
/// A Probe is a named histogram of cycle counts. Each is written by one
/// thread only, with plain loads and stores, and taken and cleared by the
/// shell's `eth probes`, which may now and then read a count half written:
/// a bench aid, not a record. Probes register themselves when they are
/// made, so a file only defines its own.
///
/// The loop has 3 % of its time spare under the Mac's streams, so timing
/// every wake would itself overload it. A probe on the loop's path records
/// only the wakes the loop samples, one in PROBE_SAMPLE_EVERY; the others
/// cost it a load and a branch. A probe on another thread records always.
/// `eth probes` shows what an empty pair of reads costs ("probe overhead").

#include "own_loop.h"

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>

#include <zephyr/linker/section_tags.h>

/// Where a probe lives: DTCM, which the loop does not use, so the bench's
/// timers cost main RAM nothing. Written before each probe's definition.
#define OWN_PROBE_PLACE __dtcm_bss_section

namespace own {

/// Bins of each probe's histogram; the last also takes everything longer.
constexpr size_t PROBE_BINS = APP_PROBE_BINS;
/// The loop samples one wake in this many.
constexpr uint32_t PROBE_SAMPLE_EVERY = 8;

/// Whether the loop's probes record this wake: the loop sets it at each wake.
extern std::atomic<bool> probe_sampling;

/// Which wakes a probe records.
enum class ProbeOn : uint8_t
{
    sampled_wakes,
    always,
};

class Probe
{
  public:
    /// A probe called @p name with bins @p step_cycles wide.
    Probe(char const* name, uint32_t step_cycles, ProbeOn on = ProbeOn::sampled_wakes) noexcept;

    /// Whether it records now.
    [[nodiscard]] auto recording() const noexcept -> bool
    {
        return on_ == ProbeOn::always || probe_sampling.load(std::memory_order_relaxed);
    }

    void add(uint32_t cycles) noexcept;

    [[nodiscard]] auto name() const noexcept -> char const* { return name_; }

    /// Its counts into @p out, cleared.
    void take(app_probe_stats& out) noexcept;

  private:
    void take_totals(app_probe_stats& out) noexcept;
    void take_bins(app_probe_stats& out) noexcept;

    char const* name_;
    uint32_t step_;
    ProbeOn on_;
    std::atomic<uint32_t> count_{0};
    /// 64 bits, so not atomic on this CPU: the writer's add and the
    /// shell's clear may cross, losing one reading's cycles.
    uint64_t sum_{0};
    std::atomic<uint32_t> min_{UINT32_MAX};
    std::atomic<uint32_t> max_{0};
    std::array<std::atomic<uint32_t>, PROBE_BINS> bins_{};
};

/// The cycle counter now.
[[nodiscard]] auto probe_cycles() noexcept -> uint32_t;

/// Starts the cycle counter: once, before any probe is read.
void probes_start() noexcept;

/// Adds the cycles from its making to its end to a probe.
class ProbeScope
{
  public:
    explicit ProbeScope(Probe& probe) noexcept
        : probe_{probe}
        , on_{probe.recording()}
        , begun_{on_ ? probe_cycles() : 0U}
    {}
    ProbeScope(ProbeScope const&) = delete;
    auto operator=(ProbeScope const&) -> ProbeScope& = delete;
    ~ProbeScope()
    {
        if (on_) {
            probe_.add(probe_cycles() - begun_);
        }
    }

  private:
    Probe& probe_;
    bool on_;
    uint32_t begun_;
};

}  // namespace own
