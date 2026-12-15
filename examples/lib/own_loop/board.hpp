// Copyright 2026 Jeff Koftinoff <jeff.koftinoff@statusbar.com>
// SPDX-License-Identifier: MIT
#pragma once

/// The NUCLEO-H753ZI's MAC brought up: the board's part (h7_mac_board.h),
/// then the driver's start(), with the board's own address.

#include "h7_mac.hpp"

#include <cstdint>

namespace own {

/// ST's prefix with the locally administered bit, and the chip's ID folded
/// into the rest.
[[nodiscard]] auto board_address() -> h7::Eui48;

/// @p mac started with the PHY latency @p phy_latency_ns each way and a PTP
/// clock of @p ptp_hz; what happened is printed. Boot time only.
[[nodiscard]] auto start_board_mac(h7::Mac& mac, int64_t phy_latency_ns, uint32_t ptp_hz) -> bool;

}  // namespace own
