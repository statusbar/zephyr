// Copyright 2026 Jeff Koftinoff <jeff.koftinoff@statusbar.com>
// SPDX-License-Identifier: MIT
#pragma once

/// The main clock's rate by the 32.768 kHz LSE crystal, on the loop: TIM16
/// captures the LSE (lib/lse_capture), core's realtime::RateReference turns
/// the captures into a rate, and with feed-forward on the PTP clock's rate
/// is divided by it, so the RC oscillator's wander is taken out locally and
/// gPTP's servo trims only the crystal's own offset. Everything here runs on
/// the loop, except the shell's reads, which are of atomics and of rings the
/// loop writes once per entry.

#include <cstdint>

namespace own {

/// TIM16 started on the LSE, its counter clock from @p hclk_hz; false when
/// the LSE is not running.
[[nodiscard]] auto lse_start(uint32_t hclk_hz) -> bool;

/// Each wake: the capture read and counted, and the windows kept.
void lse_wake(int64_t now_ns);

/// The rate to give the MAC for gPTP's @p commanded rate: divided by the
/// main clock's rate by the LSE when feed-forward is on.
[[nodiscard]] auto lse_rate_for(double commanded) -> double;

/// A newer rate by the LSE than the last lse_rate_for() used, with
/// feed-forward on; or feed-forward turned on or off since the last call.
[[nodiscard]] auto lse_rate_changed() -> bool;

/// The counter ticks and LSE cycles counted since start, into @p ticks
/// and @p cycles (0 with no LSE).
void lse_totals(uint64_t& ticks, uint64_t& cycles);

/// The loop stepped the PTP clock by @p delta_ns at @p now_ns.
void lse_note_step(int64_t now_ns, int64_t delta_ns);

}  // namespace own
