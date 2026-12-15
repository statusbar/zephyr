# The tones entity on our own loop: connect cycles and a one-hour soak

## Summary

- **What was tested.** The board running the kit's tones entity on our own
  Ethernet loop, its clock corrected by the watch crystal. First a Pi made
  and broke all four stream connections 300 times. Then all four streams
  ran for an hour with a reading every minute.
- **Why it matters.** A unit at a show is connected and disconnected many
  times and then left running. Each connection must work, leave nothing
  behind, and the audio must hold its timing for hours.
- **Connect cycles: no failure in 300.** Every ACMP command was answered
  with success, in 0.4 ms at the median and 23 ms at most. The board's
  streams reached the Pi within 0.2 s and stopped within 19 ms of the
  disconnect. Afterwards the entity's memory was the same to the byte,
  every counter of starts matched its stops, and nothing was left declared
  on the network.
- **One-hour soak: nothing lost.** The board received 28.3 million audio and
  1.77 million clock frames and sent as many, with no sequence error, no
  late frame and no drop. The Pi's inputs never broke. The servo never
  stepped. The board's time stayed within 17.4 us of the grandmaster's
  (99 % within 9 us). The tones read the same at the end as at the start,
  to 0.1 mHz and 0.01 dB.
- **The tones in double precision: exact, but dearer.** With the tones'
  oscillator in double precision (avb `9191af80`), each tone reads its
  nominal frequency to within 0.024 mHz. In single precision they read
  up to 7 mHz off. Nothing was lost in 10 minutes, but the loop's audio
  step takes 11.5 us longer at the median (56.8 us against 45.3 us) and the
  processor is 80.2 % busy against 72.6 %.
- **Open.** Three small counts were not traced: the outputs started 607
  times in 609 cycles, 4 of about 14,000 gPTP send stamps came too late to
  use, and the Pi's FRAMES_RX counter grows by about 2 a second while 8,000
  frames arrive. None touched the audio.

2026-12-13. The board runs the tones entity on our own Ethernet loop with
the watch crystal correcting its clock (build tones-lse, servo limit
250 ppm; see [OWN_ETHERNET_DRIVER.md](OWN_ETHERNET_DRIVER.md) and
[LSE_RATE_REFERENCE.md](LSE_RATE_REFERENCE.md)). The Pi 5 at the other end
is the grandmaster and runs the Pi's own tones entity. A controller on the
Pi makes and breaks the connections.

## Connect and disconnect, 300 times

A script on the Pi acts as a controller with its own ID. Each cycle:

- sends CONNECT_RX for the four streams: the board's AAF and CRF (outputs
  0 and 1) to the Pi's inputs 0 and 2, and the Pi's outputs 0 and 1 to the
  board's inputs 0 and 2;
- watches the wire at the Pi until both of the board's streams arrive;
- reads the board's FRAMES_RX for inputs 0 and 2 with GET_COUNTERS every
  100 ms until both count up, which shows the Pi's streams arriving at the
  board (the Pi's own sends do not pass its packet taps);
- sends DISCONNECT_RX for the four, then waits for 300 ms with no frame of
  the board's on the wire, and for the board's inputs to stop counting.

Every ACMP answer is checked for its status, and every wait gives up after
8 s and counts a failure.

| | 300 cycles |
|---|---|
| Failures | none |
| CONNECT_RX, controller's command to the listener's answer | 0.2 / 0.4 / 22.7 ms over 1,200 |
| DISCONNECT_RX | 0.3 / 0.7 / 12.8 ms over 1,200 |
| The board's two streams arriving at the Pi, from the end of the connects | 0.5 / 159.7 / 201.4 ms over 300 |
| The board's inputs counting, from the first connect | 305 / 568 / 1,043 ms over 300 |
| The board's streams gone from the wire, from the first disconnect | 2.6 / 5.7 / 18.6 ms over 300 |
| The board's inputs still, from the first disconnect | 305 / 339 / 466 ms over 300 |

The two "inputs" times are upper bounds: they are read by polling, after
the wire watch, and the stop watch cannot finish before its 300 ms of
quiet.

A first run of 300 used a fixed check, the board's inputs counting 0.3 s
after the board's streams arrived. It reported 81 and 80 "not counting":
the Pi's talker had not started yet. Every ACMP command in that run also
succeeded and the board's streams came and went every cycle. With the
trial cycles, the board went through 609 cycles in all.

### What is left behind

Taken before the first cycle and after the last, with nothing connected:

| | Before | After |
|---|---|---|
| Entity room | 178,800 of 229,376 bytes taken, 0 given back | the same |
| Heap | 43,532 allocated, 70,972 free, 89,700 at most | the same |
| Memory map (`entity memory`, 113 lines) | | identical, line for line |
| Outputs 0 and 1 | started 1, stopped 1 | started 608, stopped 608 |
| Inputs 0 and 2 | locked 1, unlocked 1 | locked 610, unlocked 610 |
| Inputs: sequence mismatch, reset, late, early | 0 | 0 |
| Stream port | 0 send drops, 0 late drops | the same |
| Driver | rx errors 0, ring peak 16 of 16; tx ring-full 0, peak 5 | the same |
| gPTP send stamps | 3,181 waited, 0 missed | 5,569 waited, 1 missed |
| MSRP and MVRP on the wire (13 s at the Pi) | Domain only | Domain only |
| ACMP, board | GET_TX_STATE 0 connections on both outputs; GET_RX_STATE not connected on all three inputs | the same |
| ACMP, Pi | GET_TX_STATE 0 connections; inputs 0 and 2 not connected, input 1 bound to another talker on the bench and left alone | the same |
| Pi's counters, inputs 0 and 2 | locked 0 | locked 1, unlocked 1, interrupted 0, sequence mismatch 0 |

The Pi's counters seem to restart with each connection, so they show only
the last cycle. Its FRAMES_RX does not count every frame (see the soak).

Two counts do not add up; see "What was not traced" below.

## One hour, all four streams

The same four connections, made once, then a reading every minute for 60
minutes: the board's shell (`entity streams`, `entity media`, `eth gptp`,
`eth offsets`, `eth lse`, `eth cpu`, `eth wake`), the Pi's counters for
its inputs 0 and 2 (GET_COUNTERS), and the Pi's own gPTP port. The board's
figures other than its frame counters restart at each reading, so each
one covers a minute; the per-minute values below are min / median / max
over the 59 minutes after the first reading.

