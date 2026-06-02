// Copyright 2026 Jeff Koftinoff <jeff.koftinoff@statusbar.com>
// SPDX-License-Identifier: MIT
//
// Pure Layer-2 Ethernet sniffer on the NUCLEO-H753ZI under Zephyr. Opens an
// AF_PACKET / SOCK_RAW socket on the on-board MAC/PHY, receives raw frames (no
// IP/UDP/TCP stack, no gPTP), and parses each with statusbar's ieee module,
// printing src/dst/ethertype/VLAN over the console.

#include <zephyr/kernel.h>
#include <zephyr/net/ethernet.h>
#include <zephyr/net/net_if.h>
#include <zephyr/net/promiscuous.h>
#include <zephyr/net/socket.h>

#include <errno.h>

#include "statusbar/ieee/ieee.hpp"

#include <cstddef>
#include <cstdint>
#include <span>

using namespace statusbar;

int main(void)
{
    printk("\n=== statusbar L2 sniffer on Zephyr (NUCLEO-H753ZI) ===\n");
    printk("raw AF_PACKET socket — no IP/TCP/gPTP, frames parsed by ieee\n");

    net_if* iface = net_if_get_default();
    if (iface == nullptr) {
        printk("no network interface\n");
        return 0;
    }
    net_if_up(iface);

    // Wait briefly for the PHY link to come up.
    for (int waited = 0; !net_if_is_carrier_ok(iface) && waited < 8000; waited += 250) {
        if (waited == 0) {
            printk("waiting for ethernet link (plug in the RJ45)...\n");
        }
        k_msleep(250);
    }
    printk("link: %s\n", net_if_is_carrier_ok(iface) ? "up" : "down (continuing anyway)");

    if (net_promisc_mode_on(iface) == 0) {
        printk("promiscuous mode: on\n");
    }

    int const sock = zsock_socket(AF_PACKET, SOCK_RAW, htons(ETH_P_ALL));
    if (sock < 0) {
        printk("socket() failed: errno %d\n", errno);
        return 0;
    }

    sockaddr_ll addr{};
    addr.sll_family = AF_PACKET;
    addr.sll_ifindex = net_if_get_by_iface(iface);
    if (zsock_bind(sock, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) < 0) {
        printk("bind() failed: errno %d\n", errno);
        return 0;
    }

    printk("sniffing on iface %d:\n", addr.sll_ifindex);

    static uint8_t buf[1518];
    unsigned count = 0;
    for (;;) {
        int const n = zsock_recv(sock, buf, sizeof(buf), 0);
        if (n < 0) {
            printk("recv error: errno %d\n", errno);
            k_msleep(500);
            continue;
        }
        if (n < 14) {
            continue;  // shorter than an Ethernet header
        }

        ieee::EthernetFrame frame{};
        ieee::load_unchecked(std::span<uint8_t const>(buf, static_cast<size_t>(n)), &frame);
        bool const tagged = frame.vlan_tag.tpid.get() != 0;

        printk("[%u] %s -> %s  type 0x%04x%s  %d bytes\n",
               ++count,
               ieee::to_string(frame.src_mac).c_str(),
               ieee::to_string(frame.dest_mac).c_str(),
               static_cast<unsigned>(static_cast<uint16_t>(frame.ethertype)),
               tagged ? " [vlan]" : "",
               n);
    }
    return 0;
}
