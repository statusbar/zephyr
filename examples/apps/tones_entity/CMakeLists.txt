# Copyright 2026 Jeff Koftinoff <jeff.koftinoff@statusbar.com>
# SPDX-License-Identifier: MIT
#
# The tones entity on Zephyr: the statusbar kit's AvbEntityTones, made from the
# audio-tones-aaf-48k-mac model, which is linked into flash and read in place.
# Zephyr has no networking here: the MAC is driven by the loop of lib/own_loop,
# and the entity's frames come and go through it (core's STATUSBAR_RAWNET=owner
# and STATUSBAR_ETHERNET_PORTS=driver).
#
# STATUSBAR_CORE, STATUSBAR_AVB and STATUSBAR_AUDIO default to this repository's
# place in the statusbar tree; name other checkouts with west build ... --
# -DSTATUSBAR_CORE=<core> -DSTATUSBAR_AVB=<avb> -DSTATUSBAR_AUDIO=<audio>

cmake_minimum_required(VERSION 3.20.0)
include(${CMAKE_CURRENT_LIST_DIR}/../../lib/own_loop/nucleo_hse.cmake)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(tones_entity LANGUAGES CXX)

get_filename_component(default_core
                       "${CMAKE_CURRENT_SOURCE_DIR}/../../../../core" ABSOLUTE)
get_filename_component(default_avb
                       "${CMAKE_CURRENT_SOURCE_DIR}/../../../../avb" ABSOLUTE)
get_filename_component(default_audio
                       "${CMAKE_CURRENT_SOURCE_DIR}/../../../../audio" ABSOLUTE)
set(STATUSBAR_CORE
    "${default_core}"
    CACHE PATH "statusbar core checkout")
set(STATUSBAR_AVB
    "${default_avb}"
    CACHE PATH "statusbar avb checkout")
set(STATUSBAR_AUDIO
    "${default_audio}"
    CACHE PATH "statusbar audio checkout")

# The board's sizes: one AVB interface, and the streams of a model: the default
# one has four, avb's audio-tones-aaf-48k (APP_MODEL_BIN) five.
set(STATUSBAR_MAX_AVB_INTERFACES
    1
    CACHE STRING "AVB interfaces")
set(STATUSBAR_MAX_ENTITY_STREAMS
    5
    CACHE STRING "entity streams")

target_include_directories(app PRIVATE ${STATUSBAR_CORE} ${STATUSBAR_AVB}
                                       ${STATUSBAR_AUDIO})

# `entity memory` prints the entity's whole memory map, part by part, when ON.
# The map is built of strings and vectors and formatted with std::format, which
# allocate after init (the allocation guard stops them) and link the C++
# library's locale and floating point formatting: OFF, the default, prints the
# room and the heap alone.
option(APP_MEMORY_REPORT "entity memory prints the whole memory map" OFF)
if(APP_MEMORY_REPORT)
  target_compile_definitions(app PRIVATE APP_MEMORY_REPORT=1)
else()
  target_compile_definitions(app PRIVATE APP_MEMORY_REPORT=0)
endif()

# Nothing here reads errno after a math function, so the compiler may use the
# FPU's own instructions for them: std::lround becomes one VCVTA, std::sqrt one
# VSQRT, with no library call (avtp's float_to_aaf_int32_rounded()).
target_compile_options(app PRIVATE -fno-math-errno)

# The PHY's latency each way (docs/GPTP_PHY_LATENCY.md), the PTP clock's nominal
# rate (10 ns steps), and the gPTP servo's limit about the measured rate:
# GptpConfig's 250 ppm, since the loop corrects the RC reference clock by the
# 32.768 kHz watch crystal (docs/LSE_RATE_REFERENCE.md). Without the crystal's
# correction (OWN_LOOP_LSE_FEED_FORWARD=0) this board needs 2,000.
set(APP_PHY_LATENCY_NS
    392
    CACHE STRING "PHY latency each way, ns")
set(APP_PTP_HZ
    100000000
    CACHE STRING "PTP clock rate, Hz")
