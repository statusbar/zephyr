// Copyright 2026 Jeff Koftinoff <jeff.koftinoff@statusbar.com>
// SPDX-License-Identifier: MIT
//
// Slim variant of ieee_demo: parse Ethernet frames with the statusbar `ieee`
// module, but format MAC addresses by hand (printk %02x) rather than via
// ieee::to_string(). to_string() once used std::format, which dragged about
// 330 KB of float tables and locale code into ieee_demo; it now formats with
// core's heap-free fmt, and the two images differ by about 1 KB.

#include <zephyr/kernel.h>

#include "statusbar/ieee/ieee.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

using namespace statusbar;

namespace {

void print_mac(uint8_t const* m)
{
    printk("%02x:%02x:%02x:%02x:%02x:%02x", m[0], m[1], m[2], m[3], m[4], m[5]);
}

void dump(char const* label, std::span<uint8_t const> bytes)
{
    ieee::EthernetFrame frame{};
    auto const consumed = ieee::load_unchecked(bytes, &frame);

    printk("%s:\n  dst ", label);
    print_mac(bytes.data());      // dst MAC = bytes 0..5
    printk("\n  src ");
    print_mac(bytes.data() + 6);  // src MAC = bytes 6..11
    bool const tagged = frame.vlan_tag.tpid.get() != 0;
    printk("\n  VLAN: %s", tagged ? "yes" : "no");
    if (tagged) {
        printk(" (id %u)", static_cast<unsigned>(frame.vlan_tag.tci.get() & 0x0FFF));
    }
    printk("\n  ethertype 0x%04x  header %u bytes\n",
           static_cast<unsigned>(static_cast<uint16_t>(frame.ethertype)),
           static_cast<unsigned>(consumed));
}

}  // namespace

int main(void)
{
    printk("\n=== statusbar ieee_slim (no std::format) ===\n");

    std::array<uint8_t, 20> const untagged = {
        0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0xAA, 0xBB, 0xCC, 0xDD,
        0xEE, 0xFF, 0x08, 0x00, 0x45, 0x00, 0x00, 0x14, 0x00, 0x00,
    };
    dump("untagged frame", untagged);

    std::array<uint8_t, 22> const vlan = {
        0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0xAA, 0xBB, 0xCC, 0xDD, 0xEE,
        0xFF, 0x81, 0x00, 0x00, 0x64, 0x08, 0x00, 0x45, 0x00, 0x00, 0x14,
    };
    dump("vlan-tagged frame", vlan);

    printk("=== done ===\n");
    return 0;
}
