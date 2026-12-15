# Our own Ethernet driver and loop on the NUCLEO-H753ZI

## Summary

- **What this is.** We replaced Zephyr's networking with a small driver of
  our own. One real-time loop runs it, and nothing can make that loop wait.
  The reasons are in [OWN_ETHERNET_PLAN.md](OWN_ETHERNET_PLAN.md).
- **Result: the driver works.** For 10 minutes it sent and received 8,000
  frames a second each way with a Raspberry Pi 5. Not one frame was lost or
  out of order, and every one carried a hardware timestamp. It used 12 % of
  the CPU. It recovered from the link being dropped.
- **gPTP time sync works, but the board's poor clock limits it.** Our sync
  code locks to the Pi. But the board's clock drifts faster than the sync
  can follow inside its normal limits, so the board's time still wanders a
  few hundred microseconds. That is a hardware clock issue
  ([NUCLEO_H753ZI_CLOCK.md](NUCLEO_H753ZI_CLOCK.md)), not a driver issue.
- **Found along the way:** the Pi's own Ethernet driver stops sending for
  good if the link drops while it is streaming. Only taking its interface
  down and up again cures it.
- **Step 3, the tones entity on the loop: it runs, the burst no longer
  hurts, the clock still does.** With all four streams to and from the Pi
  for 10 minutes, the board received every frame (5.4 million audio, 0.34
  million clock), and the CPU was 71 % busy against 90 % on Zephyr's
  stack. A burst of 20,000 commands no longer breaks the stream. But the
  board dropped 141 of its own packets as late and the Pi saw 28 breaks in
  its audio input: the board's clock still wandered and gPTP stepped it
  about once a second.
- **With the board's clock corrected by its watch crystal**
  ([LSE_RATE_REFERENCE.md](LSE_RATE_REFERENCE.md)), the same 10-minute run
  dropped nothing, the Pi's inputs never broke, gPTP never stepped the
  clock, and a burst of commands left no gap in the stream.
- **300 connect cycles and an hour of all four streams on the crystal**
  ([TONES_ENTITY_OWN_LOOP_SOAK.md](TONES_ENTITY_OWN_LOOP_SOAK.md)): no
  failed connection, nothing left behind in memory or on the network, and
  over the hour no lost or late frame, no break at the Pi, no step, and
  the board within 17.4 us of the grandmaster.
- **Still to test:** the driver's recovery from a DMA bus error has never
  been triggered.
- **Footprint,** network parts only and so a rough comparison: about 130 KB
  of flash against 1 MB before, and about 106 KB of main RAM against 462 KB.