| | One hour |
|---|---|
| Board's inputs | AAF 28,318,787 and CRF 1,769,924 frames in the 59 minutes between the first and last readings, about 480,000 and 30,000 a minute; 0 sequence mismatches, late or early; no lock or unlock in the hour |
| Board's outputs | AAF 28,317,344 and CRF 1,769,834 frames; 0 send drops, 0 late drops, no packet 100 us or more after due |
| A packet's run after due | median 24.5 us every minute; the minute's longest 50.7 / 53.7 / 64.1 us |
| The loop's stream ring | 0 frames dropped |
| Pi's inputs 0 and 2 | in all 60 readings: locked once, never unlocked, 0 interruptions, 0 sequence mismatches, 0 late, 0 early |
| gPTP, board | asCapable and synchronized in all 60 readings; path delay 85 / 166 / 241 ns; no step; 4 of 13,918 send stamps missed since boot, 3 of them in the hour |
| gPTP, Pi | MASTER and asCapable in all 60; path delay 133 / 166 / 202 ns |
| The servo's offsets | 28,308 Syncs: -16.0 to +17.1 us over the hour; each minute's mean -19 / 0 / +16 ns |
| The board's time against the grandmaster's | -17.4 / -0.5 / +14.9 us over 3,599 readings (one a second); 1 % -9.0 us, 99 % +8.0 us |
| The main clock against the crystal | +5,598 / +6,463 / +7,317 ppm over 60 readings; the largest change between 10 ms windows in each minute 678 / 772 / 998 ppm; no crystal capture lost |
| Processor | 72.6 % busy every minute (725.8 to 726.7 per 1,000) |
| The loop's wakes | about 1.2 million a minute; 33.1 % of timer expiries missed (32.9 to 33.5); a wake with a media step 45.3 us at the median, the minute's longest 107 / 111 / 121 us |

The board's time against the grandmaster's is measured at the Pi: the time
in the board's Pdelay_Resp_Follow_Up less the Pi's hardware receive stamp
of the Pdelay_Resp, once a second, with the path delay left in (about
0.17 us).

The main clock is the board's RC oscillator. It wandered by 1,700 ppm over
the hour and by up to 1,000 ppm in 10 ms, and the crystal's correction
kept all of that away from gPTP.

### The tones, at the start and at the end

20,000 frames of the board's AAF stream (2.5 s), captured at the Pi with
hardware stamps 20 s after the streams were connected and again after the
last reading. Each of the 8
channels was demodulated at its tone in 0.1 s blocks: the slope of the
phase gives the frequency, the magnitude the level.

| Channel | Start | End | Level, start and end |
|---|---|---|---|
| 0 | 999.9957 Hz | 999.9957 Hz | -20.00 dBFS |
| 1 | 1,000.9978 | 1,000.9978 | -20.00 |
| 2 | 1,001.9988 | 1,001.9989 | -20.00 |
| 3 | 1,002.9989 | 1,002.9989 | -20.00 |
| 4 | 1,003.9980 | 1,003.9980 | -20.00 |
| 5 | 1,004.9960 | 1,004.9960 | -20.00 |
| 6 | 1,005.9931 | 1,005.9931 | -20.00 |
| 7 | 1,007.0030 | 1,007.0030 | -20.00 |

