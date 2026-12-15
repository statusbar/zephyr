// Copyright 2026 Jeff Koftinoff <jeff.koftinoff@statusbar.com>
// SPDX-License-Identifier: MIT
#pragma once

/// The control thread: the entity's control plane on a MessageReactor, and
/// gPTP (lib/own_loop's GptpControl), on frames the loop hands it.
///
/// Its contexts are core's owned interface's (STATUSBAR_RAWNET=owner): the
/// loop queues every control frame it takes, this thread delivers each to
/// the contexts of its ethertype and raises their eventfds, and the reactor
/// then serves them without waiting. What the entity sends goes to the
/// loop's control queue. The thread waits on one doorbell, which the loop
/// rings when it queued something and the shell when it asks for a report,
/// or until the entity's or gPTP's next timer.

#include "room.hpp"
#include "statusbar/avb_entity/avb_entity_tones.hpp"
#include "statusbar/ieee/ieee_ethernet.hpp"
#include "statusbar/sg14/inplace_function.h"

namespace app {

/// The owned interface configured: before the entity is made.
void control_prepare(statusbar::ieee::Eui48 const& address);

/// Rings the doorbell: the loop's wake_control hook.
void control_wake();

/// Starts the entity, arms the allocation guard (init is done), starts the
/// loop with @p start_loop, and runs the control thread on the calling
/// thread; returns only if the entity did not start.
void run_control(
    statusbar::avb_entity::AvbEntityTones& entity,
    Room const& room,
    statusbar::ieee::Eui48 const& address,
    statusbar::sg14::inplace_function<void(), 16> start_loop);

}  // namespace app
