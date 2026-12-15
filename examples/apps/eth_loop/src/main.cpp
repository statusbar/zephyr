// Copyright 2026 Jeff Koftinoff <jeff.koftinoff@statusbar.com>
// SPDX-License-Identifier: MIT

/// The own Ethernet loop on the NUCLEO-H753ZI, for the bench: Zephyr brings
/// the board up and runs the threads, the timer and the shell; the MAC is
/// ours (lib/h7_mac), driven by one loop (lib/own_loop) with no interrupts,
/// which here runs the bench's test streams (test_stream.hpp); gPTP is avb's
/// GptpSlavePort on the MAC's own stamps, on a thread of its own
/// (gptp_thread.hpp).

#include "board.hpp"
#include "gptp_thread.hpp"
#include "h7_mac.hpp"
#include "loop.hpp"
#include "statusbar/ieee/ieee_protocols.hpp"
#include "test_frames.hpp"
#include "test_stream.hpp"

namespace {

h7::Mac mac;

}  // namespace

int main()
{
    if (!own::start_board_mac(mac, APP_PHY_LATENCY_NS, APP_PTP_HZ)) {
        return 0;
    }
    mac.add_multicast(statusbar::ieee::protocols::GPTP_MULTICAST_MAC);
    mac.add_multicast(app::PI_TO_BOARD);
    own::loop_start(mac, app::test_stream_hooks([] { app::gptp_wake(); }));
    app::gptp_start(mac.address());
    return 0;
}