set(APP_SERVO_PPM_LIMIT
    250
    CACHE STRING "the gPTP servo's limit, ppm")
target_compile_definitions(
  app
  PRIVATE APP_PHY_LATENCY_NS=${APP_PHY_LATENCY_NS} APP_PTP_HZ=${APP_PTP_HZ}U
          APP_SERVO_PPM_LIMIT=${APP_SERVO_PPM_LIMIT})
# APP_BENCH: the bench's instruments. ON adds the loop's (OWN_LOOP_BENCH: the PC
# sampler and full histograms) and the entity's: the received and sent streams'
# watchers, the timeline and the cut (src/steps.cpp), the tones timed alone
# (src/tone_bench.cpp), and their commands (src/entity_bench_shell.c). OFF, the
# default, keeps none of them (src/steps_none.cpp stands in for the watchers)
# and nothing the entity needs to run.
option(APP_BENCH "the bench's instruments" OFF)
set(OWN_LOOP_BENCH ${APP_BENCH})
include(${CMAKE_CURRENT_SOURCE_DIR}/../../lib/own_loop/own_loop.cmake)

# Frames from the loop: set before the preset, whose Zephyr choices are for an
# app on Zephyr's network stack.
set(STATUSBAR_RAWNET
    owner
    CACHE STRING "")
set(STATUSBAR_INTERFACE_ADDRESS
    owner
    CACHE STRING "")
include(${CMAKE_CURRENT_SOURCE_DIR}/../../statusbar-zephyr-platform.cmake)
include(${STATUSBAR_CORE}/cmake/platform_choices.cmake)
statusbar_platform_sources(${STATUSBAR_CORE} platform_sources)
include(${STATUSBAR_CORE}/cmake/logging.cmake)
set(generated ${CMAKE_CURRENT_BINARY_DIR}/statusbar-generated)
statusbar_logging_config_header(${generated})
statusbar_platform_headers(${generated})
include(${STATUSBAR_AVB}/cmake/avb_platform_choices.cmake)
statusbar_avb_platform_sources(${STATUSBAR_AVB} avb_platform_sources)
statusbar_avb_platform_headers(${generated})
target_include_directories(app PRIVATE ${generated})
target_compile_definitions(
  app PRIVATE STATUSBAR_MAX_ENTITY_STREAMS=${STATUSBAR_MAX_ENTITY_STREAMS}
              STATUSBAR_MAX_AVB_INTERFACES=${STATUSBAR_MAX_AVB_INTERFACES})

# The model, linked into flash: avb's 48 kHz tones model with one AAF input, as
# its tests hold it, or another compiled model named on the command line. With
# two AAF inputs (entity_audio_tones_aaf_48k.bin) the board has 4 % of its CPU
# left; at 96 kHz (entity_audio_tones_aaf.bin) each packet holds twice the
# samples.
set(APP_MODEL_BIN
    ${STATUSBAR_AVB}/statusbar/avb_entity/testdata/entity_audio_tones_aaf_48k_mac.bin
    CACHE FILEPATH "the compiled entity model the board serves")
set(model_bin ${APP_MODEL_BIN})

# The entity's room in RAM (src/room.hpp): what its memory map shows it holding
# on this board, and a margin. The default model takes 183,472 bytes; avb's
# audio-tones-aaf-48k, with two AAF inputs, takes 212,528 and needs 229376 here.
set(APP_ENTITY_ROOM_BYTES
    196608
    CACHE STRING "bytes of RAM the entity is made in")
target_compile_definitions(
  app PRIVATE APP_ENTITY_ROOM_BYTES=${APP_ENTITY_ROOM_BYTES})
set(model_cpp ${CMAKE_CURRENT_BINARY_DIR}/model_blob.cpp)
file(READ ${model_bin} model_hex HEX)
string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," model_bytes "${model_hex}")
file(
  WRITE ${model_cpp}
  "// Generated from ${model_bin}\n#include <cstdint>\n#include <span>\nnamespace app {\nextern std::uint8_t const model_blob_bytes[];\nextern std::size_t const model_blob_size;\nalignas(8) std::uint8_t const model_blob_bytes[] = {${model_bytes}};\nstd::size_t const model_blob_size = sizeof(model_blob_bytes);\n}\n"
)
set_property(
  DIRECTORY
  APPEND
  PROPERTY CMAKE_CONFIGURE_DEPENDS ${model_bin})

