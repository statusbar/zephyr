// Copyright 2026 Jeff Koftinoff <jeff.koftinoff@statusbar.com>
// SPDX-License-Identifier: MIT
#pragma once

/// The bench's test stream: a frame laid out as a tagged AAF stream frame
/// (VLAN 2, priority 3, 408 octets as the tones entity's output), carrying a
/// 32-bit count first in its payload so a loss past the 8-bit sequence
/// number is still seen. The Raspberry Pi 5's test program
/// (tools/eth_loop_pi_test.c) sends and checks the same layout.

#include "statusbar/ieee/ieee_base.hpp"
#include "statusbar/ieee/ieee_ethernet.hpp"
#include "statusbar/ieee/ieee_protocols.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <optional>
#include <span>

namespace app {

using statusbar::ieee::doublet_t;
using statusbar::ieee::Eui48;
using statusbar::ieee::octet_t;
using statusbar::ieee::octlet_t;
using statusbar::ieee::quadlet_t;

struct TestStreamHeader
{
    statusbar::ieee::EthernetFrame ethernet;
    octet_t subtype;
    /// sv (0x80) and tv (0x01).
    octet_t flags;
    octet_t sequence;
    octet_t tu;
    octlet_t stream_id;
    quadlet_t avtp_timestamp;
    quadlet_t format;
    doublet_t stream_data_length;
    doublet_t format_specific;
    quadlet_t count;
};
static_assert(sizeof(TestStreamHeader) == 46, "the wire layout: 18 + 24 + 4 octets");

constexpr std::size_t TEST_FRAME_OCTETS = 408;
constexpr uint8_t AAF_SUBTYPE = 0x02;
constexpr uint16_t TEST_VLAN = 2;
constexpr uint8_t TEST_PRIORITY = 3;

/// The groups: the Pi sends to the first, the board to the second (MAAP's
/// locally administered block, 91:E0:F0:00:FE:xx).
inline constexpr Eui48 PI_TO_BOARD{0x91, 0xE0, 0xF0, 0x00, 0xFE, 0x01};
inline constexpr Eui48 BOARD_TO_PI{0x91, 0xE0, 0xF0, 0x00, 0xFE, 0x02};

/// A test frame from @p source with @p count, sent at @p avtp_time_ns.
[[nodiscard]] inline auto make_test_frame(Eui48 const& source, uint32_t const count, uint32_t const avtp_time_ns)
    -> std::array<uint8_t, TEST_FRAME_OCTETS>
{
    TestStreamHeader h{};
    h.ethernet = statusbar::ieee::EthernetFrame{
        .dest_mac = BOARD_TO_PI,
        .src_mac = source,
        .vlan_tag = statusbar::ieee::VlanTag{TEST_VLAN, false, TEST_PRIORITY},
        .ethertype = statusbar::ieee::protocols::ETHERTYPE_AVTP};
    h.subtype = AAF_SUBTYPE;
    h.flags = uint8_t{0x81};
    h.sequence = static_cast<uint8_t>(count);
    h.avtp_timestamp = avtp_time_ns;
    h.count = count;
    std::array<uint8_t, TEST_FRAME_OCTETS> frame{};
    std::ranges::copy(std::bit_cast<std::array<uint8_t, sizeof(TestStreamHeader)>>(h), frame.begin());
    return frame;
}

/// The header of @p octets when it is a tagged AVTP frame long enough.
[[nodiscard]] inline auto read_test_frame(std::span<uint8_t const> const octets) -> std::optional<TestStreamHeader>
{
    if (octets.size() < sizeof(TestStreamHeader)) {
        return std::nullopt;
    }
    std::array<uint8_t, sizeof(TestStreamHeader)> bytes{};
    std::ranges::copy(octets.first(sizeof(TestStreamHeader)), bytes.begin());
    auto const h = std::bit_cast<TestStreamHeader>(bytes);
    bool const tagged_avtp = h.ethernet.vlan_tag.is_set() && h.ethernet.ethertype == statusbar::ieee::protocols::ETHERTYPE_AVTP;
    return tagged_avtp ? std::optional<TestStreamHeader>{h} : std::nullopt;
}

}  // namespace app
