# Plan: our own Ethernet loop and gPTP on the NUCLEO-H753ZI

## Summary

- **The idea.** Zephyr only starts the board and runs its timers and
  threads. Our own small Ethernet driver is run by the one real-time audio
  loop, so the audio never waits behind network work. Time sync uses our
  own gPTP code fed by the chip's hardware timestamps.
- **Why.** On Zephyr's networking a burst of controller traffic stalled the
  audio for up to 2.6 ms. It also took six patches to Zephyr and most of
  the board's RAM.
- **Status, 2026-12-13:**
  - Step 1, the driver alone: passed.
  - Step 2, time sync: works, but limited by the board's poor clock.
    Bench work goes on with a wider correction range for now.
  - Step 3, the audio device on the new loop: running.
- **Decided:**
  - time sync runs outside the audio loop;
  - the clock's rate is set once at start;
  - the tones device is for this board only;
  - the driver lives in this repository.

2026-12-13. It follows the findings in
[TONES_ENTITY_NUCLEO_H753ZI.md](TONES_ENTITY_NUCLEO_H753ZI.md).

## Why

The tones entity streams both ways with a Pi 5 through Zephyr's Ethernet
driver and network stack, but:

- **A burst of control traffic breaks the streams.** Zephyr's driver thread
  and its receive thread are cooperative, and the media thread waits behind
  them for up to 2.6 ms.
- **We already go around the stack at both ends.** Stream frames leave by a
  direct driver send and arrive through a packet filter into our own ring.
  Six patches to Zephyr 4.5.0 hold it together, one of them a fix to a wrong
  receive timestamp in ST's library.
- **The stack costs memory we need.** Main RAM is at 462 KB of 512 KB, and
  Zephyr's networking takes about 79 KB of RAM and 99 KB of flash.

So: Zephyr brings the hardware up, a loop on our timer drives the Ethernet
hardware, and the media thread does all the network work. The super loop
pattern. gPTP becomes a library that code calls.

## What Zephyr still does

Boot, the clock tree, pins, the MPU regions (the uncached area the DMA
needs), threads, the 50 us timer, the serial console and the shell. Later,
flash storage for saved state. `CONFIG_NETWORKING` is off: no network stack,
no Zephyr Ethernet driver, no Zephyr gPTP, no network buffers.

## The driver: ours, with no interrupts

A small driver for the H7's MAC, in this repository.

- **Set-up, once:** the MAC, the MTL queue, the DMA rings, the timestamp
  unit, the address filter, and the PHY (LAN8742A) over MDIO. ST's library
  may do the register set-up; the ring handling is ours.
- **Receive:** the loop reads the receive ring. A frame's timestamp is taken
  from its context descriptor only when the DMA has written it back. A slot
  goes back to the DMA in the same wake.
- **Send:** a frame is put in the transmit ring and the call returns. Finished
  slots are freed on a later wake, and a transmit timestamp that was asked
  for is collected then.
- **Never waits.** A full ring counts a drop. An MDIO read is started on one
  wake and collected on a later one.
- **Faults:** link down and up, a stopped receive DMA, and a DMA bus error
  each have a counted recovery path.
