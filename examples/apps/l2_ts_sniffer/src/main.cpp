// Copyright 2026 Jeff Koftinoff <jeff.koftinoff@statusbar.com>
// SPDX-License-Identifier: MIT
//
// Pure Layer-2 sniffer with HARDWARE RX timestamps on the NUCLEO-H753ZI under
// Zephyr. The STM32H7 MAC's IEEE-1588 unit (PTP clock) timestamps each received
// frame; we capture via the promiscuous net_pkt API (which carries that
// timestamp), read it with net_pkt_timestamp_ns(), and parse the frame with
// statusbar's ieee module. No IP/UDP/TCP, no gPTP stack.

#include <zephyr/drivers/ptp_clock.h>
#include <zephyr/kernel.h>
#include <zephyr/net/ethernet.h>
#include <zephyr/net/net_if.h>
#include <zephyr/net/net_pkt.h>
#include <zephyr/net/promiscuous.h>
#include <zephyr/net/ptp_time.h>

#include "statusbar/ieee/ieee.hpp"

#include <cstddef>
#include <cstdint>
#include <span>

using namespace statusbar;

int main(void)
{
    printk("\n=== statusbar L2 + RX hardware timestamp (NUCLEO-H753ZI) ===\n");

    struct net_if* iface = net_if_get_default();
    if (iface == nullptr) {
        printk("no network interface\n");
        return 0;
    }
    net_if_up(iface);

    // The MAC's IEEE-1588 PTP clock device.
    struct device const* ptp = net_eth_get_ptp_clock(iface);
    if (ptp != nullptr) {
        struct net_ptp_time t{};
        if (ptp_clock_get(ptp, &t) == 0) {
            printk("PTP clock '%s': now = %lld ns\n", ptp->name,
                   static_cast<long long>(net_ptp_time_to_ns(&t)));
        } else {
            printk("PTP clock '%s' present (read failed)\n", ptp->name);
        }
    } else {
        printk("PTP clock: NOT available — RX timestamps will read 0\n");
    }

    for (int w = 0; !net_if_is_carrier_ok(iface) && w < 8000; w += 250) {
        k_msleep(250);
    }
    printk("link: %s\n", net_if_is_carrier_ok(iface) ? "up" : "down (continuing)");

    net_promisc_mode_on(iface);
    printk("capturing with RX hardware timestamps:\n");

    static uint8_t buf[1518];
    unsigned count = 0;
    for (;;) {
        struct net_pkt* pkt = net_promisc_mode_wait_data(K_FOREVER);
        if (pkt == nullptr) {
            continue;
        }

        net_time_t const ts_ns = net_pkt_timestamp_ns(pkt);

        size_t len = net_pkt_get_len(pkt);
        if (len > sizeof(buf)) {
            len = sizeof(buf);
        }
        net_pkt_cursor_init(pkt);
        int const r = net_pkt_read(pkt, buf, len);
        net_pkt_unref(pkt);
        if (r != 0 || len < 14) {
            continue;
        }

        ieee::EthernetFrame frame{};
        ieee::load_unchecked(std::span<uint8_t const>(buf, len), &frame);
        bool const tagged = frame.vlan_tag.tpid.get() != 0;

        printk("[%u] t=%lld ns  %s -> %s  type 0x%04x%s  %u B\n",
               ++count,
               static_cast<long long>(ts_ns),
               ieee::to_string(frame.src_mac).c_str(),
               ieee::to_string(frame.dest_mac).c_str(),
               static_cast<unsigned>(static_cast<uint16_t>(frame.ethertype)),
               tagged ? " [vlan]" : "",
               static_cast<unsigned>(len));
    }
    return 0;
}
