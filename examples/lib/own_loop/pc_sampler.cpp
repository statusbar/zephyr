// Copyright 2026 Jeff Koftinoff <jeff.koftinoff@statusbar.com>
// SPDX-License-Identifier: MIT

/// A bench profiler: TIM5 interrupts about 9,973 times a second, a rate no
/// multiple of the loop's 20 kHz, and each interrupt counts the program
/// counter of the thread it interrupted, in 32-octet buckets of the program
/// text, and which thread that was. The counts live in DTCM, which nothing
/// else on this board uses, so they cost main RAM nothing. `eth pcs on`
/// clears and starts, `eth pcs off` stops, `eth pcs top <n>` prints the n
/// fullest buckets and the threads' shares; the map file names the
/// functions. A sample taken while another interrupt ran counts the last
/// thread's stacked PC: interrupts are short, so this is a small error.
/// Register names are from RM0433 Rev 9, chapter 39 (TIM2 to TIM5).

#include "own_loop.h"

#include <soc.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>

#include <zephyr/irq.h>
#include <zephyr/kernel.h>
#include <zephyr/linker/linker-defs.h>
#include <zephyr/linker/section_tags.h>

namespace {

constexpr uint32_t SAMPLE_HZ = 9'973;
constexpr uint32_t TIMER_HZ = 240'000'000;
constexpr uint32_t BUCKET_SHIFT = 5;
/// Room for 896 KB of program text in 32-octet buckets: 112 KB of DTCM.
constexpr size_t BUCKETS = 28'672;
constexpr size_t THREADS = 8;
constexpr unsigned IRQ_PRIORITY = 1;

__dtcm_noinit_section uint32_t buckets[BUCKETS];

struct Threads
{
    std::array<k_tid_t, THREADS> ids{};
    std::array<uint32_t, THREADS> samples{};
};

struct Sampler
{
    Threads threads{};
    /// When set, a sample whose PC is in [callers_from, callers_to) counts its stacked LR (the
    /// caller of a leaf function such as memcpy), and other samples count no bucket.
    bool callers{false};
    uint32_t callers_from{0};
    uint32_t callers_to{0};
    uint32_t outside{0};
    uint32_t total{0};
    bool running{false};
};
Sampler sampler;

void count_thread(k_tid_t const thread)
{
    auto& t = sampler.threads;
    for (size_t i = 0; i < THREADS; ++i) {
        if (t.ids[i] == thread || t.ids[i] == nullptr) {
            t.ids[i] = thread;
            ++t.samples[i];
            return;
        }
    }
}

void count_pc(uint32_t const pc)
{
    auto const start = reinterpret_cast<uintptr_t>(__text_region_start);
    size_t const bucket = (pc - start) >> BUCKET_SHIFT;
    if (pc < start || bucket >= BUCKETS) {
        ++sampler.outside;
        return;
    }
    ++buckets[bucket];
}

void on_sample(void const* /*unused*/)
{
    TIM5->SR = ~TIM_SR_UIF;
    auto const* const frame = reinterpret_cast<uint32_t const*>(__get_PSP());
    uint32_t const pc = frame[6];  // the stacked PC of the interrupted thread's exception frame
    if (!sampler.callers) {
        count_pc(pc);
    } else if (pc >= sampler.callers_from && pc < sampler.callers_to) {
        count_pc(frame[5] & ~1U);  // its stacked LR, the Thumb bit off
    }
    count_thread(k_current_get());
    ++sampler.total;
}

void start_timer()
{
    RCC->APB1LENR |= RCC_APB1LENR_TIM5EN;
    TIM5->PSC = 0;
    TIM5->ARR = TIMER_HZ / SAMPLE_HZ - 1;
    TIM5->DIER = TIM_DIER_UIE;
    TIM5->CR1 = TIM_CR1_CEN;
}

void clear()
{
    std::fill(std::begin(buckets), std::end(buckets), 0U);
    sampler = Sampler{};
}

}  // namespace

extern "C" void app_pcs_start()
{
    TIM5->CR1 = 0;
    clear();
    IRQ_CONNECT(TIM5_IRQn, IRQ_PRIORITY, on_sample, nullptr, 0);
    irq_enable(TIM5_IRQn);
    sampler.running = true;
    start_timer();
}

extern "C" void app_pcs_start_callers(uint32_t const from, uint32_t const to)
{
    app_pcs_start();
    TIM5->CR1 = 0;
    sampler.callers_from = from;
    sampler.callers_to = to;
    sampler.callers = true;
    start_timer();
}

extern "C" void app_pcs_stop()
{
    TIM5->CR1 = 0;
    sampler.running = false;
}

extern "C" void app_pcs_totals(uint32_t* const total, uint32_t* const outside)
{
    *total = sampler.total;
    *outside = sampler.outside;
}

extern "C" auto app_pcs_thread(uint32_t const index, uint32_t* const samples) -> char const*
{
    k_tid_t const id = index < THREADS ? sampler.threads.ids[index] : nullptr;
    *samples = id != nullptr ? sampler.threads.samples[index] : 0U;
    return id != nullptr ? k_thread_name_get(id) : nullptr;
}

/// The fullest bucket left, as its program address and its samples, and
/// then cleared, so the next call gives the next; false when none is left.
/// The sampler should be stopped first.
extern "C" auto app_pcs_take_top(uint32_t* const address, uint32_t* const samples) -> bool
{
    auto const* const top = std::max_element(std::begin(buckets), std::end(buckets));
    if (*top == 0) {
        return false;
    }
    *address = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(__text_region_start)) +
        (static_cast<uint32_t>(top - std::begin(buckets)) << BUCKET_SHIFT);
    *samples = *top;
    buckets[top - std::begin(buckets)] = 0;
    return true;
}
