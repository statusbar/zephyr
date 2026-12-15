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
#include "statusbar/mem/mem_pools.hpp"
#include "statusbar/sg14/inplace_function.h"

#include <array>
#include <atomic>
#include <cstdint>

#include <zephyr/kernel.h>

namespace own {

constexpr size_t FRAME_OCTETS = 1522;

/// A gPTP frame the loop received, with its receive stamp: its payload
/// (the frame after its Ethernet header) in a block of control_pools().
struct GptpFrame
{
    statusbar::mem::PoolBlock payload;
    bool stamped{false};
    int64_t stamp_ns{0};
    /// The LSE's totals when the loop took the frame (lse.hpp), for the
    /// bench's comparison of the two rates.
    uint64_t lse_ticks{0};
    uint64_t lse_cycles{0};
};

/// A whole frame, either way between the loop and the control thread, in
/// a block of control_pools(). The block has one owner all the way: the
/// sender, the queue, then whoever takes it from the queue, and the frame
/// is not copied. A frame to send may ask for its send stamp, which comes
/// back in a SentStamp with its tag.
struct ControlFrame
{
    statusbar::mem::PoolBlock frame;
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
/// The rate is held less 1, so a command's first value is all zeros and
/// the loop's queues are zeroed at start, not copied from flash; for a
/// rate within a factor of 2 of 1, the rate comes back exactly.
struct ClockCommand
{
    bool step{false};
    int64_t step_ns{0};
    double rate_less_1{0.0};

    [[nodiscard]] auto rate() const -> double { return 1.0 + rate_less_1; }
};

constexpr size_t GPTP_QUEUE = 16;
constexpr size_t CONTROL_IN_QUEUE = 8;
/// A talker of both bound streams that leaves has the entity send each
/// registered controller 8 notifications at once, and while streaming the
/// loop sends one frame after each packet: room for four controllers.
constexpr size_t CONTROL_OUT_QUEUE = 32;
constexpr size_t STAMP_QUEUE = 8;
constexpr size_t CLOCK_QUEUE = 4;

struct LoopQueues
{
    statusbar::itc::MessagePipe<GptpFrame, GPTP_QUEUE, statusbar::itc::Policy::Fifo> gptp_in;
    statusbar::itc::MessagePipe<ControlFrame, CONTROL_IN_QUEUE, statusbar::itc::Policy::Fifo> control_in;
    statusbar::itc::MessagePipe<ControlFrame, CONTROL_OUT_QUEUE, statusbar::itc::Policy::Fifo> control_out;
    statusbar::itc::MessagePipe<SentStamp, STAMP_QUEUE, statusbar::itc::Policy::Fifo> stamps;
    statusbar::itc::MessagePipe<ClockCommand, CLOCK_QUEUE, statusbar::itc::Policy::Fifo> clock;
    /// Given by the loop when it queued a send stamp.
    k_sem stamp_wake{};
    /// Frames the loop put in control_in, and took from control_out, since
    /// start: with the control thread's own counts, how full each was.
    std::atomic<uint32_t> control_in_put{0};
    std::atomic<uint32_t> control_out_taken{0};
    /// The control thread's: frames it took from control_in since start,
    /// so the loop knows how full control_in is.
    std::atomic<uint32_t> control_in_taken{0};
    /// The control thread's: frames it put in control_out since start, and
    /// the most control_out held just after it put one.
    uint32_t control_out_put{0};
    uint32_t control_out_most{0};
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
/// A control frame that asked for its send stamp carries this too: only
/// those hand a stamp back to the control thread (queues.stamps).
constexpr uint32_t STAMP_TAG = 0x2000'0000U;
/// The bits of a tag its sender chose.
constexpr uint32_t TAG_BITS = 0x1FFF'FFFFU;

/// Starts the loop on @p mac, which start() has brought up. The loop owns it
/// from then on.
void loop_start(h7::Mac& mac, LoopHooks hooks);

[[nodiscard]] auto loop_queues() -> LoopQueues&;

/// The blocks control frames travel in, both ways, by size class: the
/// loop takes them for frames it receives and gives back the ones it sent;
/// the control thread the other way round (statusbar/mem/mem_pools.hpp).
[[nodiscard]] auto control_pools() -> statusbar::mem::Pools&;

/// @p frame queued for the loop to send, on the control thread: false, and
/// its block given back, when it is empty or control_out is full. @p stamp
/// asks for the send stamp, under @p tag.
[[nodiscard]] auto queue_control_out(statusbar::mem::PoolBlock frame, bool stamp, uint32_t tag) -> bool;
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
