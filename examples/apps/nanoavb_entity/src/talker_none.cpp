// Copyright 2026 Jeff Koftinoff <jeff.koftinoff@statusbar.com>
// SPDX-License-Identifier: MIT

/// The entity with no talker: see app_talker.hpp.

#include "app_talker.hpp"

namespace app {

void talker_configure(statusbar::ieee::Eui48 const& /*destination*/, statusbar::ieee::Eui48 const& /*source*/)
{}

}  // namespace app
