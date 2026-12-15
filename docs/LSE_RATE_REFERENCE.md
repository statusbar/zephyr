# The watch crystal as the board's rate reference

## Summary

- **What was tested.** The NUCLEO-H753ZI's main clock is a cheap RC
  oscillator. It runs about 0.6 % fast and its rate wanders by about
  0.25 % within seconds ([NUCLEO_H753ZI_CLOCK.md](NUCLEO_H753ZI_CLOCK.md)).
  The board also has a 32.768 kHz watch crystal. We measured the main clock
  against that crystal, all the time, and corrected the network clock by
  what we measured.
- **Why it matters.** gPTP, the network time protocol, could not follow the
  RC's wander. The board's time strayed up to 1 ms from the grandmaster's,
  and it stepped its clock about once a second, which broke audio.
- **What we found.** Over 10 minutes the crystal and gPTP saw the same
  wander of the main clock to within 4 ppm in every 125 ms, and to within
  1 ppm in every second. The crystal itself was steady: 50 ppm fast, all
  the time. So the crystal can take the RC's wander out locally, and gPTP
  is left to trim the crystal's small, steady offset.
- **What it did.** With the correction on and gPTP's servo at its normal
  250 ppm limit, the board's time stayed within 11.5 us of the
  grandmaster's over 10 minutes (median 0.8 us), against up to 1 ms
  before. The servo never stepped the clock after it locked.
- **How it applies elsewhere.** Any design with a poor main clock and a
  32 kHz watch crystal can do the same: a timer captures its counter at
  crystal edges, and core's `realtime::RateReference` turns the captures
  into the main clock's rate. No wiring is needed on the STM32H7.
- **With the audio entity too.** The tones entity on the board, sending and
  receiving all four streams with the Pi for 10 minutes on this correction,
  dropped no packet and the Pi's inputs never broke. Without it, the same
  run dropped 141 packets and the Pi's audio input broke 28 times. Over a
  later hour it lost nothing, the servo never stepped, and the board's
  time stayed within 17.4 us of the grandmaster's while the RC wandered by
  1,700 ppm ([TONES_ENTITY_OWN_LOOP_SOAK.md](TONES_ENTITY_OWN_LOOP_SOAK.md)).
- **Open.** Nothing for the clock. A board with a proper main crystal does
  not need any of this, and should have one if it is meant for use.

2026-12-13.

## How it works

- **The crystal.** The board's X2, 32.768 kHz, started by Zephyr's clock
  control from the app's devicetree (`clk_lse` enabled). It started at the
  lowest drive level (LSEDRV 0), which ST's AN2867 advises trying first,
  and stayed running; no other level was needed.
- **The capture, with no wiring and no interrupt**
  (`examples/lib/lse_capture`). TIM16's input TI1 can be the LSE itself
  (TIM16_TISEL TI1SEL = 0010, RM0433 41.6.18). The counter runs free at the
  timer clock, 240 MHz here, and channel 1 captures it at every 8th rising
  edge of the crystal (input prescaler 8): every 244 us, about 58,600
  ticks, inside the 16-bit counter's wrap even with the RC 1 % off. The
  loop reads the capture on each 50 us wake. A capture overwritten before
  it was read sets the overcapture flag (CC1OF) and is reported as lost.
- **The estimator** (core `statusbar/realtime/realtime_rate_reference.hpp`,
  commit db4ecf8). It is told each capture and reads no clock or register.
  The ratio of counter ticks to crystal cycles, against what the nominal
  frequencies make it, is the main clock's rate as the crystal sees it. A
  lost capture starts afresh; an interval more than 5 % from nominal is
  taken as a glitch. Counts are integers throughout, divided once. Unit
  tests on synthetic captures cover wander, a lost capture, the counter's
  wrap and a glitch, and catch three mutants.
- **The correction** (`examples/lib/own_loop/lse.cpp`). Every 10 ms the loop
  takes the main clock's rate over the last 10 ms and sets the PTP clock's
  addend to gPTP's commanded rate divided by it. gPTP's servo then steers a
  clock that already runs at the crystal's rate.

## Measured: the crystal against gPTP

10 minutes, the board a gPTP slave of the Pi 5, the correction off, the
servo at the 2,000 ppm bench setting. For each interval between two Syncs
the loop recorded the crystal's counts when it took the Sync, so both rates
cover the same interval. (a) is the main clock's rate by the crystal, (b)
by gPTP against the grandmaster (the PTP clock's advance, less any step,
over the grandmaster's, over the addend's rate), and (c) their difference,
(1 + a) / (1 + b) - 1, which is minus the crystal's own offset.

| Interval | (a) by the crystal | (b) by gPTP | (c) difference |
|---|---|---|---|
| 125 ms (4,930) | 4,524 / 5,850 / 7,103 ppm | 4,573 / 5,900 / 7,154 ppm | -53.9 / -50.0 / -45.4 ppm |
| 1 s (615) | 5,050 / 5,848 / 6,808 ppm | 5,100 / 5,898 / 6,859 ppm | -50.9 / -50.0 / -49.3 ppm |

