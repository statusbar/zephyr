# Copyright 2026 Jeff Koftinoff <jeff.koftinoff@statusbar.com>
# SPDX-License-Identifier: MIT
#
# The statusbar platform choices for a Zephyr build, and its logging. Core's
# cmake/platform_choices.cmake and cmake/logging.cmake, and avb's
# cmake/avb_platform_choices.cmake, declare and explain each one; include this
# file first, then those. Each is a cache default, so a build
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

# A stream port's frames go straight to the Ethernet driver; no packet socket
# back end of Linux or Darwin is compiled.
set(STATUSBAR_ETHERNET_PORTS
    driver
    CACHE STRING "")

# An interface's hardware address from the stack's interface.
set(STATUSBAR_INTERFACE_ADDRESS
    zephyr
    CACHE STRING "")

# The entity is told its gPTP facts by Zephyr's gPTP stack (avb's
# cmake/avb_platform_choices.cmake): no ptp4l to ask.
set(STATUSBAR_GPTP_SOURCE
    told
    CACHE STRING "")

# No state is kept across a restart yet: the board has no file system, and none
# links no file system code for the entity's state.
set(STATUSBAR_STATE_STORE
    none
    CACHE STRING "")

# No host sensors: there are no kernel hardware monitors and no /proc/stat here.
# The model's temperature and CPU usage CONTROLs are marked unknown, and none
# links no file reading for them.
set(STATUSBAR_HOST_SENSORS
    none
    CACHE STRING "")

# No LED shows the IDENTIFY control yet, and the kernel's LED files the default
# writes do not exist here: none links no file streams for it.
set(STATUSBAR_IDENTIFY_LED
    none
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

# A listener keeps the LATE_TIMESTAMP and EARLY_TIMESTAMP counters, and none of
# the margin's statistics, whose 64-bit atomics take a lock each here and which
# nothing on a board prints (avb's cmake/avb_platform_choices.cmake).
set(STATUSBAR_STREAM_MARGIN
    counts
    CACHE STRING "")

# Event counters are 32-bit (core's cmake/platform_choices.cmake): a 64-bit
# atomic takes a lock on every call here. At 8000 packets a second a 32-bit
# count wraps in 6.2 days; a controller reads it as a difference.
set(STATUSBAR_COUNTER_BITS
    32
    CACHE STRING "")