2026-12-13. Steps 1 and 2 of the plan to take the MAC away from Zephyr's
network stack (umbrella `docs/ZEPHYR_OWN_ETHERNET_PLAN_2026-12-13.md`). The
code is `examples/lib/h7_mac` (the driver), `examples/lib/own_loop` (the
loop, gPTP and the shell's `eth` commands) and `examples/apps/eth_loop` (the
bench's test streams and the Linux end of the bench).

## Why

The kit's tones entity on Zephyr's network stack streamed both ways with a
Raspberry Pi 5, but a burst of control traffic broke its streams: 20,000
READ_DESCRIPTOR commands in 0.63 s made gaps of up to 2.6 ms. Zephyr's
Ethernet driver thread and its receive thread are cooperative, so the media
thread waited behind them. Six patches to Zephyr 4.5.0 had already been
needed, one for a wrong receive timestamp in ST's HAL.

So Zephyr now only brings the board up and runs the threads, the timer and
the shell (`CONFIG_NETWORKING=n`). One loop owns the MAC and nothing it
could wait behind exists.

## The driver

- **No interrupts, one owner.** The loop calls everything on each 50 us
  wake. Nothing waits after `start()`: a full ring is a counted drop, an
  MDIO read is begun on one wake and collected on a later one, a clock
  adjustment the MAC is still applying is refused until it is done.
- **Memory.** 24 receive and 8 transmit descriptors (16 octets each) in the
  first 512 octets of SRAM3, which Zephyr's MPU set-up makes device memory.
  One 1,536-octet buffer per descriptor in SRAM1 (48 KB), which the app's
  devicetree overlay makes non-cacheable, so the DMA and the processor see
  the same octets with no cache maintenance.
- **Set-up** follows RM0433 Rev 9 chapter 58: software reset, MDIO clock
  range from the AHB clock, MAC at 100 Mb/s full duplex with pad and CRC
  stripped, MTL store and forward both ways, DMA with 16-octet descriptors
  back to back, the DMA started before the MAC (58.9.3). ST's HAL is not
  used: the registers are written from the CMSIS definitions.
- **The PTP clock** runs at 100 MHz nominal (10 ns steps) from the 240 MHz
  AHB clock by fine update, with ns roll-over, and stamps every received
  frame. A step is the MAC's add or subtract update (TSUPDT), a rate change
  its addend (TSADDREG).
- **Receive stamps** come from the context descriptor the DMA writes after a
  stamped frame, and only once the DMA has written it back and given it up
  (OWN clear, CTXT set). If the slot after a frame is still the DMA's, the
  frame waits for the next wake. ST's HAL took the slot while the DMA still
  owned it (bit 30 is IOC there), so a frame could carry a buffer address as
  its nanoseconds; every slot here is given back as soon as it is used, so
  none holds a context from the ring's last lap either.
- **The PHY latency**, 392 ns each way (`docs/GPTP_PHY_LATENCY.md`), is
  taken off receive stamps and added to send stamps in the driver, so every
  user of a stamp, gPTP included, has the time at the wire.
- **The link** is read every 100 ms: the status register twice (its link
  bit latches low), then the LAN8742A's speed register. A new speed or
  duplex is set with the MAC stopped; the link has just come up, so nothing
  is in flight.
- **Multicast** passes through the 64-bin hash (the top six bits of the
  bit-reversed CRC-32 of the address, as Zephyr's and Linux's DWMAC drivers
  compute it).

### The errata sheet (ES0392 Rev 16, section 2.26)

| Erratum | What it is | Here |
|---|---|---|
| 2.26.1, 2.26.3 | Tx DMA in operate-on-second-packet mode can halt on a queue flush, or not stop | OSP stays off |
| 2.26.2 | Rx DMA may not restart after a bus error | a fatal bus error resets the whole MAC and sets it up again, the PTP clock going on from the time it had; the reset is begun on one wake and finished on a later one |
| 2.26.5 | a Tx queue flush during a send blocks later sends | the driver never flushes the Tx queue |
| 2.26.6 | read-on-clear MAC interrupt status can miss an event | no MAC interrupt status is used |
| 2.26.7 | a context descriptor's stamp status can be wrong in Rx threshold mode | Rx store and forward |
| 2.26.8 | a context descriptor is written even when the stamp was dropped (TD) | a frame with TD has no stamp, and a context descriptor after it, or found alone later, is skipped and counted |
| 2.26.12 | Rx DMA may not restart after a bus error with Rx stamps on | as 2.26.2: a full reset |
| 2.26.13 | Tx DMA recovery with TSO | TSO is off; the full reset covers it |
| 2.26.16 | stamp interrupt status cleared by writes to other registers, with RCWE set | RCWE stays clear and no stamp interrupt is used |
| 2.26.18 | spurious Rx watchdog interrupt | the watchdog is not used |
| 2.26.4, .9, .10, .11, .14, .15, .17, .19, .20, .21, .22 | giant-packet status with dribble error, PMT power-down, half duplex, DMA arbitration weights, L3/L4 filters, MAC-generated packets, PPS, 10 Mb/s RMII, ARP offload, TSO | features not used; at 10 Mb/s (2.26.20) the link would drop frames, and the board always links at 100 |

Not done: the bus-error reset has never happened on the bench, so that
path is untested.

## The loop

On each wake, in this order: read the PTP clock; collect sent frames; take
at most 8 received frames; send the stream frame that is due; send frames
the control thread queued; apply a clock change the control thread asked
for; service the link and faults. The control thread's frames go one after
each stream frame while a stream ran in the last millisecond, so a stream
frame never has more than one other frame ahead of it in the MAC's one
transmit queue; with no stream, up to 4 a wake.

## Step 1: the driver alone, against the Pi

Board build: `APP_GPTP_STEER=0` (the PTP clock's rate set once from the
Pi's Syncs, then left free, so no step disturbs the stamps). Both test
streams ran together for 10 minutes. The Pi's end:
`tools/eth_loop_pi_test.c`.

| | Result |
|---|---|
| Pi to board, 8000 frames a second for 600 s | 4,800,000 sent, 4,800,000 received, 0 lost, 0 out of order, 0 without a stamp |
| Gap between the board's receive stamps | 61,530 / 125,000 to 125,250 / 185,960 ns over 4,799,999 gaps, mean 124,999 ns (the spread is the Pi sender's) |
| Board to Pi, one frame per 125 us of the board's clock | 4,800,000 sent, 4,800,000 received in sequence, 0 lost, every one stamped by the Pi's hardware |
| Gap between the Pi's receive stamps | 92,520 / 146,740 / 156,580 ns: a frame leaves at the first 50 us wake at or after its time, so the gaps alternate near 100 and 150 us |
| Board's frames, sent after their time (the wake) | 4 / 24,750 to 25,000 / 50,774 ns; none dropped late |
| Board's frames, on the wire after their time (send stamp) | 4,626 / 30,250 to 30,500 / 60,146 ns |
| Loop's work per wake | 1,214 / 4,000 to 4,250 / 11,689 ns over 12,901,656 wakes; no timer expiry missed |
| Processor busy | 12.2 % |
| Receive ring | at most 6 of 24 descriptors done at one wake (3 frames); never suspended; MTL missed and overflowed 0 |
| Transmit ring | at most 2 of 7 in flight; never full |

### A dropped link

The PHY powered down for 3 s from the board (`eth phy off`, `eth phy on`),
the stand-in for a pulled cable: both ends see the link go.

- **With the Pi idle:** the board counted the drop and the return, its
  receive and send went on, and the Pi's ptp4l was MASTER again 4 s after
  the link came back.
- **With the Pi sending 8000 frames a second:** the board recovered the
  same way. Its talker's frames were refused while the link was down
  (43,800 counted as ring full) and flowed again after. The Pi's own
  transmit stopped for good: its NIC sent nothing more, ptp4l timed out on
  every send stamp, and only `ip link set eth0 down` and `up` on the Pi
  started it again. The fault is in the Pi's macb driver: the board's
  side recovered.

## Step 2: gPTP on the driver

The control thread runs avb's `GptpSlavePort` with the MAC's stamps.

- **It answers Pdelay_Req from the start.** Until it does, the
  grandmaster's ptp4l does not count the link as asCapable and sends no
  Sync. So the port starts at once with its clock adjustments not applied.
- **The rate is measured once.** From the first two Sync anchors at least
  2 s apart the thread asks the loop to set the PTP clock's rate (the
  addend) and step it to the grandmaster's time. The board measured
  0.99354 to 0.99427, the clock 0.57 % to 0.65 % fast.
