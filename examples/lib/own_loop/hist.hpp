// Copyright 2026 Jeff Koftinoff <jeff.koftinoff@statusbar.com>
// SPDX-License-Identifier: MIT
#pragma once

/// A histogram one thread adds to and another takes and clears: each field
/// is an atomic, and a take may split one add between two takes, which
/// costs a reading its place in one take's counts and nothing else.
///
/// The least and the most are 32-bit, held to about 2.1 s: on this board a
/// 64-bit atomic takes a lock on every call, and a reading is a duration of
/// microseconds. The sum stays 64-bit.

#include "own_loop.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <limits>

namespace own {

class Hist
{
  public:
    explicit Hist(uint32_t const step_ns)
        : step_ns_{step_ns}
    {}

    void add(int64_t const ns) noexcept
    {
        auto const bin = std::clamp<int64_t>(ns / step_ns_, 0, APP_HIST_BINS - 1);
        (void)bins_[static_cast<size_t>(bin)].fetch_add(1, std::memory_order_relaxed);  // the old count is not wanted
        (void)count_.fetch_add(1, std::memory_order_relaxed);                           // nor here
        (void)sum_.fetch_add(ns, std::memory_order_relaxed);                            // nor here
        note_extremes(static_cast<int32_t>(std::clamp<int64_t>(ns, LEAST, MOST)));
    }

    void take(app_hist& out) noexcept
    {
        out.step_ns = step_ns_;
        out.count = count_.exchange(0, std::memory_order_relaxed);
        out.sum_ns = sum_.exchange(0, std::memory_order_relaxed);
        out.min_ns = widen(min_.exchange(MOST, std::memory_order_relaxed), MOST, std::numeric_limits<int64_t>::max());
        out.max_ns = widen(max_.exchange(LEAST, std::memory_order_relaxed), LEAST, std::numeric_limits<int64_t>::min());
        take_bins(out);
    }

  private:
    void take_bins(app_hist& out) noexcept
    {
        for (size_t i = 0; i < bins_.size(); ++i) {
            out.bins[i] = bins_[i].exchange(0, std::memory_order_relaxed);
        }
    }

    static constexpr int32_t LEAST{std::numeric_limits<int32_t>::min()};
    static constexpr int32_t MOST{std::numeric_limits<int32_t>::max()};

    /// @p held as the report's value: @p none, what no reading left, as @p empty.
    [[nodiscard]] static constexpr auto widen(int32_t const held, int32_t const none, int64_t const empty) noexcept -> int64_t
    {
        return held == none ? empty : held;
    }

    void note_extremes(int32_t const held) noexcept
    {
        lower(min_, held);
        raise(max_, held);
    }

    static void lower(std::atomic<int32_t>& at, int32_t const value) noexcept
    {
        int32_t seen = at.load(std::memory_order_relaxed);
        while (value < seen && !at.compare_exchange_weak(seen, value, std::memory_order_relaxed)) {
        }
    }

    static void raise(std::atomic<int32_t>& at, int32_t const value) noexcept
    {
        int32_t seen = at.load(std::memory_order_relaxed);
        while (value > seen && !at.compare_exchange_weak(seen, value, std::memory_order_relaxed)) {
        }
    }

    uint32_t step_ns_;
    std::atomic<uint32_t> count_{0};
    std::atomic<int64_t> sum_{0};
    std::atomic<int32_t> min_{MOST};
    std::atomic<int32_t> max_{LEAST};
    std::array<std::atomic<uint32_t>, APP_HIST_BINS> bins_{};
};

}  // namespace own