set(core ${STATUSBAR_CORE}/statusbar)
set(avb ${STATUSBAR_AVB}/statusbar)
set(audio ${STATUSBAR_AUDIO}/statusbar)
target_sources(
  app
  PRIVATE src/main.cpp
          src/control.cpp
          src/media.cpp
          src/room.cpp
          ${model_cpp}
          ${platform_sources}
          ${avb_platform_sources}
          ${avb}/avb_entity/avb_entity_tones.cpp
          ${avb}/avb_entity/avb_entity_tone_set.cpp
          ${avb}/avb_entity/avb_entity_input_mix.cpp
          ${audio}/audio/audio_presentation_queue.cpp
          ${avb}/avb_entity/avb_entity_audio_plan.cpp
          ${avb}/avb_entity/avb_entity_memory_map.cpp
          ${avb}/avb_entity/avb_entity_host.cpp
          ${avb}/avb_entity/avb_entity_gptp_facts.cpp
          ${avb}/avb_entity/avb_entity_avb_info_mirror.cpp
          ${avb}/avb_entity/avb_entity_talker_transit_times.cpp
          ${avb}/avb_entity/avb_entity_kit.cpp
          ${avb}/avb_entity/avb_entity_stream_counters.cpp
          ${avb}/avb_entity/avb_entity_stream_spec.cpp
          ${avb}/avb_entity/avb_entity_listener_streams.cpp
          ${avb}/avb_entity/avb_entity_talker_streams.cpp
          ${avb}/avb_entity/avb_entity_talker_gate.cpp)

# Whole modules: the linker keeps only what the entity reaches. Tools, tests and
# examples are left out, and so are the files listed with why.
set(excluded # SHA-256 from the statusbar crypto repository
    nanoavb_aem_fingerprint.cpp)
set(core_modules
    buffer
    ieee
    itc
    net
    realtime
    sm
    stats
    status
    tsn)
set(avb_modules atdecc avtp gptp nanoavb srp)
set(audio_modules dsp)
macro(add_modules root)
  foreach(module ${ARGN})
    file(GLOB module_sources ${root}/${module}/*.cpp)
    list(
      FILTER
      module_sources
      EXCLUDE
      REGEX
      "_(test|tool|functional_test|example|bench|fuzzer|main|linux|linux_socket|ntpshm)\\.cpp$"
    )
    foreach(x ${excluded})
      list(FILTER module_sources EXCLUDE REGEX "/${x}$")
    endforeach()
    target_sources(app PRIVATE ${module_sources})
  endforeach()
endmacro()
add_modules(${avb} ${avb_modules})
target_sources(
  app
  PRIVATE ${core}/buffer/buffer_error.cpp
          ${core}/ieee/ieee_ethernet.cpp
          ${core}/itc/itc_atomic_triple_buffer_base.cpp
          ${core}/net/net_any_ethernet_port.cpp
          ${core}/net/net_error.cpp
          ${core}/net/net_message_reactor.cpp
          ${core}/net/net_rawnet_port.cpp
          ${core}/net/net_test_port.cpp
          ${core}/stats/stats_atomic_histogram.cpp
          ${core}/stats/stats_atomic_time_stats.cpp
          ${core}/tsn/tsn_clock_identity.cpp
          ${core}/tsn/tsn_error.cpp
          ${core}/tsn/tsn_stream_id.cpp)
add_modules(${audio} ${audio_modules})

if(CONFIG_SHELL)
  target_sources(app PRIVATE src/entity_shell.c)
endif()
if(APP_BENCH)
  target_sources(app PRIVATE src/steps.cpp src/tone_bench.cpp)
  if(CONFIG_SHELL)
    target_sources(app PRIVATE src/entity_bench_shell.c)
  endif()
else()
  target_sources(app PRIVATE src/steps_none.cpp)
endif()
