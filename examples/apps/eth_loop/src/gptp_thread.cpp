// Copyright 2026 Jeff Koftinoff <jeff.koftinoff@statusbar.com>
// SPDX-License-Identifier: MIT

/// The bench app's control thread: see gptp_thread.hpp.

#include "gptp_thread.hpp"

#include "gptp_control.hpp"

#include <algorithm>
#include <chrono>
#include <optional>

#include <zephyr/kernel.h>

namespace app {

namespace {

using namespace statusbar;

/// The thread looks at its timers at least this often.
constexpr int64_t TICK_MAX_US = 50'000;

K_THREAD_STACK_DEFINE(gptp_stack, 6144);
k_thread gptp_thread;
K_SEM_DEFINE(control_wake, 0, 1);

std::optional<own::GptpControl> control;

[[nodiscard]] auto monotonic_now() -> sm::TimePoint
{
    return sm::TimePoint{std::chrono::nanoseconds{k_ticks_to_ns_floor64(k_uptime_ticks())}};
}

[[nodiscard]] auto wait_us() -> int64_t
{
    auto const until = std::chrono::duration_cast<std::chrono::microseconds>(control->next_deadline() - monotonic_now()).count();
    return std::clamp<int64_t>(until, 100, TICK_MAX_US);
}

void cycle()
{
    (void)k_sem_take(&control_wake, K_USEC(wait_us()));  // a time-out only means a timer may be due
    while (auto const frame = own::loop_queues().gptp_in.try_consume()) {
        control->take(*frame, monotonic_now());
    }
    control->tick(monotonic_now());
}

void run(void* /*p1*/, void* /*p2*/, void* /*p3*/)
{
    control->start(monotonic_now());
    while (true) {
        cycle();
    }
}

}  // namespace

void gptp_wake()
{
    k_sem_give(&control_wake);
}

void gptp_start(ieee::Eui48 const& address)
{
    control.emplace(own::GptpSettings{.address = address, .servo_ppm_limit = APP_SERVO_PPM_LIMIT, .steer = APP_GPTP_STEER != 0});
    k_tid_t const thread = k_thread_create(
        &gptp_thread,
        gptp_stack,
        K_THREAD_STACK_SIZEOF(gptp_stack),
        run,
        nullptr,
        nullptr,
        nullptr,
        K_PRIO_PREEMPT(2),
        K_FP_REGS,
        K_NO_WAIT);
    (void)k_thread_name_set(thread, "gptp");  // a name for the shell's thread list only
}

}  // namespace app
