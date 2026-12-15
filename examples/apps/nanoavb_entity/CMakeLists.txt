# Copyright 2026 Jeff Koftinoff <jeff.koftinoff@statusbar.com>
# SPDX-License-Identifier: MIT
#
# A minimal AVB entity on Zephyr: the nanoavb components, gPTP and the
# MessageReactor from statusbar core and avb. gPTP is the statusbar slave port
# on a packet socket (src/gptp_own.cpp) unless the configuration turns on
# Zephyr's own stack (CONFIG_NET_GPTP, as gptp-zephyr.conf does): then
# src/gptp_zephyr.cpp reads that stack's state for the entity. Where core's way
# of doing something depends on the platform (the clock, StopToken's waker,
# RawnetContext, the critical section and the 64-bit atomics a Cortex-M3/M4/M7
# does not have), statusbar-zephyr-platform.cmake picks the Zephyr choice and
# core's statusbar_platform_sources() names the files those choices compile. The
# preset also compiles logging out (STATUSBAR_LOGGING=OFF), and core's
# statusbar_logging_config_header() writes the header that carries it.
#
# STATUSBAR_CORE and STATUSBAR_AVB default to this repository's place in the
# statusbar tree; name other checkouts with west build ... --
# -DSTATUSBAR_CORE=<core> -DSTATUSBAR_AVB=<avb>

cmake_minimum_required(VERSION 3.20.0)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(nanoavb_entity LANGUAGES CXX)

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

target_include_directories(app PRIVATE ${STATUSBAR_CORE} ${STATUSBAR_AVB})

include(${CMAKE_CURRENT_SOURCE_DIR}/../../statusbar-zephyr-platform.cmake)
include(${STATUSBAR_CORE}/cmake/platform_choices.cmake)
statusbar_platform_sources(${STATUSBAR_CORE} platform_sources)
include(${STATUSBAR_CORE}/cmake/logging.cmake)
statusbar_logging_config_header(${CMAKE_CURRENT_BINARY_DIR}/statusbar-generated)
# The headers core's platform choices pick, from a core that has them.
if(COMMAND statusbar_platform_headers)
  statusbar_platform_headers(${CMAKE_CURRENT_BINARY_DIR}/statusbar-generated)
endif()
target_include_directories(
  app PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/statusbar-generated)

# The entity's gPTP and its talker: each is one of two source files, chosen by
# the configuration and not by a conditional inside either. The talker sends on
# gPTP time from the MAC's PTP clock, which only Zephyr's stack keeps.
if(CONFIG_NET_GPTP)
  # Zephyr's gPTP data sets are in a header of its own subsystem, written for C:
  # one C file reads them. Zephyr's net shell includes them the same way.
  target_sources(app PRIVATE src/gptp_zephyr.cpp src/gptp_zephyr_state.c
                             src/talker_zephyr.cpp)
  target_include_directories(app PRIVATE ${ZEPHYR_BASE}/subsys/net/l2)
  if(CONFIG_SHELL)
    target_sources(app PRIVATE src/talker_shell.c)
  endif()
else()
  target_sources(app PRIVATE src/gptp_own.cpp src/talker_none.cpp)
endif()

set(core ${STATUSBAR_CORE}/statusbar)
target_sources(
  app
  PRIVATE src/main.cpp
          ${platform_sources}
          ${core}/buffer/buffer_error.cpp
          ${core}/ieee/ieee_ethernet.cpp
          ${core}/itc/itc_atomic_triple_buffer_base.cpp
          ${core}/net/net_error.cpp
          ${core}/net/net_message_reactor.cpp
          ${core}/tsn/tsn_clock_identity.cpp
          ${core}/tsn/tsn_error.cpp
          ${core}/tsn/tsn_stream_id.cpp
          ${STATUSBAR_AVB}/statusbar/avtp/avtp_maap.cpp
          ${STATUSBAR_AVB}/statusbar/avtp/avtp_maap_handler.cpp
          ${STATUSBAR_AVB}/statusbar/avtp/avtp_maap_sm.cpp)

# The avb modules the entity is made of, whole: the linker keeps only what the
# entity reaches. Tools, tests and examples are left out, and so are the few
# files that are Linux-only by nature (listed below with why).
set(avb_excluded # SHA-256 from the statusbar crypto repository, for a model's
                 # fingerprint
    nanoavb_aem_fingerprint.cpp)
foreach(module atdecc gptp nanoavb srp)
  file(GLOB module_sources ${STATUSBAR_AVB}/statusbar/${module}/*.cpp)
  list(FILTER module_sources EXCLUDE REGEX
       "_(test|tool|functional_test|example|bench|fuzzer)\\.cpp$")
  foreach(excluded ${avb_excluded})
    list(FILTER module_sources EXCLUDE REGEX "/${excluded}$")
  endforeach()
  target_sources(app PRIVATE ${module_sources})
endforeach()