- **Then the port is made again**, its servo fresh, and steers the clock:
  each step and each rate change goes to the loop through a queue and is
  applied when the MAC is free.
- **Send stamps.** An event message's send stamp is waited for in the
  control thread, at most 5 ms, as `GptpClockOps` allows: the port fills a
  Pdelay_Resp_Follow_Up from it at once. The loop never waits. None was
  missed in either run below (1,464 and 1,477 waits).

Two 10-minute runs against the Pi, readings every 30 s on both ends, and
the board's clock against the grandmaster's measured on the Pi as the soak
report did (the board's Pdelay_Resp_Follow_Up time less the Pi's hardware
receive stamp of the Pdelay_Resp, once a second):

| | Servo limit 250 ppm (as planned) | Servo limit 2,000 ppm (experiment) | Zephyr's gPTP, soak report |
|---|---|---|---|
| Board asCapable and synchronized | 20 of 20 readings | 20 of 20 | 120 of 120 |
| Board path delay | 53 / 148.5 / 201 ns | 109 / 153 / 271 ns | 51 / 176 / 332 ns |
| Pi MASTER and asCapable | not read (pmc lacked `-t 1`) | 20 of 20 | 121 of 121 |
| Pi path delay | not read | 171 / 197 / 235 ns | 165 / 181 / 195 ns |
| Board against grandmaster | -1,057 / -155 / +288 us over 600 | -859 / -21 / +538 us over 600 | -957 / -4 / +998 us over 3,606 |
| 1 % and 99 % points | -806 and +150 us | -619 and +266 us | -596 and +592 us |
| Servo steps in 10 minutes | 754 | 542 | |

