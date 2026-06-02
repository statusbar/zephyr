// Copyright 2026 Jeff Koftinoff <jeff.koftinoff@statusbar.com>
// SPDX-License-Identifier: MIT
//
// ZephyrEthPort demo (NUCLEO-H753ZI). Stage 1: drive the port's TX through the
// EthernetPort generic helper send_frame(), emitting a VLAN-tagged test frame
// once per second. Verifies the raw AF_PACKET net_pkt path puts the full frame
// (incl. 802.1Q tag) on the wire verbatim. RX is added in a later stage.

#include <zephyr/kernel.h>

#include "statusbar/net/net_zephyr_eth.hpp"

#include <zephyr/net/net_if.h>

#include <cstddef>
#include <cstdint>
#include <span>

using namespace statusbar;

int main(void)
{
    printk("\n=== statusbar ZephyrEthPort demo (NUCLEO-H753ZI) ===\n");

    auto opened = net::ZephyrEthPort::open();
    if (!opened) {
        printk("ZephyrEthPort::open failed\n");
        return 0;
    }
    auto& port = *opened;
    printk("opened: if_index=%u mac=%s\n", port.interface_index(),
           ieee::to_string(port.hardware_address()).c_str());

    // net_if_tx drops frames while the PHY carrier (NET_IF_LOWER_UP) is clear,
    // so wait for link before sending (as the other board apps do).
    struct net_if* const iface = net_if_get_default();
    for (int w = 0; iface != nullptr && !net_if_is_carrier_ok(iface) && w < 8000; w += 250) {
        k_msleep(250);
    }
    printk("carrier: %s\n",
           (iface != nullptr && net_if_is_carrier_ok(iface)) ? "up" : "down (sending anyway)");

    uint16_t seq = 0;
    for (;;) {
        auto const st = net::send_frame(port, 0, [&](std::span<uint8_t> buf) -> size_t {
            // dst: an AVB-style stream multicast; src: our MAC.
            static uint8_t const dst[6] = {0x91, 0xe0, 0xf0, 0x00, 0x0e, 0x80};
            auto const& src = port.hardware_address().value;
            size_t n = 0;
            for (uint8_t b : dst) {
                buf[n++] = b;
            }
            for (uint8_t b : src) {
                buf[n++] = b;
            }
            buf[n++] = 0x81;  // 802.1Q TPID 0x8100
            buf[n++] = 0x00;
            buf[n++] = 0x60;  // TCI: PCP=3, DEI=0, VID=2  -> 0x6002
            buf[n++] = 0x02;
            buf[n++] = 0x22;  // inner ethertype 0x22f0 (AVTP)
            buf[n++] = 0xf0;
            buf[n++] = static_cast<uint8_t>(seq >> 8);
            buf[n++] = static_cast<uint8_t>(seq & 0xFF);
            while (n < 60) {  // pad to minimum frame size
                buf[n++] = 0x00;
            }
            return n;
        });
        printk("tx seq=%u %s\n", seq, st ? "ok" : "ERR");
        ++seq;

        // Drain all currently-available RX frames (poll-driven; fd()==-1).
        for (;;) {
            auto rg = net::rx_guard(port);
            if (!rg || !rg->has_value()) {
                break;
            }
            auto& guard = **rg;
            ieee::EthernetFrame frame{};
            (void)ieee::load_unchecked(guard.buffer(), &frame);
            bool const tagged = frame.vlan_tag.tpid.get() != 0;
            printk("  rx %u B  t=%lld ns  type=0x%04x%s\n",
                   static_cast<unsigned>(guard.buffer().size()),
                   static_cast<long long>(guard.timestamp_ns()),
                   static_cast<unsigned>(static_cast<uint16_t>(frame.ethertype)),
                   tagged ? " [vlan]" : "");
        }

        k_msleep(1000);
    }
    return 0;
}
