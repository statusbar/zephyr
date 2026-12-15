// Copyright 2026 Jeff Koftinoff <jeff.koftinoff@statusbar.com>
// SPDX-License-Identifier: MIT

/// The NUCLEO-H753ZI's MAC brought up: see board.hpp.

#include "board.hpp"

#include "loop.hpp"
#include "lse.hpp"

#include <zephyr/sys/printk.h>

namespace own {

auto board_address() -> h7::Eui48
{
    uint32_t id[3]{};
    h7_mac_board_unique_id(id);
    uint32_t const mix = id[0] ^ id[1] ^ id[2];
    return h7::Eui48{0x02, 0x80, 0xE1, static_cast<uint8_t>(mix >> 16), static_cast<uint8_t>(mix >> 8), static_cast<uint8_t>(mix)};
}

namespace {

/// The LSE's capture started; a board without it runs without it.
[[nodiscard]] auto start_lse(uint32_t const ahb_hz) -> bool
{
    bool const lse = lse_start(ahb_hz);
    printk("lse: %s\n", lse ? "captured by TIM16" : "not running");
    return true;
}

}  // namespace

auto start_board_mac(h7::Mac& mac, int64_t const phy_latency_ns, uint32_t const ptp_hz) -> bool
{
    h7_mac_memory memory{};
    uint32_t ahb_hz = 0;
    if (h7_mac_board_start(&memory, &ahb_hz) != 0 || ahb_hz <= ptp_hz) {
        printk("mac: the board's set-up failed (AHB %u Hz)\n", ahb_hz);
        return false;
    }
    auto const started = mac.start(
        h7::MacConfig{
            .address = board_address(),
            .rx_stamps = OWN_LOOP_RX_STAMPS_ALL != 0 ? h7::RxStamps::all : h7::RxStamps::ptp_events,
            .rx_latency_ns = phy_latency_ns,
            .tx_latency_ns = phy_latency_ns,
            .phy_address = 0,
            .ptp_hz = ptp_hz,
            .send_blocks = &control_pools()},
        memory,
        ahb_hz);
    printk("mac: %s, AHB %u Hz\n", started ? "started" : "did not start", ahb_hz);
    return started && start_lse(ahb_hz);
}

}  // namespace own
