# The talker on the NUCLEO-H753ZI: one hour of AAF, every frame checked

## Summary

- **What was tested.** Can this small board send a professional audio
  stream (AVB, 8,000 packets a second) without losing any? One hour, to a
  Raspberry Pi 5 that checked every packet.
- **Result: yes.** 28,827,657 packets sent and every one received, in order
  and on time. The board used about 16 % of its CPU.
- **The weak point.** The board's network time wandered about 0.6 ms either
  side of the Pi's. When this was written the cause was unknown. It has
  since been traced to the board's clock source: see the summary of
  [NUCLEO_H753ZI_CLOCK.md](NUCLEO_H753ZI_CLOCK.md).
- **What it did not test.** This was a bare stream, started by hand. No
  controller connected it, nothing played the audio, and no network switch
  was in the path.

Run on 2026-12-12. The `nanoavb_entity` example sent its AAF stream for an
hour to a Raspberry Pi 5 over one metre of cable, with Zephyr 4.5.0's gPTP as
a slave of the Pi's ptp4l. The board counted every launch time and the Pi
checked every frame.

The hour was clean: the board sent 28,827,657 frames and the Pi received
28,827,657, each one in sequence and each timestamp 125,000 ns after the one
before. No launch was dropped. One thing is not good enough yet: the board's
gPTP time wanders about 0.6 ms either side of the grandmaster's, and the
stream's timestamps carry that error.

This is a preliminary test. It shows that the board can put a valid stream on
the wire at the full rate and keep it up. No listener took the stream, ACMP
did not start it and no Talker Advertise was declared for it.

## What ran

- The app: `examples/apps/nanoavb_entity` with `gptp-zephyr.conf`,
  `nucleo-h753zi-latency.conf` and `bench-shell.conf`, on Zephyr 4.5.0 with
  the bench patch in `patches/zephyr-4.5.0`. "The talker's stream" in
  [examples/README.md](../examples/README.md) says how the talker is built.
- The stream: AAF, 96 kHz, 32-bit integer samples, 8 channels, 12 samples in
  each AVTPDU, VLAN 2 at priority 3, a 426-octet frame before the FCS, 8000
  a second of gPTP time. Eight sine tones, 1000 Hz to 1007 Hz at -20 dBFS,
  from an integer table. The destination is the address the entity holds by
  MAAP.
- Timestamps: `avtp_timestamp` is the launch time plus 2 ms, with tv set.
  Launch times are on a 125 us grid of gPTP time.
- Departures: a kernel timer gives an opportunity to transmit every 50 us of
  the board's system clock. At each one the talker reads gPTP time from the
  MAC's PTP clock. A packet leaves at the first opportunity at or after its
  launch time, and is dropped and counted if it is found 100 us or more
  late. That limit leaves about 50 us for an opportunity that comes late.
- The link: 100BASE-TX, the board's port straight to the Pi's. Both ends
  corrected 392 ns of PHY latency in each direction (see
  [GPTP_PHY_LATENCY.md](GPTP_PHY_LATENCY.md)).
- The board's clock: its reference is an RC oscillator (see
  [NUCLEO_H753ZI_CLOCK.md](NUCLEO_H753ZI_CLOCK.md)). During this run it was
  about 0.56 % fast, so the 50 us timer period was 49.72 us of gPTP time.

## How it was measured

Every figure below is given with what it was measured against. Durations the
board reports are in its own clock, which was 0.56 % fast.

- **The board** kept counters on the transmit path, which does not log or
  allocate: launch times, packets sent, packets dropped for lateness, send
  errors, opportunities, opportunities the thread was not awake for, and the
  lateness of each sent packet (gPTP time at the opportunity less the launch
  time) as a minimum, a mean, a maximum and a histogram in 5 us bins. The
  shell command `talker stats` prints the counters and clears them. It was
  read once a minute for the hour and the 61 readings were summed.
- **The Pi** ran a small checker on a raw socket filtered on the board's
  address. It kept running statistics only and stored no frames: the count,
  every sequence step that was not 1, every timestamp step that was not
  125,000 ns, the time between arrivals, and `avtp_timestamp` less the
  arrival time. Arrival times are the Pi's hardware receive timestamps, in
  the grandmaster's own time. The socket's drop counter was read at the end.
- **The checker was proven first.** In a one-minute run before the hour it
  counted 626,016 frames, and the board had sent 626,016.
- **gPTP** was read every 30 s on both ends: the board's role, its asCapable
  flag and its path delay from `net gptp 1`, and the Pi's from ptp4l.
- **The board's clock against the grandmaster** came from the Pdelay
  exchange the two ends run once a second: the transmit timestamp the board
  puts in its Pdelay_Resp_Follow_Up, less the Pi's hardware receive
  timestamp of that response. It includes the cable and the PHYs, a few
  hundred nanoseconds, which does not matter beside what it found.

## The board, summed over the hour

