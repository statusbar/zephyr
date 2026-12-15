// Copyright 2026 Jeff Koftinoff <jeff.koftinoff@statusbar.com>
// SPDX-License-Identifier: MIT
#pragma once

/// The control thread of the bench app: gPTP alone (lib/own_loop's
/// GptpControl), woken by the loop when it queued a gPTP frame and at the
/// port's next deadline.

#include "statusbar/ieee/ieee_ethernet.hpp"

namespace app {

/// Starts the control thread for the board at @p address. The loop must be running.
void gptp_start(statusbar::ieee::Eui48 const& address);

/// Wakes the control thread: the loop's wake_control hook.
void gptp_wake();

}  // namespace app
