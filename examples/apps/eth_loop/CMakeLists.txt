# Copyright 2026 Jeff Koftinoff <jeff.koftinoff@statusbar.com>
# SPDX-License-Identifier: MIT
#
# The own Ethernet loop: Zephyr with no networking brings the board up, the MAC
# is driven by our driver (../../lib/h7_mac) from one loop, and gPTP is avb's
# GptpSlavePort on the MAC's stamps. See README.md.
#
# STATUSBAR_CORE and STATUSBAR_AVB default to this repository's place in the
# statusbar tree; name other checkouts with west build ... --
# -DSTATUSBAR_CORE=<core> -DSTATUSBAR_AVB=<avb>

cmake_minimum_required(VERSION 3.20.0)
include(${CMAKE_CURRENT_LIST_DIR}/../../lib/own_loop/nucleo_hse.cmake)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(eth_loop LANGUAGES C CXX)

get_filename_component(default_core
                       "${CMAKE_CURRENT_SOURCE_DIR}/../../../../core" ABSOLUTE)
get_filename_component(default_avb
                       "${CMAKE_CURRENT_SOURCE_DIR}/../../../../avb" ABSOLUTE)
set(STATUSBAR_CORE
    "${default_core}"
    CACHE PATH "statusbar core checkout")
set(STATUSBAR_AVB
    "${default_avb}"
    CACHE PATH "statusbar avb checkout")

# The PHY's latency each way (docs/GPTP_PHY_LATENCY.md), and the PTP clock's
# nominal rate: 10 ns steps.
set(APP_PHY_LATENCY_NS
    392
    CACHE STRING "PHY latency each way, ns")
set(APP_PTP_HZ
    100000000
    CACHE STRING "PTP clock rate, Hz")
# 0 leaves the clock free-running after the rate is measured: the bench's way to
# see the board's oscillator by itself.
set(APP_GPTP_STEER
    1
    CACHE STRING "1 steers the PTP clock, 0 leaves it free")
# The servo's frequency limit about the measured rate, in ppm: GptpConfig's 250
# by default.
set(APP_SERVO_PPM_LIMIT
    250
    CACHE STRING "the gPTP servo's limit, ppm")
target_compile_definitions(
  app
  PRIVATE APP_PHY_LATENCY_NS=${APP_PHY_LATENCY_NS} APP_PTP_HZ=${APP_PTP_HZ}U
          APP_GPTP_STEER=${APP_GPTP_STEER}
          APP_SERVO_PPM_LIMIT=${APP_SERVO_PPM_LIMIT})

target_include_directories(app PRIVATE ${STATUSBAR_CORE} ${STATUSBAR_AVB})
# This app is the driver's bench: the loop's bench instruments are on.
option(OWN_LOOP_BENCH "the bench's PC sampler and full histograms" ON)
include(${CMAKE_CURRENT_SOURCE_DIR}/../../lib/own_loop/own_loop.cmake)

# Core's platform choices for Zephyr, less the networking ones: this app has no
# Zephyr networking.
include(${CMAKE_CURRENT_SOURCE_DIR}/../../statusbar-zephyr-platform.cmake)
include(${STATUSBAR_CORE}/cmake/platform_choices.cmake)
statusbar_platform_sources(${STATUSBAR_CORE} platform_sources)
list(FILTER platform_sources EXCLUDE REGEX "/net/")
include(${STATUSBAR_CORE}/cmake/logging.cmake)
set(generated ${CMAKE_CURRENT_BINARY_DIR}/statusbar-generated)
statusbar_logging_config_header(${generated})
statusbar_platform_headers(${generated})
target_include_directories(app PRIVATE ${generated})

set(core ${STATUSBAR_CORE}/statusbar)
file(GLOB gptp_sources ${STATUSBAR_AVB}/statusbar/gptp/*.cpp)
list(
  FILTER
  gptp_sources
  EXCLUDE
  REGEX
  "_(test|tool|functional_test|example|bench|fuzzer|linux|linux_socket|ntpshm)\\.cpp$"
)
target_sources(
  app
  PRIVATE src/main.cpp
          src/test_stream.cpp
          src/gptp_thread.cpp
          ${platform_sources}
          ${gptp_sources}
          ${core}/ieee/ieee_ethernet.cpp
          ${core}/tsn/tsn_clock_identity.cpp
          ${core}/tsn/tsn_error.cpp)
if(CONFIG_SHELL)
  target_sources(app PRIVATE src/eth_test_shell.c)
endif()
