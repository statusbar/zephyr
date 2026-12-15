// Copyright 2026 Jeff Koftinoff <jeff.koftinoff@statusbar.com>
// SPDX-License-Identifier: MIT

/// The bench's watchers (steps.hpp) in a build without the bench (APP_BENCH
/// OFF, CMakeLists.txt): each is told what it is told in a bench build and
/// keeps nothing, so their tables take no RAM and their work no time.

#include "steps.hpp"

namespace app {

void watch_stream_frame(std::span<uint8_t const> /*octets*/, int64_t /*stamp_ns*/)
{}

auto tx_tag_of(std::span<uint8_t const> /*octets*/) -> uint32_t
{
    return 0;
}

void timeline_anchor(int64_t /*uptime_ns*/)
{}

void timeline_packet(int64_t /*uptime_ns*/, int64_t /*late_ns*/, bool /*too_late*/)
{}

void timeline_drained(int64_t /*uptime_ns*/, uint32_t /*frames*/)
{}

void watch_rx_cut(std::span<uint8_t const> /*octets*/)
{}

void watch_tx_cut(std::span<uint8_t const> /*octets*/)
{}

void watch_tx_sent(uint32_t /*tag*/)
{}

}  // namespace app