- **PHY latency** in each direction is a configuration value.
- **The manual and the errata:** RM0433 chapter 58, "Ethernet (ETH): media
  access control", and ES0392 section 2.26. The errata to handle first are
  about timestamps or recovery: 2.26.2 and 2.26.12 (the receive DMA may not
  restart after a bus error, the second with receive timestamps on), 2.26.7
  and 2.26.8 (the context descriptor's timestamp status), and 2.26.16
  (timestamp interrupt bits cleared by a write to the status register).

## The loop: the media thread, every 50 us wake

1. Read gPTP time from the MAC's PTP clock.
2. Free finished transmit slots; collect transmit timestamps.
3. Take received frames. A stream frame goes to the kit's input with its
   hardware timestamp. Any other frame goes to the control thread's queue
   with its timestamp.
4. Run the kit's media tick when the media clock says a packet is due.
5. Send the stream frames that are due. One found 100 us or more late is
   dropped and counted.
6. Send at most one frame from the control thread's send queue.

Step 6 is the best-effort limit. The MAC has one transmit queue, and a
stream frame never has more than one other frame ahead of it. gPTP's frames
go through it too: their stamps are hardware's, so a short hold costs no
accuracy.

The media thread stays top priority and cooperative. Nothing else touches
the Ethernet hardware, so there is nothing for it to wait behind.

## The control thread

The kit's control work stays here: ADP, AECP, ACMP, MSRP, MVRP, MAAP and the
end of cycle. It trades frames with the loop through two lock-free queues
(one writer and one reader each) and never touches the hardware. A
descriptor answer inside the loop would overrun a wake, which already takes
48 to 100 us when it has a packet to build.

## gPTP: avb's `GptpSlavePort`

The library exists: `avb/statusbar/gptp/gptp_slave_port.hpp`.

- It is told the time. It takes each frame with its hardware receive stamp
  (`receive_frame`), takes transmit stamps back after a send
  (`report_tx_timestamp`), and runs on `tick()`.
- It sends Pdelay_Req, answers the peer's Pdelay_Req, follows Announce and
  Sync, and has a servo.
- It drops an event message that arrived without a stamp, the rule patch
  0003 had to add to Zephyr's stack.
- Its clock operations are five functions: read the time, send a frame, step
  the phase, adjust the frequency, report the link speed. The board gives it
  the MAC's PTP clock.
- On this board it ran before only on a packet socket with no hardware
  stamps, so it never measured a link delay here.

Zephyr's gPTP is not made into a library. It is built on Zephyr's packet
buffers, interfaces and work queues, and it is a separate code base under
its own licence; ours needs only the stamps. This is also a step toward our
own 802.1AS stack. The board stays a slave only.

## Decisions

1. **gPTP runs in the control thread.** The loop passes it frames and their
   hardware stamps, and applies the phase and frequency changes it hands
   back. *Why:* the loop's wakes have no room to spare, and gPTP's work is
   not time-critical once its stamps come from hardware.
2. **The clock's rate is set once, then the servo works in its normal
   range.** At start the MAC's PTP clock addend is set from the first
   measured rate ratio; the servo then stays within its default 250 ppm.
   *Why:* this board's reference is 0.6 % to 0.7 % off (see
   [NUCLEO_H753ZI_CLOCK.md](NUCLEO_H753ZI_CLOCK.md)), far past the servo's
   limit, and raising the limit would weaken it for every other device.
3. **The tones entity is for the board only.** The small `nanoavb_entity`
   keeps Zephyr's stack and its QEMU build. *Why:* QEMU's board has a
   different Ethernet controller, and the small app is the comparison.
4. **The driver lives in this repository,** experimental and outside CI like
   the rest of it.

Linux talkers keep sending late packets for now; this work is about the
board.

## What changes in core and avb

- **core:** the stream port's driver back end stops calling Zephyr. It takes
  two small functions from its owner: send a frame, take a frame. Core then
  holds no Zephyr-only source for the port.
- **avb:** the `told` gPTP source stays; the facts now come from
  `GptpSlavePort`'s observer.
- **zephyr:** the driver, the loop, the queues, and `entity` shell commands
  for gPTP and the rings. The shell's `net` commands are gone from this app.

## Steps, each proven against the Pi

1. **The driver alone.** *Pass:* it takes every frame of a 10-minute Pi
   stream (about 4.8 million) with none lost and stamps 125 us apart
   (min, median and max reported); the Pi receives every frame of a test
   stream from the board in sequence; a pulled cable recovers.
2. **`GptpSlavePort` on the driver.** *Pass:* 10 minutes against the Pi with
   both ends asCapable in every reading; path delay beside Zephyr's 52 / 187
   / 283 ns; the board's time against the grandmaster's no worse than
   Zephyr's -957 / -4 / +998 us.
3. **The kit on the loop.** *Pass:* the checks of
   [TONES_ENTITY_NUCLEO_H753ZI.md](TONES_ENTITY_NUCLEO_H753ZI.md) again; the
   burst of 20,000 READ_DESCRIPTORs in 0.63 s leaves no gap in the stream,
   no late drop, and gPTP clean.
4. **300 connect cycles and a one-hour soak,** then the memory map and these
   notes brought up to date.
5. **A second AVB device,** with the Pi still connected.

The build on Zephyr's stack stays as the fallback and the comparison until
step 3 passes.

## What can stop it

- **The loop may not fit in a wake.** A packet wake is already 48 to 100 us
  against a 50 us timer. If the receive work pushes it further, packets go
  late.
- **The driver is ours to keep right:** errata, DMA recovery, PHY
  negotiation.
- **The control thread gets the CPU that is left.** At about 90 % busy,
  answers to a controller slow down. AECP response times are measured at
  step 3.
- **The gPTP wander** of about 0.6 ms may stay; its cause was never found.
  Step 2 shows whether our servo holds this board's clock better.
- **Zephyr's own interrupts** (the tick, the UART) still interrupt the media
  thread briefly.
