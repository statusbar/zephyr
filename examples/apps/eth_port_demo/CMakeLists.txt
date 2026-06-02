# Copyright 2026 Jeff Koftinoff <jeff.koftinoff@statusbar.com>
# SPDX-License-Identifier: MIT
#
# ZephyrEthPort demo: drives the EthernetPort concept on the board via its
# generic helpers (send_frame / rx_guard). Compiles the Zephyr-only
# net_zephyr_eth.cpp plus the ieee + buffer sources it depends on.

cmake_minimum_required(VERSION 3.20.0)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(eth_port_demo LANGUAGES CXX)

get_filename_component(STATUSBAR_CORE
                       "${CMAKE_CURRENT_SOURCE_DIR}/../../../../core" ABSOLUTE)

target_include_directories(app PRIVATE ${STATUSBAR_CORE})

target_sources(
  app
  PRIVATE src/main.cpp ${STATUSBAR_CORE}/statusbar/net/net_zephyr_eth.cpp
          ${STATUSBAR_CORE}/statusbar/ieee/ieee_ethernet.cpp
          ${STATUSBAR_CORE}/statusbar/buffer/buffer_error.cpp)
