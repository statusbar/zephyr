# Copyright 2026 Jeff Koftinoff <jeff.koftinoff@statusbar.com>
# SPDX-License-Identifier: MIT
#
# The statusbar platform choices for a Zephyr build, and its logging. Core's
# cmake/platform_choices.cmake and cmake/logging.cmake declare and explain each
# one; include this file first, then those. Each is a cache default, so a build
# can still override one on the command line (-DSTATUSBAR_ATOMIC64=native for a
# 64-bit core, say).

# The kernel's cycle counter or uptime, and k_sleep().
set(STATUSBAR_REALTIME_CLOCK
    zephyr
    CACHE STRING "")

# A kernel event: Zephyr's standard library has no threads.
set(STATUSBAR_STOP_TOKEN
    zephyr
    CACHE STRING "")

# A cooked packet socket per context.
set(STATUSBAR_RAWNET
    zephyr
    CACHE STRING "")

# A kernel spinlock, which an interrupt handler may take too.
set(STATUSBAR_CRITICAL_SECTION
    zephyr
    CACHE STRING "")

# ARMv7-M (Cortex-M3, M4, M7) has no 64-bit atomics.
set(STATUSBAR_ATOMIC64
    lock
    CACHE STRING "")

# Logging compiled out: its calls compile away and no formatting code links,
# which is most of a small entity's flash.
set(STATUSBAR_LOGGING
    OFF
    CACHE BOOL "")
