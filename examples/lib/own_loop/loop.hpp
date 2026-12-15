// Copyright 2026 Jeff Koftinoff <jeff.koftinoff@statusbar.com>
// SPDX-License-Identifier: MIT
#pragma once

/// The loop: the one thread that touches the Ethernet MAC (lib/h7_mac).
///
/// A 50 us timer wakes it. Each wake, in order: it reads the PTP clock,
/// collects sent frames, takes received frames, runs the application's
/// media step, sends what the control thread queued, applies a clock change
/// the control thread asked for, and lets the driver look after its link
/// and its faults. It is cooperative and at the top priority: nothing
/// interrupts it but the kernel's tick and the UART.
///
/// A received frame goes, by its kind: a Pdelay_Req is answered on the loop
/// itself (pdelay_answer.hpp); any other gPTP frame to the control thread's
/// gPTP queue; any other to the application's stream hook first, and if
/// that does not take it, to the control thread's frame queue (when the
/// application asks for that), else it is counted and dropped.
///
/// The control thread's frames go out one after each stream frame while a
/// stream ran in the last millisecond, so a stream frame never has more
/// than one other frame ahead of it in the MAC's one transmit queue; with
/// no stream, up to 4 a wake.
///
/// The control thread talks to the loop only through the queues here: each
/// has one writer and one reader and never waits.

#include "h7_mac.hpp"
#include "statusbar/itc/itc_message_pipe.hpp"
#include "statusbar/sg14/inplace_function.h"

#include <array>
#include <cstdint>

#include <zephyr/kernel.h>

namespace own {

constexpr size_t FRAME_OCTETS = 1522;

/// A gPTP frame the loop received, with its receive stamp.
struct GptpFrame
{
    std::array<uint8_t, 128> payload{};
    uint16_t length{0};
    bool stamped{false};
    int64_t stamp_ns{0};
    /// The LSE's totals when the loop took the frame (lse.hpp), for the
    /// bench's comparison of the two rates.
    uint64_t lse_ticks{0};
    uint64_t lse_cycles{0};
};

/// A whole frame, either way between the loop and the control thread. A
/// frame to send may ask for its send stamp, which comes back in a
/// SentStamp with its tag.
struct ControlFrame
{
    std::array<uint8_t, FRAME_OCTETS> octets{};
    uint16_t length{0};
    bool stamp{false};
    uint32_t tag{0};
};

struct SentStamp
{
    uint32_t tag{0};
    bool ok{false};
    int64_t stamp_ns{0};
};

/// A change to the PTP clock, applied by the loop when the MAC is free.
struct ClockCommand
{
    bool step{false};
    int64_t step_ns{0};
    double rate{1.0};
};

constexpr size_t GPTP_QUEUE = 16;
constexpr size_t CONTROL_QUEUE = 8;
constexpr size_t STAMP_QUEUE = 8;
constexpr size_t CLOCK_QUEUE = 4;

struct LoopQueues
{
    statusbar::itc::MessagePipe<GptpFrame, GPTP_QUEUE, statusbar::itc::Policy::Fifo> gptp_in;
    statusbar::itc::MessagePipe<ControlFrame, CONTROL_QUEUE, statusbar::itc::Policy::Fifo> control_in;
    statusbar::itc::MessagePipe<ControlFrame, CONTROL_QUEUE, statusbar::itc::Policy::Fifo> control_out;
    statusbar::itc::MessagePipe<SentStamp, STAMP_QUEUE, statusbar::itc::Policy::Fifo> stamps;
    statusbar::itc::MessagePipe<ClockCommand, CLOCK_QUEUE, statusbar::itc::Policy::Fifo> clock;
    /// Given by the loop when it queued a send stamp.
    k_sem stamp_wake{};
};

/// What the application runs on the loop.
struct LoopHooks
{
    /// Offered each received frame that is not gPTP: true when it took it.
    statusbar::sg14::inplace_function<bool(h7::ReceivedFrame const&), 16> on_stream;
    /// The media step, told the wake's PTP time: true when it did something.
    statusbar::sg14::inplace_function<bool(int64_t), 16> media;
    /// A frame the application sent, finished with.
    statusbar::sg14::inplace_function<void(h7::SentFrame const&), 16> on_sent;
    /// The loop queued something for the control thread.
    statusbar::sg14::inplace_function<void(), 16> wake_control;
    /// Frames nothing else took go to the control thread.
    bool deliver_control{false};
};

/// The control thread's frames carry this in their tag.
constexpr uint32_t CONTROL_TAG = 0x8000'0000U;

/// Starts the loop on @p mac, which start() has brought up. The loop owns it
/// from then on.
void loop_start(h7::Mac& mac, LoopHooks hooks);

[[nodiscard]] auto loop_queues() -> LoopQueues&;
/// The MAC, for its counters, its link and its clock's time registers.
[[nodiscard]] auto loop_mac() -> h7::Mac&;
/// The wakes the loop has run.
[[nodiscard]] auto loop_wakes() -> uint32_t;
/// The steps of the PTP clock the loop has applied. Loop thread.
[[nodiscard]] auto loop_clock_steps() -> uint32_t;
/// The kernel's uptime at this wake: the loop's own timing, never stepped. Loop thread.
[[nodiscard]] auto loop_uptime_ns() -> int64_t;
/// True on the loop's own thread.
[[nodiscard]] auto on_loop_thread() -> bool;
/// The media step sent a stream frame this wake.
void loop_note_stream_sent();

}  // namespace own
