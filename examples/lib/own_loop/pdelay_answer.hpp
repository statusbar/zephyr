// Copyright 2026 Jeff Koftinoff <jeff.koftinoff@statusbar.com>
// SPDX-License-Identifier: MIT
#pragma once

/// Pdelay_Req answered on the loop itself (docs/MAC_GPTP_TEST.md).
///
/// A peer measures the link from four stamps: t1 and t4 on its own clock,
/// t2 (the Pdelay_Req's arrival here) and t3 (the Pdelay_Resp's departure)
/// on ours, and it scales our turnaround t3 - t2 by its estimate of our
/// rate. A Mac aborts the exchange when the scaled turnaround is longer
/// than its own t4 - t1, or longer than it plus 200 ppm. Answered through
/// the control thread, behind streams and AVDECC, the turnaround was 1 to
/// 4 ms, and the clock's rate moved enough in that time to fail one
/// exchange in seven.
///
/// So the loop answers at once: the Pdelay_Req is taken as the loop
/// receives it, its Pdelay_Resp is sent in the same wake, and its
/// Follow_Up as soon as reclaim gives the Resp's send stamp. The gPTP port
/// on the control thread never sees a Pdelay_Req. From the Req's arrival
/// until that stamp the loop makes no change to the clock. A change that
/// landed after t2 but before the loop took the Req is taken out of the
/// t3 it reports: a step by its size, a rate change by what it did to the
/// part of the turnaround before it.
///
/// Everything here runs on the loop, except the shell's reads of atomics.

#include "h7_mac.hpp"

#include <cstdint>

namespace own {

/// The loop's own frames: the Pdelay_Resp, whose send stamp is t3, and its
/// Follow_Up. Neither has the control thread's CONTROL_TAG.
constexpr uint32_t PDELAY_RESP_TAG = 0x4000'0001U;
constexpr uint32_t PDELAY_FOLLOW_UP_TAG = 0x4000'0002U;

/// A received gPTP frame, taken at the kernel's @p uptime_ns: when it is a
/// stamped Pdelay_Req for domain 0, its Pdelay_Resp is sent now and true is
/// returned; else false, and the frame is the control thread's.
[[nodiscard]] auto pdelay_take(h7::Mac& mac, h7::ReceivedFrame const& frame, int64_t uptime_ns) -> bool;

/// A frame the loop sent with one of the tags above, finished with.
void pdelay_sent(h7::SentFrame const& sent);

/// Each wake: the Follow_Up, once its t3 is known.
void pdelay_follow_up(h7::Mac& mac);

/// True while an answer's t3 is not known yet, for at most 1 ms of the
/// kernel's uptime (@p uptime_ns now) after the Req was taken: no change
/// may be made to the clock until then.
[[nodiscard]] auto pdelay_holds_clock(int64_t uptime_ns) -> bool;

/// The loop changed the clock just before @p at_ns: its rate by
/// @p rate_ratio (new over old), or a step of @p step_ns.
void pdelay_note_clock_change(int64_t at_ns, double rate_ratio, int64_t step_ns);

}  // namespace own
