# Copyright 2026 Jeff Koftinoff <jeff.koftinoff@statusbar.com>
# SPDX-License-Identifier: MIT
#
# First port of statusbar C++23 code onto the board under Zephyr: the
# header-only `status` module + the `buffer` module (one .cpp).

cmake_minimum_required(VERSION 3.20.0)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(status_buffer LANGUAGES CXX)

# statusbar `core` source root (umbrella/core). Module headers are included as
# "statusbar/<module>/...", so the include root is the package's top directory.
get_filename_component(STATUSBAR_CORE
                       "${CMAKE_CURRENT_SOURCE_DIR}/../../../../core" ABSOLUTE)

target_include_directories(app PRIVATE ${STATUSBAR_CORE})

target_sources(
  app PRIVATE src/main.cpp ${STATUSBAR_CORE}/statusbar/buffer/buffer_error.cpp
)# buffer's only .cpp
