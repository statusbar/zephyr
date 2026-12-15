# Copyright 2026 Jeff Koftinoff <jeff.koftinoff@statusbar.com>
# SPDX-License-Identifier: MIT
#
# The driver (lib/h7_mac) and the loop on it (lib/own_loop), for an app that
# drives the NUCLEO-H753ZI's MAC itself: its sources, its headers, and the
# shell's commands when the app has a shell. Include after the app's target
# exists; STATUSBAR_AVB must name avb, for gPTP.

# OWN_LOOP_LSE_FEED_FORWARD: 1 divides the PTP clock's rate by the main
# clock's rate as the 32.768 kHz LSE crystal measures it (lse.hpp); 0 only
# measures it. OWN_LOOP_LOG_ENTRIES: the entries each bench log keeps (the
# LSE's, the gPTP anchors', the clock steps'), one each 125 ms; 5,120 is over
# ten minutes.
set(OWN_LOOP_LSE_FEED_FORWARD
    1
    CACHE STRING "1 corrects the PTP clock's rate by the LSE")
set(OWN_LOOP_LOG_ENTRIES
    64
    CACHE STRING "entries each bench log keeps")
# OWN_LOOP_ALLOC_GUARD: what an allocation after init does (alloc_guard.hpp):
# panic (the default, for the bench) or count (a build that stays up and
# reports it).
set(OWN_LOOP_ALLOC_GUARD
    panic
    CACHE STRING "an allocation after init: panic or count")
set_property(CACHE OWN_LOOP_ALLOC_GUARD PROPERTY STRINGS panic count)
if(OWN_LOOP_ALLOC_GUARD STREQUAL "count")
  set(own_loop_alloc_count 1)
else()
  set(own_loop_alloc_count 0)
endif()

# OWN_LOOP_BENCH: the bench's instruments. ON compiles the PC sampler
# (pc_sampler.cpp, 112 KB of DTCM, and `eth pcs`) and keeps 1,024 bins in each
# histogram, for a median; OFF, the default, leaves the sampler out and keeps
# one bin, so a histogram is its count, least, most and mean, about 4 KB less
# each. An app that has its own bench option sets this from it.
option(OWN_LOOP_BENCH "the bench's PC sampler and full histograms" OFF)
if(OWN_LOOP_BENCH)
  set(own_loop_hist_bins 1024)
else()
  set(own_loop_hist_bins 1)
endif()

# OWN_LOOP_RX_STAMPS: which received frames the MAC stamps. ptp, the default
# outside the bench, stamps gPTP's event messages only, the stamps gPTP uses,
# so any other frame takes one receive descriptor instead of two and the ring
# holds twice as many; all stamps every frame, for a bench that times streams.
if(OWN_LOOP_BENCH)
  set(own_loop_rx_stamps_default all)
else()
  set(own_loop_rx_stamps_default ptp)
endif()
set(OWN_LOOP_RX_STAMPS
    ${own_loop_rx_stamps_default}
    CACHE STRING "the received frames the MAC stamps: ptp or all")
set_property(CACHE OWN_LOOP_RX_STAMPS PROPERTY STRINGS ptp all)
if(OWN_LOOP_RX_STAMPS STREQUAL "all")
  set(own_loop_rx_stamps_all 1)
else()
  set(own_loop_rx_stamps_all 0)
endif()

target_compile_definitions(
  app PRIVATE APP_HIST_BINS=${own_loop_hist_bins}
              OWN_LOOP_RX_STAMPS_ALL=${own_loop_rx_stamps_all}
              OWN_LOOP_ALLOC_GUARD_COUNT=${own_loop_alloc_count}
              OWN_LOOP_LSE_FEED_FORWARD=${OWN_LOOP_LSE_FEED_FORWARD}
              OWN_LOOP_LOG_ENTRIES=${OWN_LOOP_LOG_ENTRIES})

set(own_loop_dir ${CMAKE_CURRENT_LIST_DIR})
set(h7_mac_dir ${CMAKE_CURRENT_LIST_DIR}/../h7_mac)
set(lse_capture_dir ${CMAKE_CURRENT_LIST_DIR}/../lse_capture)
target_include_directories(app PRIVATE ${own_loop_dir} ${h7_mac_dir} ${lse_capture_dir})
target_sources(
  app
  PRIVATE ${h7_mac_dir}/h7_mac.cpp ${h7_mac_dir}/h7_mac_board.c
          ${own_loop_dir}/loop.cpp ${own_loop_dir}/gptp_control.cpp
          ${own_loop_dir}/board.cpp
          ${own_loop_dir}/lse.cpp
          ${own_loop_dir}/pdelay_answer.cpp
          ${own_loop_dir}/probe.cpp
          ${own_loop_dir}/alloc_guard.cpp
          ${lse_capture_dir}/lse_capture.cpp
          ${STATUSBAR_CORE}/statusbar/realtime/realtime_rate_reference.cpp
          ${STATUSBAR_CORE}/statusbar/mem/mem_pools.cpp)
if(CONFIG_SHELL)
  target_sources(app PRIVATE ${own_loop_dir}/own_loop_shell.c)
endif()
if(OWN_LOOP_BENCH)
  target_sources(app PRIVATE ${own_loop_dir}/pc_sampler.cpp)
  if(CONFIG_SHELL)
    target_sources(app PRIVATE ${own_loop_dir}/own_loop_pcs_shell.c)
  endif()
endif()

# The allocation guard (alloc_guard.hpp) stands in for the C library's
# allocators: every reference to them, the C++ library's included, goes to
# its wrappers.
zephyr_link_libraries(
  -Wl,--wrap=malloc -Wl,--wrap=calloc -Wl,--wrap=realloc
  -Wl,--wrap=reallocarray -Wl,--wrap=aligned_alloc -Wl,--wrap=free)