These are the frequencies in the stream's own samples, and so, since every
frame's AVTP time is exactly 125,000 ns after the one before, also in gPTP
time. Each channel's small offset from a whole hertz is the same at both
ends, so it is the generator's own and not drift. By the Pi's receive
stamps the sample rate was 0.04 ppm low at the start and 1.3 ppm high at
the end. Over 2.5 s that is a few microseconds of the board's time against
the grandmaster's, which the table above shows it has.

Neither capture had a sequence gap. The frames arrived 1,807 us before
their AVTP time at the median in both (1,841 us and 1,767 us at the
extremes), and never more than 178 us apart.

A first trial capture, before the hour, missed one frame a millisecond after
it began. Decoded across the gap, the stream looked 49 ppm slow. The
decoder now takes the longest run with no gap.

### Memory at the end

`entity memory` after the hour: room 178,800 of 229,376 bytes taken, 0 given
back; heap 43,532 bytes allocated and 70,972 free. Both are the same as
before the connect cycles. The heap's high-water mark rose from 89,700 to
89,780 bytes. The rest of the map, 113 lines by part, did not change.

## The tones' oscillator in double precision

The same four streams for 10 minutes on build tones-osc64. That is the
same as the soak's build, except that the tones' oscillator runs in double
precision (avb `9191af80`) and feed-forward can be switched from the shell
(it stayed on). The Cortex-M7's FPU does double precision in hardware
(`-mfpu=fpv5-d16`, hard float ABI). Single precision is the soak's first
10 minutes.

| | Double | Single |
|---|---|---|
| Tones in the stream's samples, start and end | 1,000.000000 to 1,007.000000 Hz, each within 0.024 mHz of nominal | 999.9957 to 1,007.0030 Hz, from -6.9 to +3.0 mHz off |
| Levels | -20.000 to -20.013 dBFS | -20.00 to -20.01 dBFS |
| A wake with a media step | median 56.8 us in every minute; the minute's longest 115 / 119 / 126 us | 45.3 us; 107 / 113 / 121 us |
| Processor | 80.2 % busy (801.8 to 802.4 per 1,000) | 72.6 % |
| Timer expiries missed | 37.8 % of wakes | 33.1 % |
| A packet's run after due | median 24.5 us; the minute's longest 59 / 60 / 64 us | 24.5 us; 52 / 54 / 55 us |
| Board's inputs and outputs | AAF 4,319,139 and CRF 269,946 frames in, as many out, in 9 minutes; 0 sequence mismatches, late, early, send or late drops | the same, all 0 |
| Pi's inputs 0 and 2 | in all 10 readings: locked once, 0 interruptions, 0 sequence mismatches | the same |
| gPTP | asCapable and synchronized in all 10; path delay 141 / 171 / 202 ns; servo offsets -14.9 to +15.7 us over 4,317 Syncs; no step | -16.0 to +17.1 us; no step |
| `entity memory` | room 178,992 bytes taken: the oscillator bank 512 B in place of 320 B | 178,800 |

Neither capture had a sequence gap. The frames arrived 1,795 us before
their AVTP time at the median, about 12 us later than in single precision,
which matches the longer media step. The heap is unchanged, 43,532 bytes
allocated.

The tones are now exact. In single precision each channel's offset was the
same at the start and the end, so it came from the float coefficient and
was not drift.

The cost is the open point. Each media step now makes 96 samples (8 tones,
12 frames) in about 11.5 us more, some 57 processor cycles more per sample.
The step's median, 56.8 us, is now longer than the loop's 50 us period. No
packet ran late, but the margin to the 100 us late limit shrank from 45 us
to 36 us. Whether the time is in the double arithmetic itself or in moving
eight doubles a sample through memory was not looked at.

The board's time against the grandmaster was not taken at the Pi for this
run: the measuring tool had been removed from the Pi's `/tmp`. The servo's
offsets above stand in for it.

## What was not traced

- **Outputs started 607 times in 609 cycles.** The inputs locked 609 times.
  Starts and stops match on both outputs, and the 300 counted cycles of the
  second run all saw the board's streams come and go. The two missing
  starts may be in the seven trial cycles, which had looser checks.
- **Four late gPTP send stamps** since boot, three of them in the hour. The
  control thread waits 5 ms for a send stamp. A missed stamp costs one
  Pdelay or Sync exchange.
- **The Pi's FRAMES_RX.** It grew from 875 to 7,955 over the hour while
  the board sent the Pi 28 million frames. Its other counters behaved as
  expected. This is the Pi's own entity and was not looked at.

## How it was run

The bench scripts are in the session's working folder, not in this tree:
`acmp_cycles.py` (the Pi's controller and its watches), `acmp_state.py`
(GET_TX_STATE and GET_RX_STATE), `snapshot.sh` (before and after),
`soak.sh` (the hour), `soak_minutes.py` and `aaf_tones.py` (the analysis).
The Pi was left as found: its three listener bindings to the other talker
on the bench put back, its receive filter on PTP event frames, nothing left
in `/tmp`.
