# Copyright 2026 Jeff Koftinoff <jeff.koftinoff@statusbar.com>
# SPDX-License-Identifier: MIT
#
# Pure Layer-2 Ethernet sniffer: AF_PACKET/SOCK_RAW receive, frames parsed with
# the statusbar `ieee` module. No IP/UDP/TCP, no gPTP.

cmake_minimum_required(VERSION 3.20.0)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(l2_sniffer LANGUAGES CXX)

get_filename_component(STATUSBAR_CORE
                       "${CMAKE_CURRENT_SOURCE_DIR}/../../../../core" ABSOLUTE)

target_include_directories(app PRIVATE ${STATUSBAR_CORE})

target_sources(
  app PRIVATE src/main.cpp ${STATUSBAR_CORE}/statusbar/buffer/buffer_error.cpp
              ${STATUSBAR_CORE}/statusbar/ieee/ieee_ethernet.cpp)
