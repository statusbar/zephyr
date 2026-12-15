// Copyright 2026 Jeff Koftinoff <jeff.koftinoff@statusbar.com>
// SPDX-License-Identifier: MIT
#pragma once

/// The STM32H7's 32.768 kHz LSE crystal, captured by TIM16 with no wiring
/// and no interrupt: TIM16's TI1 takes lse_ck internally (TIM16_TISEL
/// TI1SEL = 0010, RM0433 41.6.18), and its channel 1 captures the free-running
/// counter, which runs on the timer clock, at every Nth rising edge.
///
/// The owner reads the capture from its loop (poll()), at least once every N
/// LSE cycles; a capture the hardware overwrote before it was read is
/// reported as lost (the overcapture flag, CC1OF). The capture values go to
/// core's realtime::RateReference, which turns them into the main clock's
/// rate as the crystal sees it.
///
/// The LSE itself is started by Zephyr's clock control, from the app's
/// devicetree (clk_lse enabled, with its drive level).

#include <cstdint>
#include <optional>

namespace h7 {

struct LseCaptureValue
{
    uint16_t counter{0};
    /// A capture or more before this one was lost.
    bool lost_before{false};
};

class LseCapture
{
  public:
    /// TIM16 capturing every @p prescale-th LSE edge (1, 2, 4 or 8). False
    /// when the LSE is not running or the prescale is not one of those.
    /// Boot time only.
    [[nodiscard]] auto start(uint32_t prescale) noexcept -> bool;

    /// The capture made since the last call, if one was.
    [[nodiscard]] auto poll() noexcept -> std::optional<LseCaptureValue>;

    /// The LSE is running (LSERDY), and its drive level (LSEDRV, 0 to 3).
    [[nodiscard]] static auto lse_ready() noexcept -> bool;
    [[nodiscard]] static auto lse_drive() noexcept -> uint32_t;

    /// TIM16's counter clock: the APB2 timer clock, from @p hclk_hz and
    /// the APB2 prescaler and TIMPRE as the RCC has them.
    [[nodiscard]] static auto timer_hz(uint32_t hclk_hz) noexcept -> uint32_t;
};

}  // namespace h7