How fast the main clock's rate moves, by the crystal: between one 1 ms
window and the next, 0 / 196 / 1,254 ppm (585,425 pairs); between 10 ms
windows, 0 / 134 / 928 ppm (58,541). The capture's own resolution is about
4 ppm in 1 ms and 0.4 ppm in 10 ms, so this is the RC's own jitter. Applying
the last 10 ms's rate to the next 10 ms leaves an error of about 1 to 2 us
of time per window, which gPTP's servo takes out. One capture in 2,384,426
was lost.

## Measured: the correction on, gPTP's pass line

10 minutes, the correction on, the servo at its normal 250 ppm, readings
every 30 s on both ends, and the board's clock against the grandmaster's
measured on the Pi the soak report's way (the board's Pdelay_Resp send time
less the Pi's hardware receive stamp of it, once a second).

| | With the crystal | Before, servo at 2,000 ppm | Zephyr's gPTP |
|---|---|---|---|
| Board asCapable and synchronized | 20 of 20 | 20 of 20 | 120 of 120 |
| Board path delay | 136 / 196 / 241 ns | 109 / 153 / 271 ns | 51 / 176 / 332 ns |
| Pi MASTER and asCapable | 20 of 20, 178 / 188 / 195 ns | 20 of 20, 171 / 197 / 235 ns | 121 of 121 |
| Board against grandmaster | -9.9 / -0.8 / +11.5 us over 600 | -859 / -21 / +538 us | -957 / -4 / +998 us |
| 1 % and 99 % points | -7.8 and +7.3 us | -619 and +266 us | -596 and +592 us |
| Servo's offsets | -16.3 / 0.0 (mean) / +15.4 us over 5,392 | | |
| Servo steps after lock | 0 | 542 in 10 minutes | |

The rate the servo settled on was 0.99994878 of nominal, the crystal's 51
ppm, and it then moved only a few ppm (-4.1 ppm at the end).

## For other designs

The method needs three things, and most microcontroller boards have them:

1. a 32.768 kHz watch crystal, usually fitted for a real-time clock;
2. a timer that can capture its counter at the crystal's edges, through an
   internal connection or a pin;
3. a clock to correct whose rate the software sets: here the Ethernet
   MAC's PTP clock, through its addend. A software clock scaled by the
   measured rate works the same way.

The estimator is core library code with no platform in it. The board's part
is the crystal's start-up and the timer's set-up, about 100 lines here.
Choose the capture prescaler so that an interval fits the counter's wrap
with room for the main clock's worst error, and read the capture at least
once an interval.

A watch crystal's tolerance is about 20 ppm when its load is right; ours was
50 ppm fast, which gPTP trims. It changes slowly with temperature, which
gPTP follows. What the crystal cannot fix is jitter faster than its
measurement window; here that was 1 to 2 us of time per 10 ms window, well
inside what audio needs.

The board's monotonic clock (Zephyr's cycle counter, on the same RC) is not
corrected: nothing on the loop times against it.

## The tones entity on the correction

The kit's tones entity on the loop (`examples/apps/tones_entity`), with the
Pi's model and all four streams for 10 minutes, readings every 30 s. Before
is the same run with no correction and the servo at 2,000 ppm
(OWN_ETHERNET_DRIVER.md, step 3).

| | With the crystal | Before |
|---|---|---|
| Board's inputs | AAF 4,922,804, CRF 305,983 frames; 0 sequence mismatches, late or early; one lock, no unlock | AAF 5,422,546, CRF 338,059; the same |
| Board's outputs | 4,882,715 AAF, 303,648 CRF; 0 dropped late; a packet ran 24 us after due at the median, 51 us at most | 141 dropped late; up to 425 us after due |
| Pi's inputs | AAF and CRF: one lock each, 0 interruptions | AAF 28 interruptions, CRF 4 |
| gPTP | board asCapable 20 of 20, 126 / 174 / 221 ns; Pi MASTER and asCapable 20 of 20, 140 / 166 / 198 ns; servo offsets -18.4 / 0 (mean) / +14.8 us; no step | servo offsets -1,192 / -200 (mean) / +513 us; about a step a second |
| Processor | 72.6 % | 71 % |
| A wake with a media step | 25.9 / 45.3 / 113.1 us; 33 % of timer expiries missed | 24.1 / 48.3 / 118.4 us; 31 % |
| Burst: 20,000 READ_DESCRIPTOR in 0.68 s | the Pi's capture of the board's AAF over 2.5 s: no sequence gap, the longest gap 188 us, as with no burst (177 us); no packet late; gPTP clean | one sequence gap in each capture, with and without the burst |
| Board's AAF at the Pi, arrival less AVTP time | -1,842 / -1,806 / -1,769 us | -2,424 / -1,855 / -1,605 us |
| AECP, 1,000 READ_DESCRIPTOR one at a time | 416 / 643 / 1,391 us, 0 lost | 365 / 669 / 1,450 us |

During the burst the loop dropped 14,440 control frames for want of room in
its queue to the control thread, and the board answered 1,237 of the 20,000
commands. gPTP's frames have a queue of their own and were not affected. One
validation of the model from the Pi, right after the streams were
disconnected, reported 4 errors; the next, minutes later, reported none. That
was not chased.
