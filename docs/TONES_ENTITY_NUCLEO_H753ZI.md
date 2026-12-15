# The kit's tones entity on the NUCLEO-H753ZI: what we found

## Summary

- **What was tested.** The same AVB audio device that runs on the
  Raspberry Pi 5 (eight test tones, the same model) was moved onto this
  small board, still on Zephyr's own networking. It was then tested against
  a Pi.
- **Result: mostly working.** A controller sees the board and the Pi as the
  same kind of device. Audio flows both ways, connections start and stop on
  command, and the tones arrive at the right pitch and level.
- **Problems found and fixed:**
  - large buffers on the stack crashed the board;
  - ST's Ethernet library sometimes gave a wrong timestamp, which broke time
    sync;
  - receiving and sending through Zephyr's networking was too slow and made
    the audio thread wait.
- **The problem that changed the plan.** A burst of controller traffic made
  the audio stall for up to 2.6 ms. Zephyr's network threads cannot be
  interrupted, even by the audio thread. Rather than give up the audio
  thread's priority, we chose to replace Zephyr's networking with our own
  small driver ([OWN_ETHERNET_PLAN.md](OWN_ETHERNET_PLAN.md)).
- **Cost.** The board's CPU was 90 % busy with four streams, and its
  512 KB of main RAM was 462 KB full.

Bench work of 2026-12-12 and 2026-12-13. The `tones_entity` app runs avb's
`AvbEntityTones` on the board: the entity kit with its eight tones, serving
the same compiled `audio-tones-aaf` model as the Raspberry Pi 5's tones
entity. It was tested against a Pi 5 on a direct cable, with the Pi's
controller and its hardware-timestamped captures as the measuring side.

This note records each problem we hit, what caused it, what we changed, and
why we chose that change. The plan that follows from it is
[OWN_ETHERNET_PLAN.md](OWN_ETHERNET_PLAN.md).

The app needs core and avb changes that are not yet in their main branches.
Like everything in this repository it is experimental and has no CI.

## What was decided before the port

- **Port the kit, unchanged model.** The kit is known to work on Linux, and
  the aim is equivalence with the Pi's tones entity: same model, same model
  ID, same answers. A host test runs the Pi's audio entity and the board's
  tones entity on test ports with the same blob and compares every answer.
- **The board is always a gPTP slave.** It has no ADC or DAC; received audio
  is counted and discarded.
- **Size everything from the model at creation.** The kit allocates once, in
  `create()`, from what the blob declares, and never after. The blob stays in
  flash and is read in place. This took the tones entity's memory from
  1.36 MB to about 300 KB on a 64-bit host, and to 201,968 bytes on the board.
- **Platform choices name a capability, never an OS.** The board picks the
  driver Ethernet port, Zephyr's interface address, gPTP facts told by its
  owner, and no state store.
- **Floating point on.** Audio samples are `float` and the clock recovery
  uses `double`, so `CONFIG_FPU` and `CONFIG_FP_HARDABI` are on, which turns
  on FPU sharing between threads.

## Results against the Pi

| # | Check | Result |
|---|---|---|
| 1 | The Pi's controller reads the board's whole model | Pass: 87 descriptors, 0 errors; 85 byte-identical to the Pi's blob, the other two differ only in run-time fields |
| 2 | gPTP for 10 minutes | Pass: slave and asCapable in 21 of 21 readings; path delay 66 / 163 / 256 ns |
| 3 | Controls | Pass: IDENTIFY and 24 tone controls read the same; bad values refused |
| 4 | The board's AAF output to the Pi | Pass after two fixes (below): no lost, late or early frame; tones 1000 to 1007 Hz within 0.007 Hz at -20.00 dBFS |
| 5 | Media lock, 10 minutes | Pass from minute 2: no unlock, gap, late or early frame at either end |
| 6 | The board's CRF to the Pi | The stream passes (500 a second, 2 ms steps) and the Pi follows it as clock source; a recovered rate cannot show while the board's media clock runs at the rate of gPTP |
| 7 | The Pi's AAF and CRF into the board | Pass after the fixes below |
| — | A burst of 20,000 control commands in 0.63 s | Fail: 18 gaps in the board's stream, the longest 2.6 ms, 385 packets dropped late |
| 8 | 300 connect cycles and a 1-hour soak | Not reached |

