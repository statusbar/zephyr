// Copyright 2026 Jeff Koftinoff <jeff.koftinoff@statusbar.com>
// SPDX-License-Identifier: MIT

#pragma once

/// The entity's gPTP, in one of two forms. CMakeLists.txt compiles the one
/// the configuration asks for; main.cpp calls the same function for either.
///
///  - gptp_own.cpp (the default): the statusbar slave port on a packet
///    socket. A packet socket gives no hardware timestamps, so the port
///    follows Announce and Sync and cannot measure the link delay.
///  - gptp_zephyr.cpp (CONFIG_NET_GPTP): Zephyr's own gPTP stack, which
///    takes the gPTP frames inside the network stack with the MAC's
///    timestamps. The entity then reads the grandmaster, the path delay and
///    the asCapable flag from that stack's data sets and reports them in
///    ADP and GET_AVB_INFO.

#include "statusbar/nanoavb/nanoavb.hpp"
#include "statusbar/net/net_message_reactor.hpp"

namespace app {

/// Put the entity's gPTP on @p reactor. Called once, after the handlers are
/// on the reactor and their callbacks are wired.
void add_gptp(
    statusbar::net::MessageReactor& reactor,
    statusbar::nanoavb::NanoAvbComponents& components,
    statusbar::nanoavb::NanoAvbNetHandlers& handlers,
    statusbar::ieee::Eui64 const& entity_id);

}  // namespace app
