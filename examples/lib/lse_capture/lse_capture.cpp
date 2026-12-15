// Copyright 2026 Jeff Koftinoff <jeff.koftinoff@statusbar.com>
// SPDX-License-Identifier: MIT

/// The LSE captured by TIM16: see lse_capture.hpp. Register bits are from
/// RM0433 Rev 9, chapters 8 (RCC) and 41 (TIM15/16/17).

#include "lse_capture.hpp"

#include <soc.h>

#include <algorithm>

namespace h7 {

namespace {

/// TIM16_TISEL TI1SEL: 0010 selects LSE (41.6.18).
constexpr uint32_t TI1SEL_LSE = 2;

/// Channel 1 an input on TI1 with prescaler @p psc and no filter, rising
/// edges, enabled; the counter reloaded and the flags cleared.
void configure_channel(uint32_t const psc)
{
    TIM16->CCMR1 = TIM_CCMR1_CC1S_0 | (psc << TIM_CCMR1_IC1PSC_Pos);
    TIM16->CCER = TIM_CCER_CC1E;
    TIM16->EGR = TIM_EGR_UG;
    TIM16->SR = 0;
}

[[nodiscard]] auto ic1psc_of(uint32_t const prescale) -> std::optional<uint32_t>
{
    switch (prescale) {
        case 1:
            return 0U;
        case 2:
            return 1U;
        case 4:
            return 2U;
        case 8:
            return 3U;
        default:
            return std::nullopt;
    }
}

/// TIM16 free-running at the timer clock, channel 1 capturing TI1 (the
/// LSE) at every edge the prescaler @p psc passes.
void configure_timer(uint32_t const psc)
{
    TIM16->CR1 = 0;
    TIM16->PSC = 0;
    TIM16->ARR = 0xFFFFU;
    TIM16->TISEL = TI1SEL_LSE << TIM_TISEL_TI1SEL_Pos;
    configure_channel(psc);
    TIM16->CR1 = TIM_CR1_CEN;
}

}  // namespace

auto LseCapture::lse_ready() noexcept -> bool
{
    return (RCC->BDCR & RCC_BDCR_LSERDY) != 0;
}

auto LseCapture::lse_drive() noexcept -> uint32_t
{
    return (RCC->BDCR & RCC_BDCR_LSEDRV_Msk) >> RCC_BDCR_LSEDRV_Pos;
}

auto LseCapture::timer_hz(uint32_t const hclk_hz) noexcept -> uint32_t
{
    // D2PPRE2: 0xx divides by 1, 100 by 2, 101 by 4, 110 by 8, 111 by 16.
    uint32_t const ppre = (RCC->D2CFGR & RCC_D2CFGR_D2PPRE2_Msk) >> RCC_D2CFGR_D2PPRE2_Pos;
    uint32_t const divider = (ppre & 0x4U) == 0 ? 1U : (2U << (ppre & 0x3U));
    bool const timpre = (RCC->CFGR & RCC_CFGR_TIMPRE) != 0;
    // The timers run at twice the bus clock when it is divided (TIMPRE 0:
    // by 2 or more; TIMPRE 1: by 4 or more), and at most at HCLK.
    uint32_t const times = divider >= (timpre ? 4U : 2U) ? (timpre ? 4U : 2U) : 1U;
    return std::min(hclk_hz, hclk_hz / divider * times);
}

auto LseCapture::start(uint32_t const prescale) noexcept -> bool
{
    auto const psc = ic1psc_of(prescale);
    if (!lse_ready() || !psc) {
        return false;
    }
    RCC->APB2ENR |= RCC_APB2ENR_TIM16EN;
    (void)RCC->APB2ENR;  // the read lets the enable settle before the timer is written
    configure_timer(*psc);
    return true;
}

auto LseCapture::poll() noexcept -> std::optional<LseCaptureValue>
{
    uint32_t const sr = TIM16->SR;
    if ((sr & TIM_SR_CC1IF) == 0) {
        return std::nullopt;
    }
    // Reading CCR1 clears CC1IF; CC1OF is cleared by writing it 0.
    auto const counter = static_cast<uint16_t>(TIM16->CCR1);
    bool const lost = (sr & TIM_SR_CC1OF) != 0;
    if (lost) {
        TIM16->SR = ~TIM_SR_CC1OF;
    }
    return LseCaptureValue{.counter = counter, .lost_before = lost};
}

}  // namespace h7