Path delays and times are min / median / max.

## Findings

### Frames built on the stack

The first ACMP connect halted the board. The talker built each frame in an
8 KB array on the media thread's stack, and the AAF encoder cleared a 64 KB
scratch array on the stack for every packet. On the board that overwrote the
gPTP thread and the kernel.

*Change:* frames are built in a buffer sized from the model, and the AAF
encoder and decoder use buffers their caller holds. *Why:* the kit sizes its
memory from the model at creation, and these arrays had slipped past that
rule. Linux gains too: a 64 KB clear per packet is gone.

### A spin lock on one core

The kit's spin lock around sends deadlocked the single core when two threads
sent. *Change:* the driver port's sends hold a lock of their own.

### Tagged frames never reached the stream inputs

Zephyr without VLAN support delivers a tagged frame under ethertype 0x8100,
so a socket bound to 0x22F0 never sees a stream frame. With VLAN support on,
the frames move to a VLAN interface the socket is not bound to. *Change:*
the driver port receives on 0x8100.

### The wrong path delay

With the Pi's stream coming in, the board's gPTP lost its grandmaster: path
delay 137,713,558 ns, then asCapable false. The wrong value was t4, the
board's receive timestamp on the Pi's Pdelay_Resp. Its nanoseconds were
always .805569904 or .805572960, which are 0x30040570 and 0x30041160:
receive buffer addresses in SRAM3.

*Cause:* ST's H7 Ethernet library (`HAL_ETH_ReadData`) takes the ring slot
after a timestamped frame as that frame's context descriptor if bit 30 is
set, without checking that the DMA has given the slot back. In a slot the
DMA still owns, bit 30 is "interrupt on completion", which the driver sets
on every slot. So a frame read before the DMA wrote its context descriptor
took a buffer address as its timestamp. A slot not yet rebuilt could also
hold a context descriptor from the previous lap of the ring: a stale stamp.

The full receive pool was not the cause: the failing run had no failed
allocation and no drop.

*Changes,* as patch files in `patches/zephyr-4.5.0`:

- 0002: the library takes a slot as the context descriptor only when the DMA
  has written it back and was given it since the last read.
- 0003: Zephyr's gPTP counts a Sync, Pdelay_Req or Pdelay_Resp without a
  receive stamp as lost, instead of computing with an invalid stamp. avb's
  own gPTP port already did this.
- 0004: the receive ring size option covers the H7, whose library
  configuration fixed it at 4. It is now 12; its peak was 11 with the stream
  in.
- 0005: the Ethernet area and its MPU regions cover all of SRAM3. A 12-slot
  ring had pushed the transmit buffers out of the 16 KB uncached window, and
  the board sent corrupt gPTP frames even with no stream running.

*Why fix it there:* the H7 MAC stamps every frame in hardware. A delay in
reading a frame cannot change its stamp, so a wrong stamp is a defect to
find, never a reason to change thread priorities. With the fixes, gPTP held
a path delay of 172 ns with the stream coming in.

ST's errata sheet ES0392 lists more context descriptor and timestamp errata
(2.26.7, 2.26.8, 2.26.16) and two receive DMA recovery errata (2.26.2,
2.26.12) that an Ethernet driver for this part must handle.

### The packet period belongs to the media clock

The app still used the first talker's 125 us grid of gPTP time. A packet's
period is the media clock's: a packet is due when the clock domain's media
clock has advanced one packet's samples (12 at 96 kHz). Its timestamp and
launch time come from the media clock's mapping to gPTP. The 50 us timer
is only an opportunity to send.

*Change:* avb's `next_packet_due()`, and the media thread runs a packet
when it says so. *Why:* today the board's media clock runs at the rate of
gPTP, so the two grids match. They part as soon as the clock domain follows
a CRF input. A unit test covers rates 0.1 % fast and 0.1 % slow.

The tones are made once per packet, always, whether or not an output is
streaming.

### Receiving 8,000 frames a second through the stack

With the stamps fixed, the board took only about 5,600 of the Pi's 8,000
frames a second. The receive pools were full whatever their size: all 48
packets sat between the driver and the socket, because Zephyr's stack passed
frames on more slowly than they arrived.