At 250 ppm the servo cannot follow the board's clock: it sits at its limit
while the clock wanders past it, the offset grows, and every second or so
the servo steps the clock. The pass line (no worse than Zephyr's) fails:
the low end, -1,057 us, is past Zephyr's -957 us, and the median is 155 us
off. At 2,000 ppm the spread is narrower than Zephyr's at both ends and the
median is 21 us off, but the servo still steps about once a second.

Neither is good enough for a media clock. The cause is the oscillator
(next section); a servo can only chase it.

## Step 3: the tones entity on the loop

The kit's tones entity, with the Pi's own model, runs on the loop with no
Zephyr networking (`examples/apps/tones_entity`): the loop's media step runs
the packet the media clock says is due and drains the inputs; the control
thread runs the entity's reactor and gPTP, its frames through core's owned
interface (STATUSBAR_RAWNET=owner). gPTP's servo is held to 2,000 ppm, a
bench setting for this board's RC clock.

First 10-minute run, all four streams (the Pi's AAF and CRF to the board,
the board's AAF and CRF to the Pi), readings every 30 s:

| | Result |
|---|---|
| Model | the Pi's controller validates 87 descriptors with 0 errors; model ID the Pi's |
| Board's inputs | AAF 5,422,546 frames and CRF 338,059, 0 sequence mismatches, 0 late, 0 early; one lock at the start; the loop's stream ring never full (0 drops, peak 3) |
| Board's outputs | 5,308,847 AAF and 329,838 CRF frames sent; 141 packets dropped for running 100 us or more after due; a packet ran 24 us after due at the median, 425 us at most |
| Pi's inputs | AAF: 28 interruptions, each a sequence gap; CRF: 4 |
| gPTP | board asCapable and synchronized in every reading, path delay 141 / 209 / 280 ns; Pi MASTER and asCapable in all 20, 79 / 127 / 233 ns; board against the servo's offsets -1,192 / -200 (mean) / +513 us |
| Processor | 71 % busy, against 89.9 % on Zephyr's stack |
| Loop's wakes | a wake with a media step: 24 / 48 / 118 us; 31 % of timer expiries missed (about 375,000 a minute) |
| Burst | 20,000 READ_DESCRIPTOR commands in 0.60 s: the Pi's capture of the board's AAF over 2.5 s showed one sequence gap, as the same capture with no burst did; gPTP clean. The board answered 1,190 of them: the rest found the control plane's queues full and were dropped. |
| AECP | 1,000 READ_DESCRIPTOR commands one at a time, streams running: round trip by the Pi's clock 365 / 669 / 1,450 us, 0 lost |

Whether the late drops follow the servo's steps was looked at once: over
216 s with all four streams the servo stepped the clock 281 times and no
packet was dropped late, nor did the Pi's input break. So most steps cost
nothing, and the drops come from fewer, larger events; this was not chased
further.

## What the board's clock does

The board's reference clock is the ST-LINK's internal RC oscillator
(`docs/NUCLEO_H753ZI_CLOCK.md`). With the rate set once from two Syncs
2 s apart and then left free, the board's time against the grandmaster's
over 8 s (64 Sync pairs) moved by 4.3 ms, at a rate that itself wandered
between about +160 and -1,170 ppm from one 125 ms interval to the next:
see `eth anchors` for the raw pairs. The stamps are not noisy; the offset
moves smoothly. This is the wander the soak report saw with Zephyr's own
gPTP, and it is the oscillator's.

## Memory

| | eth_loop | tones entity on Zephyr's stack |
|---|---:|---:|
| Flash | 132,356 B | 1,045,884 B |
| Main RAM | 105,600 B of 512 KB | 462,264 B of 512 KB |
| SRAM1 | 48 KB (frame buffers) | 0 |
| SRAM3 | 512 B used (descriptors); the linker reserves all 32 KB | 32 KB |

eth_loop's RAM includes 32 KB of heap (the gPTP port's tables) and about
44 KB of bench histograms. It has no entity, so this compares the network
parts only roughly.
