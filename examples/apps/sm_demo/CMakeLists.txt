# Copyright 2026 Jeff Koftinoff <jeff.koftinoff@statusbar.com>
# SPDX-License-Identifier: MIT
#
# statusbar `sm` (compile-time state machine) on the board. The runtime engine
# (sm_core.hpp / sm_base.hpp) is header-only — no .cpp and no args/config deps
# (those belong to the DOT/Markdown tooling we don't pull in here).

cmake_minimum_required(VERSION 3.20.0)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(sm_demo LANGUAGES CXX)

get_filename_component(STATUSBAR_CORE
                       "${CMAKE_CURRENT_SOURCE_DIR}/../../../../core" ABSOLUTE)

target_include_directories(app PRIVATE ${STATUSBAR_CORE})
target_sources(app PRIVATE src/main.cpp)
