// Copyright 2026 Jeff Koftinoff <jeff.koftinoff@statusbar.com>
// SPDX-License-Identifier: MIT
//
// Transmit 802.1AS gPTP Sync messages on raw Layer-2 and print the STM32H7
// MAC's HARDWARE TX timestamp. The frame is hand-built (PTP v2 two-step Sync),
// sent through the ethernet L2 (which prepends the header with ethertype
// 0x88f7 and the gPTP multicast dst), marked for TX timestamping; the MAC's
// timestamp comes back asynchronously via a net_if timestamp callback.

#include <cstdint>

#include <zephyr/kernel.h>
#include <zephyr/net/ethernet.h>
#include <zephyr/net/net_core.h>
#include <zephyr/net/net_if.h>
#include <zephyr/net/net_linkaddr.h>
#include <zephyr/net/net_pkt.h>
#include <zephyr/net/ptp_time.h>

// 802.1AS gPTP multicast destination.
static uint8_t const gptp_mac[6] = {0x01, 0x80, 0xc2, 0x00, 0x00, 0x0e};

// PTP v2 two-step Sync: 34-byte common header + 10-byte Sync body = 44 bytes.
static uint8_t sync_msg[44] = {
    0x10,                                // majorSdoId=1 (gPTP) | messageType=0 (Sync)
    0x02,                                // versionPTP = 2
    0x00, 0x2C,                          // messageLength = 44
    0x00,                                // domainNumber
    0x00,                                // minorSdoId
    0x02, 0x00,                          // flagField: twoStepFlag
    0,    0,    0, 0, 0, 0, 0, 0,        // correctionField
    0,    0,    0, 0,                    // reserved
    0,    0,    0, 0, 0, 0, 0, 0,        // sourcePortIdentity.clockIdentity (filled from MAC)
    0x00, 0x01,                          // sourcePortIdentity.portNumber = 1
    0x00, 0x00,                          // sequenceId (filled per send)
    0x00,                                // controlField = Sync
    0x00,                                // logMessageInterval (0 = 1 s)
    0,    0,    0, 0, 0, 0, 0, 0, 0, 0,  // originTimestamp = 0 (two-step)
};

static uint16_t volatile g_seq = 0;
static struct net_if_timestamp_cb g_ts_cb;

// Fires from the TX-timestamp thread once the MAC has stamped a sent frame.
static void tx_timestamp_cb(struct net_pkt* pkt)
{
    net_time_t const ts = net_pkt_timestamp_ns(pkt);
    printk("  -> TX hw timestamp: seq=%u  t=%lld ns\n", static_cast<unsigned>(g_seq), static_cast<long long>(ts));
    net_pkt_unref(pkt);  // balances the ref taken before net_if_queue_tx()
}

int main(void)
{
    printk("\n=== statusbar L2 TX gPTP Sync + TX timestamp (NUCLEO-H753ZI) ===\n");

    struct net_if* iface = net_if_get_default();
    if (iface == nullptr) {
        printk("no network interface\n");
        return 0;
    }
    net_if_up(iface);

    // clockIdentity = the interface MAC expanded to an EUI-64.
    struct net_linkaddr* la = net_if_get_link_addr(iface);
    if (la != nullptr && la->len == 6) {
        sync_msg[20] = la->addr[0];
        sync_msg[21] = la->addr[1];
        sync_msg[22] = la->addr[2];
        sync_msg[23] = 0xFF;
        sync_msg[24] = 0xFE;
        sync_msg[25] = la->addr[3];
        sync_msg[26] = la->addr[4];
        sync_msg[27] = la->addr[5];
        printk(
            "src MAC %02x:%02x:%02x:%02x:%02x:%02x\n",
            la->addr[0],
            la->addr[1],
            la->addr[2],
            la->addr[3],
            la->addr[4],
            la->addr[5]);
    }

    // Deliver TX timestamps for our frames on this interface to tx_timestamp_cb.
    net_if_register_timestamp_cb(&g_ts_cb, nullptr, iface, tx_timestamp_cb);

    for (int w = 0; !net_if_is_carrier_ok(iface) && w < 8000; w += 250) {
        k_msleep(250);
    }
    printk("link: %s\n", net_if_is_carrier_ok(iface) ? "up" : "down (continuing)");
    printk("sending a gPTP Sync (0x88f7 -> 01:80:c2:00:00:0e) every 1 s:\n");

    for (;;) {
        struct net_pkt* pkt =
            net_pkt_alloc_with_buffer(iface, sizeof(sync_msg), AF_UNSPEC, static_cast<net_ip_protocol>(0), K_MSEC(200));
        if (pkt == nullptr) {
            printk("net_pkt alloc failed\n");
            k_msleep(1000);
            continue;
        }

        net_pkt_set_ll_proto_type(pkt, NET_ETH_PTYPE_PTP);  // ethertype 0x88f7
        net_linkaddr_set(net_pkt_lladdr_dst(pkt), gptp_mac, sizeof(gptp_mac));
        net_pkt_set_tx_timestamping(pkt, true);

        uint16_t const seq = ++g_seq;
        sync_msg[30] = static_cast<uint8_t>(seq >> 8);
        sync_msg[31] = static_cast<uint8_t>(seq & 0xFF);

        if (net_pkt_write(pkt, sync_msg, sizeof(sync_msg)) < 0) {
            printk("net_pkt write failed\n");
            net_pkt_unref(pkt);
            k_msleep(1000);
            continue;
        }

        printk("sent Sync seq=%u\n", seq);
        net_pkt_ref(pkt);  // kept alive until the TX-timestamp callback unrefs it
        net_if_queue_tx(iface, pkt);

        k_msleep(1000);
    }
    return 0;
}
