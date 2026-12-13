// Copyright 2026 Jeff Koftinoff <jeff.koftinoff@statusbar.com>
// SPDX-License-Identifier: MIT

#pragma once

/// The launch times of a stream's AVTPDUs, and which of them an opportunity
/// to transmit may send: traffic shaping in software.
///
/// The stream's packets have launch times on a fixed grid of gPTP time. A
/// timer on any local clock gives opportunities to transmit, more often
/// than the grid's interval. At an opportunity the schedule is told the gPTP
/// time. A packet whose launch time has come is sent at that opportunity,
/// so its departure is quantized to the timer: it leaves at the first
/// opportunity at or after its launch time. A packet found a whole late
/// limit or more after its launch time is never sent, and is counted. The
/// limit is longer than the timer's period, and the difference is the
/// budget for an opportunity that comes late. So gPTP time alone sets the
/// packet rate, and the timer's own rate and its error do not matter while
/// it is faster than the grid.
///
/// Nothing here reads a clock.

#include <algorithm>
#include <cstdint>
#include <optional>

namespace app {

/// One packet that an opportunity may send.
struct Launch
{
    int64_t launch_ns{0};  ///< its launch time, in gPTP time
    uint32_t slot{0};      ///< its place on the grid, counted from the start
    int64_t late_ns{0};    ///< how long after its launch time the opportunity came
};

class LaunchSchedule
{
  public:
    /// A time this far from the next launch time, either way, is a step of
    /// the clock and no lateness: the grid is taken up again from that time.
    static constexpr int64_t STEP_NS = 1'000'000'000;

    /// @p late_limit_ns is under @p interval_ns, so no opportunity has two
    /// packets to send.
    constexpr LaunchSchedule(int64_t const interval_ns, int64_t const late_limit_ns) noexcept
        : interval_ns_{interval_ns}
        , late_limit_ns_{late_limit_ns}
    {
    }

    /// The first launch time is the second grid point after @p now_ns: the
    /// grid is the multiples of the interval, and no start is a late one.
    constexpr void start(int64_t const now_ns) noexcept { next_ns_ = (now_ns / interval_ns_ + 2) * interval_ns_; }

    /// Told the time at an opportunity: the packet to send now, if one is
    /// due. At most one is, since the late limit is under the interval.
    /// Packets found the late limit or more after their launch time are
    /// counted here.
    [[nodiscard]] constexpr auto due(int64_t const now_ns) noexcept -> std::optional<Launch>
    {
        int64_t late_ns = now_ns - next_ns_;
        if (late_ns > STEP_NS || late_ns < -STEP_NS) {
            restart_after_step(now_ns);
            return std::nullopt;
        }
        if (late_ns >= late_limit_ns_) {
            late_ns = skip_missed(late_ns);
        }
        return late_ns < 0 ? std::nullopt : std::optional<Launch>{take(late_ns)};
    }

    /// Packets not sent because they were found too late.
    [[nodiscard]] constexpr auto dropped() const noexcept -> uint32_t { return dropped_; }
    /// The latest that any of them was found.
    [[nodiscard]] constexpr auto dropped_late_max_ns() const noexcept -> int64_t { return dropped_late_max_ns_; }
    /// Times the clock stepped (STEP_NS).
    [[nodiscard]] constexpr auto clock_steps() const noexcept -> uint32_t { return clock_steps_; }

    constexpr void clear_counts() noexcept
    {
        dropped_ = 0;
        dropped_late_max_ns_ = 0;
        clock_steps_ = 0;
    }

  private:
    constexpr void restart_after_step(int64_t const now_ns) noexcept
    {
        ++clock_steps_;
        start(now_ns);
    }

    /// Pass over every launch time that is the late limit or more before
    /// now, @p late_ns after the next one. Returns how late the first launch
    /// time left is: negative when it has not come yet.
    [[nodiscard]] constexpr auto skip_missed(int64_t const late_ns) noexcept -> int64_t
    {
        int64_t const missed = (late_ns - late_limit_ns_) / interval_ns_ + 1;
        dropped_ += static_cast<uint32_t>(missed);
        dropped_late_max_ns_ = std::max(dropped_late_max_ns_, late_ns);
        next_ns_ += missed * interval_ns_;
        slot_ += static_cast<uint32_t>(missed);
        return late_ns - missed * interval_ns_;
    }

    [[nodiscard]] constexpr auto take(int64_t const late_ns) noexcept -> Launch
    {
        Launch const launch{.launch_ns = next_ns_, .slot = slot_, .late_ns = late_ns};
        next_ns_ += interval_ns_;
        ++slot_;
        return launch;
    }

    int64_t interval_ns_;
    int64_t late_limit_ns_;
    int64_t next_ns_{0};
    uint32_t slot_{0};
    uint32_t dropped_{0};
    int64_t dropped_late_max_ns_{0};
    uint32_t clock_steps_{0};
};

}  // namespace app