*Change:* a Zephyr packet-filter rule in the driver's thread copies each
tagged stream frame, with its hardware stamp, into the stream port's
16-frame ring and drops it from the stack. Everything else goes through the
stack as before. Over 10 minutes the ring peaked at 10 of 16 and 5,218,370
frames went through it with no drop. *Why:* the send side already went
around the stack; the receive side now matches it.

### The media thread waited inside the driver's send

Each send waited on a semaphore until the frame had left the MAC, about
45 us, and could wait for a free transmit slot. A real-time thread must
never wait. *Change,* patch 0006: a send puts the frame in the ring and
returns; the transmit-complete interrupt frees the slot and passes on
gPTP's transmit stamps. A stream frame with no free slot is dropped and
counted. A send now costs about 8.6 us, 11.5 us at most.

### Best-effort traffic on one transmit queue

The H753's MAC has one transmit queue and one DMA channel, and no
credit-based shaper. Every gPTP, control, IP and shell frame shares the
queue with the stream frames. At 100 Mb/s a 1,522-byte frame takes about
123 us on the wire, almost a whole class A interval, so a burst of them
delays stream frames.

*Change,* patch 0006: a gate in the driver. While a stream runs (a stream
frame left in the last millisecond), any other frame waits in its own thread
for the next stream frame and goes in the gap behind it, one per stream
frame. With no stream it passes at once. gPTP goes through the gate: its
frames are small and stamped by hardware, so a short hold costs no
accuracy.

### Late packets are dropped

A packet found 100 us or more after it was due is built and not sent. Its
sequence number is spent, it is counted, and the media clock moves on. Only
the board does this; Linux talkers keep their behaviour.

### Speed

At `-Os` one packet out (about 40 us of the kit's work) plus one frame in
(about 20 us) overran the 50 us wake, and the media thread fell behind. The
board builds at `-O2`; flash grew from 848 KB to about 1 MB of 2 MB. With
four streams the CPU is 89.9 % busy, and a wake with a packet takes 48 to
100 us (median about 70 us). The kit's work per packet is a candidate for
tuning.

### The burst

20,000 READ_DESCRIPTOR commands in 0.63 s from the Pi's controller made 18
gaps in the board's stream, the longest 2.6 ms, and 385 late drops. gPTP
stayed clean. The board has no IPv4, so a ping flood could not be the test.

*Cause:* Zephyr's Ethernet driver thread and its network receive thread are
cooperative. Zephyr never preempts a cooperative thread, not even for the
top-priority media thread, so in a flood they run frame after frame and the
media thread waits.

*Decision:* we did not make those threads preemptive. The media thread stays
the only real-time owner of the board, and the Ethernet work moves into it.
Zephyr brings the hardware up, our own driver has no interrupts and never
waits, and the media thread's loop does all the Ethernet work. The order of
that loop is the best-effort limit. gPTP becomes avb's `GptpSlavePort`,
given the MAC's hardware stamps. See
[OWN_ETHERNET_PLAN.md](OWN_ETHERNET_PLAN.md).

## Memory on the board

| | Bytes |
|---|---:|
| The entity's room (`entity memory`) | 201,968 of 229,376 |
| Main RAM (AXI SRAM) | 462,264 of 524,288 |
| SRAM3 (Ethernet rings and buffers) | 32,768 of 32,768 |
| Flash | 1,045,884 of 2,097,152 |

From the build's map, Zephyr's networking takes about 99 KB of flash and
about 79 KB of RAM, 28 KB of that the driver's DMA buffers.

## Patches

| Patch | What |
|---|---|
| 0001 | bench: a wider rate ratio window in gPTP and PHY latency options for the STM32 driver |
| 0002 | ST's H7 library: a receive stamp only from a context descriptor the DMA has written |
| 0003 | gPTP: an event message without a receive stamp is lost |
| 0004 | the H7 receive ring size from Kconfig |
| 0005 | the H7 Ethernet area and its MPU regions are all of SRAM3 |
| 0006 | the STM32 send never waits for a stream frame; the best-effort gate |

Patches 0002 to 0006 serve the build on Zephyr's network stack. The plan
replaces that stack on this board; they stay for the `nanoavb_entity` app
and as a record of the defects.
