// Copyright 2026 Jeff Koftinoff <jeff.koftinoff@statusbar.com>
// SPDX-License-Identifier: MIT
#pragma once

/// The bench's test streams on the loop (lib/own_loop): the hooks that
/// count the Pi's stream and send the board's.

#include "loop.hpp"

namespace app {

/// The loop's hooks for the test streams; the control thread is woken by
/// @p wake_control.
[[nodiscard]] auto test_stream_hooks(statusbar::sg14::inplace_function<void(), 16> wake_control) -> own::LoopHooks;

}  // namespace app
