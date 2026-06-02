# Copyright 2026 Jeff Koftinoff <jeff.koftinoff@statusbar.com>
# SPDX-License-Identifier: MIT
#
# Same ieee frame parsing as ieee_demo, but MACs are formatted by hand instead
# of via ieee::to_string() (which uses std::format). With --gc-sections the
# whole std::format / Ryu / locale apparatus is then dropped from the image.

cmake_minimum_required(VERSION 3.20.0)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(ieee_slim LANGUAGES CXX)

get_filename_component(STATUSBAR_CORE
                       "${CMAKE_CURRENT_SOURCE_DIR}/../../../../core" ABSOLUTE)

target_include_directories(app PRIVATE ${STATUSBAR_CORE})

target_sources(
  app PRIVATE src/main.cpp ${STATUSBAR_CORE}/statusbar/buffer/buffer_error.cpp
              ${STATUSBAR_CORE}/statusbar/ieee/ieee_ethernet.cpp)
