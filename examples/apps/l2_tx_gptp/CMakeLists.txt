# Copyright 2026 Jeff Koftinoff <jeff.koftinoff@statusbar.com>
# SPDX-License-Identifier: MIT
#
# Transmit 802.1AS gPTP Sync messages on raw L2 and print the MAC's hardware TX
# timestamp (reported asynchronously via a net_if timestamp callback).

cmake_minimum_required(VERSION 3.20.0)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(l2_tx_gptp LANGUAGES CXX)

target_sources(app PRIVATE src/main.cpp)
