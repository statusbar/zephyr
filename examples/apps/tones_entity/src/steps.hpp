// Copyright 2026 Jeff Koftinoff <jeff.koftinoff@statusbar.com>
// SPDX-License-Identifier: MIT
#pragma once

/// For the bench: each received stream's timestamp steps, as the listener's
/// lock rule sees them (steps.cpp). Loop thread.

#include <cstdint>
#include <span>

namespace app {

/// One tagged stream frame the loop's ring took: its sequence number and timestamp noted.
void watch_stream_frame(std::span<uint8_t const> octets, int64_t stamp_ns);

/// A stream frame about to be sent: its sequence noted where it is queued, and the send tag that
/// carries it to watch_tx_sent(). 0 for a frame that is not a stream's.
[[nodiscard]] auto tx_tag_of(std::span<uint8_t const> octets) -> uint32_t;

/// The first 12 s after the media clock's first anchor, in 100 ms buckets: told the anchor once,
/// then each packet's lateness and each drain's frames, by the loop's uptime.
void timeline_anchor(int64_t uptime_ns);
void timeline_packet(int64_t uptime_ns, int64_t late_ns, bool too_late);
void timeline_drained(int64_t uptime_ns, uint32_t frames);

/// Channel 0 of the AAF received (rx) and sent (tx): where it first falls silent after sound,
/// for the delay through the board when a tone fed to it is muted.
void watch_rx_cut(std::span<uint8_t const> octets);
void watch_tx_cut(std::span<uint8_t const> octets);

/// A frame the MAC finished sending, by the tag it was sent with: its sequence noted where it is sent.
void watch_tx_sent(uint32_t tag);

}  // namespace app
