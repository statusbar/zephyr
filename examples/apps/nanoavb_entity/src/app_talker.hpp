// Copyright 2026 Jeff Koftinoff <jeff.koftinoff@statusbar.com>
// SPDX-License-Identifier: MIT

#pragma once

/// The entity's talker: the sender of its one AAF stream. Like gPTP
/// (app_gptp.hpp) it has two forms, and CMakeLists.txt compiles one:
///
///  - talker_zephyr.cpp (CONFIG_NET_GPTP): the stream is sent on launch
///    times of gPTP time, read from the MAC's PTP clock that Zephyr's gPTP
///    stack keeps. It is started and stopped by hand (talker_control.h).
///  - talker_none.cpp: no gPTP time to send on, so no stream.

#include "statusbar/ieee/ieee.hpp"

namespace app {

/// The stream's destination address and the interface's own address. Called
/// when MAAP has defended an address, and again if it defends another: a
/// stream that is running keeps the address it started with.
void talker_configure(statusbar::ieee::Eui48 const& destination, statusbar::ieee::Eui48 const& source);

}  // namespace app
