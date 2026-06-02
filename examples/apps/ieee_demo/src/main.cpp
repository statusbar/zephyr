// Copyright 2026 Jeff Koftinoff <jeff.koftinoff@statusbar.com>
// SPDX-License-Identifier: MIT
//
// statusbar `ieee` (IEEE 802 Ethernet wire format) on the NUCLEO-H753ZI under
// Zephyr: parse a raw Ethernet frame and a VLAN-tagged frame, printing fields
// over the VCP. The same EthernetFrame type is what raw L2 RX/TX will use.

#include <zephyr/kernel.h>

#include "statusbar/ieee/ieee.hpp"

#include <array>
#include <cstdint>

using namespace statusbar;

namespace {

void dump(char const* label, std::span<uint8_t const> bytes)
{
    ieee::EthernetFrame frame{};
    auto const consumed = ieee::load_unchecked(bytes, &frame);
    printk("%s:\n", label);
    printk("  dst MAC:   %s\n", ieee::to_string(frame.dest_mac).c_str());
    printk("  src MAC:   %s\n", ieee::to_string(frame.src_mac).c_str());
    bool const tagged = frame.vlan_tag.tpid.get() != 0;
    printk("  VLAN:      %s", tagged ? "yes" : "no");
    if (tagged) {
        printk(" (id %u)", static_cast<unsigned>(frame.vlan_tag.tci.get() & 0x0FFF));
    }
    printk("\n  ethertype: 0x%04x\n", static_cast<unsigned>(static_cast<uint16_t>(frame.ethertype)));
    printk("  header:    %u bytes\n", static_cast<unsigned>(consumed));
}

}  // namespace

int main(void)
{
    printk("\n=== statusbar ieee on Zephyr (NUCLEO-H753ZI) ===\n");

    // dst 01:02:03:04:05:06, src aa:bb:cc:dd:ee:ff, ethertype 0x0800 (IPv4)
    std::array<uint8_t, 20> const untagged = {
        0x01, 0x02, 0x03, 0x04, 0x05, 0x06,  // dst MAC
        0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xFF,  // src MAC
        0x08, 0x00,                          // ethertype: IPv4
        0x45, 0x00, 0x00, 0x14, 0x00, 0x00,  // payload
    };
    dump("untagged frame", untagged);

    // ... with an 802.1Q VLAN tag (TPID 0x8100, VLAN id 100)
    std::array<uint8_t, 22> const vlan = {
        0x01, 0x02, 0x03, 0x04, 0x05, 0x06,  // dst MAC
        0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xFF,  // src MAC
        0x81, 0x00,                          // TPID: 802.1Q
        0x00, 0x64,                          // TCI: VLAN id 100
        0x08, 0x00,                          // ethertype: IPv4
        0x45, 0x00, 0x00, 0x14,              // payload
    };
    dump("vlan-tagged frame", vlan);

    printk("=== done ===\n");
    return 0;
}