| | |
|---|---|
| Launch times | 28,827,657 |
| Sent | 28,827,657 |
| Dropped for lateness | 0 |
| Send errors | 0 |
| Opportunities | 72,473,773 |
| Opportunities the thread was not awake for | 116 (0 to 5 a minute) |
| Lateness of a sent packet, min / mean / max | 13 ns / 24.8 us / 76.2 us |
| Filling a frame, min / mean / max | 5.9 / 6.2 / 11.4 us |
| The send call, min / mean / max | 44.5 / 45.2 / 106.4 us |
| CPU busy | 16.1 % in the first minute, 16.4 % in every later one |

- Lateness is even from 0 to 50 us, about 2.9 million packets in each 5 us
  bin, and its median falls in the 20 to 25 us bin. That is what a timer
  that is not in step with the launch grid gives.
- 28,561 packets (0.099 %) were 50 us or more late: 27,193 in the 50 to
  55 us bin, then 803, 424, 115, 21 and 5. None was 80 us late, against the
  limit of 100 us.
- No minute stands out. The worst lateness in a one-minute window was
  62.2 / 68.7 / 76.2 us (the least, the median and the greatest of 60
  windows).
- The send call's mean of 45 us includes the frame's time on the wire, about
  35 us, during which the talker's thread sleeps. A send that runs past the
  next opportunity costs nothing, as no packet is due at that one.
- With the stream stopped the same build is 2 % busy.
- The board did not reset: its uptime ran through the hour, and the 727 ADP
  advertisements the Pi saw carry `available_index` 400 to 1126 in steps of
  one, each naming the Pi as grandmaster.

## The Pi, every frame

| | |
|---|---|
| Frames | 28,827,657 |
| Sequence steps that were not 1 | 0 |
| Timestamp steps that were not 125,000 ns | 0 |
| Frames the socket dropped | 0 |
| Rate, by the grandmaster's clock | 8000.0008 frames a second |
| Frames in a full minute, least / median / most | 479,967 / 479,976 / 479,983 |
| Time between arrivals, min / max | 52.4 us / 180.8 us |
| `avtp_timestamp` less arrival, min / median / max | 0.898 / 1.95 / 3.008 ms |

- Time between arrivals: 48.54 % of the gaps are two opportunities (95 to
  105 us) and 51.34 % are three (145 to 155 us), as a 125 us interval on a
  49.72 us timer gives. The other 0.12 % lie between 50 and 181 us.
- `avtp_timestamp` less arrival would sit near 1.95 ms with a steady clock
  on the board: the 2 ms offset less the wait for an opportunity and the
  frame's time on the wire. Its 1 % and 99 % points are 1.36 and 2.55 ms.
  The spread is the board's clock, below.

## gPTP through the hour

| | State | Path delay, min / median / max |
|---|---|---|
| Board | SLAVE and asCapable in 120 of 120 readings | 51 / 176 / 332 ns |
| Pi | MASTER and asCapable in 121 of 121 readings | 165 / 181 / 195 ns |

No reading was under 10 ns and neither end changed state. The board's
readings are single unfiltered exchanges; ptp4l's are filtered.

## The board's clock against the grandmaster

3,606 readings, one a second.

| | |
|---|---|
| Offset, min / median / max | -957 / -4 / +998 us |
| Offset, 1 % and 99 % points | -596 and +592 us |
| Change from one second to the next, median / max | 156 / 939 us |
| Mean over each ten minutes | within 4 us of zero |

The board's gPTP time stays centred on the grandmaster's and wanders about
it, by 0.6 ms either side with excursions to 1 ms. It moves a sixth of a
millisecond from one second to the next. The stream does not cause it: a
one-minute measurement with the stream stopped showed the same.

The cause is not established. The likely one is the reference clock: a clock
0.56 % fast gains 700 us in the 125 ms between two Sync messages unless the
servo holds its rate closely, and how closely Zephyr 4.5.0's servo holds it
was not measured. A reference within the 100 ppm that IEEE 802.1AS asks for
would gain 12.5 us in the same time.

For a listener this matters more than anything else on this page. A listener
that recovers its media clock from these timestamps is asked to follow a
clock that moves 156 us a second.

## Before this run

- With an opportunity every 100 us and a limit of 100 us, 0.02 % to 0.03 %
  of launches were dropped in runs of 69 s, 189 s and 307 s. The board's
  clock made the period 99.3 us of gPTP time, so a launch that fell just
  after an opportunity was found a period later, at the edge of the limit.
  The 50 us period under the same limit dropped none in 309 s and none in
  this hour, for one percentage point more of the CPU.
- Two captures of 100,000 frames on the Pi, taken on the 100 us build,
  decoded to the eight tones: each channel within 0.00002 Hz of its
  frequency by the stream's own sample clock, at -20.000 dBFS. They also
  showed the VLAN tag, VLAN 2 at priority 3.

## Not verified

- The VLAN tag and the samples in this run. The Pi's driver takes the tag
  off before the socket sees the frame, and the checker did not decode
  audio. Both were verified on the captures above.
- The cause of the clock's wander.
- A listener. Nothing received the stream as audio, and nothing recovered a
  media clock from it.
- ACMP, MSRP, and a bridge between the two ends. On a direct cable the
  frames flow whether or not a reservation exists.
- The tu bit, which this talker never sets.
- The checker and the scripts that read the board are not in this
  repository.
