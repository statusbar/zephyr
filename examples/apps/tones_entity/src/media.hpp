// Copyright 2026 Jeff Koftinoff <jeff.koftinoff@statusbar.com>
// SPDX-License-Identifier: MIT
#pragma once

/// The entity's media work on the loop (lib/own_loop): the loop's media
/// step runs the packet that is due by the media clock and drains the
/// stream inputs; the stream frames the loop takes wait for the inputs in a
/// ring of the loop's own; and the stream port's driver (core's
/// EthernetDriverPort) sends and takes through the loop.
///
/// Everything here runs on the loop. A stream send from any other thread is
/// refused and counted.

#include "loop.hpp"
#include "statusbar/avb_entity/avb_entity_tones.hpp"

namespace app {

/// Registers the stream port's driver: sends and takes on the loop. Before
/// the entity is made.
void media_register_driver(statusbar::ieee::Eui48 const& address);

/// The loop's hooks for @p entity; the control thread is woken by @p wake_control.
[[nodiscard]] auto media_hooks(
    statusbar::avb_entity::AvbEntityTones& entity, statusbar::sg14::inplace_function<void(), 16> wake_control) -> own::LoopHooks;

}  // namespace app
