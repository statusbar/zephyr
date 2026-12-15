# The board against a Mac's gPTP and AVB

## Summary

- **What was tested.** The board running the tones entity on our own loop
  (build tones-osc64), cabled straight to a Mac's AVB-enabled Ethernet
  port. Run B had the watch-crystal correction on, the build's default.
  Run A had it off from reset, leaving the board's clock on its RC, about
  0.7 % fast.
- **Why it matters.** The Mac is a common AVB end station and checks a
  peer's Pdelay answers more strictly than linuxptp does. If it rejects them,
  it never sends Sync, the board never gets time, and nothing streams.
- **With the correction on, the Mac accepts the board.** Its port went
  asCapable and sent Sync, and the board synced to it with no step. The Mac
  listed the board as an AVB audio device, 8 in and 8 out at 96 kHz, and
  connected streams both ways by itself (its acquire mode is on). Every
  stream locked with no error.
- **With the correction off, the Mac rejects every Pdelay answer:** 120 of
  120 in 2 minutes. It allows a peer's clock to run at most 200 ppm off,
  and the RC is 30 times worse. It sent no Sync, so the board never
  calibrated and nothing streamed. On this board the crystal correction (or
  a crystal clock) is what makes it work with the Mac.
- **One Pdelay in seven aborted even with the correction on, until fixed.**
  With streams running, the board answered Pdelay_Req 1 to 4 ms late
  through its control thread. The clock's rate moved during that time, and
  the Mac read the delay as negative. Now the loop answers at once, in
  13 / 38 / 101 us, with no clock change between the two stamps. Over the
  next 13 minutes the Mac aborted 0 of 783 exchanges.
- **The board stopped sending after its cable moved from the Pi to the
  Mac, until fixed.** The loop timed its "a stream ran in the last
  millisecond" rule by the PTP clock. The new grandmaster's time was years
  behind the Pi's, gPTP stepped the clock back, and the loop judged itself
  streaming for ever while sending no stream. So it let no control frame
  out. It now times this by the kernel's uptime. A bench step of a year
  with a link drop froze the old build and not the new one.
- **One hour with the Mac: the crystal scheme held up.** Over an hour with
  the Mac's streams both ways, the eight tones recorded on the Mac read
  their exact frequencies every second, at -20.000 dBFS. There was no phase
  jump, no level change and no dropout. The Mac aborted no Pdelay
  exchange (0 of 3,537) and stayed asCapable. The board took no gPTP
  step, lost no frame, and dropped no packet late. Its time stayed within
  -17.0 to +19.4 us of the grandmaster's by its servo, while its RC
  wandered by about 2,400 ppm. The Mac's audio clock followed the board's
  stream, not the Mac's own crystal.
- **Open.** With the Mac's two AAF streams into the board and its own two
  out, the processor is 95 to 97 % busy and a wake with a media step takes
  51 to 54 us at the median, over the 50 us period. After one link drop out of
  three, input 0 relocked about 150 times before it settled. While the
  link is down the talker keeps trying to send, and each try counts as a
  send drop.

2026-12-13. The Mac's port facing the board is `en17`. Its other port,
`en7`, had the bench's Raspberry Pi 5.

## How it was observed, without root on the Mac

- The Mac's gPTP port state comes from its I/O registry (`ioreg -l -w0 -r -c
  IOTimeSyncEthernetPort`): ASCapable, MeasuringPDelay, LinkPropagationDelay,
  counters per message kind, and the limits it applies (PDelayPPMLimit 200
  ppm, PropagationDelayLimit 1,000 ns, SyncPPMLimit 300 ppm).
- Its gPTP kernel log (`log stream --predicate 'sender == "IOgPTPPlugin"'`)
  gives t1 to t4 and the reason for each Pdelay exchange it aborts. It logs
  only the aborts.
- A capture on the port needs no root for a user in the `access_bpf`
  group. It shows the board's frames and the Mac's MRP and AVDECC frames.
  The Mac's own gPTP sends (Sync, Pdelay_Req) leave by a path the capture
  does not see.
- `system_profiler SPAudioDataType` lists the audio devices.
- The board's shell: `eth gptp`, `eth lse`, `entity streams`, `eth mac`.

## Run B: correction on

| | Result, about 4 minutes |
|---|---|
| Mac's port | ASCapable Yes, master; 1,718 Syncs sent; Pdelay 149 asked, 149 answered; link delay 275 to 306 ns (the board measured 160 to 207 ns) |
| Board | asCapable and synchronized to the Mac's clock; link delay 160 to 198 ns; servo offsets within 15 us; 0 steps; 3 of 559 send stamps missed |
| Audio device | "AVB Audio IO", AVB, 8 inputs and 8 outputs, 96 kHz |
| Streams | the Mac connected the board's AAF and CRF outputs and its own streams to the board's inputs 0, 1 and 2 without being asked; all locked, 0 sequence mismatches, 0 late or early |
| Pdelay exchanges the Mac aborted | 25 of about 165: "scaled pdelay_response_time > pdelay_exchange_time" |

The aborted exchanges had a turnaround (t3 - t2) of 1.0 / 2.3 / 4.2 ms over
25. The Mac scales the board's turnaround by its estimate of the board's
rate. The servo was moving the board's rate by tens of ppm (from -38 to
+91 ppm), and over a few milliseconds that is hundreds of nanoseconds. That
is more than the 160 to 300 ns path delay, so the result came out negative.

After the board was reset into this setting again, with the Pi now
grandmaster through the Mac, the Mac reconnected the board's outputs and
its inputs 0 and 1. Input 2, the clock stream, was not reconnected that
time. That was not looked into.

## Run A: correction off

The board was reset over SWD, and `eth feedforward off` was given 1.3 s
after start, before its first Sync. Over 2 minutes:

| | Result |
|---|---|
| Mac's port | ASCapable No, MeasuringPDelay No; 120 Pdelay answers received, 120 aborted; 0 Syncs sent |
| Mac's reason | "pdelay_response_time (116834) >= pdelay_ppm_limit (116636) [pdelay_exchange_time (116612)]": the board's turnaround, by its own clock, longer than the Mac's whole exchange plus 200 ppm |
| By how much | the board's turnaround exceeded the Mac's exchange by 299 to 6,066 ppm (mean 3,140) over 92 logged |
| Board | never calibrated (base rate 1.000000000); its own asCapable came and went; link delay 490 to 850 ns; its neighbor rate ratio pinned at its +250 ppm limit |
| Streams | none |

The turnaround here was 80 to 170 us. Nothing was streaming, so the control
thread answered at once. In run B the same answer waited behind five
streams.

## The Pi on the Mac's other port

At first the Mac aborted every Pdelay exchange with the Pi too, as
"This makes no sense": the Pi's turnaround read about 300 ns longer than the
Mac's whole exchange. That port never went asCapable, and the Mac listed no
Pi audio device. The Pi's ptp4l was running with a bench latency setting.
Once that was removed, the Mac's port to the Pi went asCapable at 235 ns,
and the Pi became the grandmaster for both ports through the Mac.

## The fix: Pdelay_Req answered on the loop

`examples/lib/own_loop/pdelay_answer.hpp`. The loop takes a Pdelay_Req as
it receives it and sends the Pdelay_Resp in the same wake. It sends the
Follow_Up as soon as reclaim gives the Resp's send stamp. The gPTP port on
the control thread no longer sees Pdelay_Req. From the Req's arrival until
that stamp the loop makes no change to the clock. A change that landed
after t2, before the loop took the Req, is taken out of the t3 it reports.
`eth pdelay` shows the answers and the turnarounds.

Run B again on this build (tones-pdelay), the Mac's streams running both
ways, readings each minute for 10 minutes after a first 45 s:

| | Before | After |
|---|---|---|
| Pdelay exchanges the Mac aborted | 25 of about 165 | 0 of 783 |
| The board's turnaround t3 - t2 | 1.0 / 2.3 / 4.2 ms (only the aborted ones are logged) | 13 / 38 / 101 us over 727 |
| The Mac's link delay | 262 to 306 ns | 211 to 213 ns |
| The board's link delay | 160 to 207 ns | 189 / 215 / 226 ns |
| Answers corrected for a clock change after t2 | | 4 of 770 |
| Mac's port | ASCapable Yes | ASCapable Yes in all 10 readings |

The Mac's link delay now agrees with the board's. The long turnaround had
been inflating the Mac's figure as well.

With the Mac's two AAF streams into the board and its own two out, the
processor was 95.4 % busy, and a wake with a media step took 51.3 us at
the median, just over the 50 us period. Nothing was dropped or late. This
is more load than with the Pi, which sends one AAF stream and one clock
stream.

## The transmit freeze after a change of link partner

Before this test, the board's cable moved from the Pi (1000BASE-T capable,
100 Mb/s with the board) to the Mac's port. The link came up, but the
board sent nothing more: transmitted frames stayed at 7,553,248, with no
ring-full and no error, and gPTP's sends refused climbed. The state was
saved before a reset. It also showed 28 gPTP steps and an offset of about
-8e17 ns.

The cause was in the loop, not the driver. While a stream ran in the last
millisecond, the loop lets one control frame out after each stream frame,
so a stream frame never waits behind more than one other. It judged "the
last millisecond" by the PTP clock. The Pi's time is TAI, about 1.8e18 ns.
The Mac was then its own grandmaster, with a time near 3.7e14 ns. gPTP
stepped the board's clock back by about 1.8e18 ns, the last stream frame
now lay far in the future, and the loop counted itself streaming for ever.
No stream was running to open the gate, so no control frame went out:
no Pdelay_Req, no ADP, no MSRP. A PHY power-down keeps the same
grandmaster and time, which is why it had recovered.

The loop now times this, and the Pdelay answer's 1 ms limit, by the
kernel's uptime. The PTP clock still times the media and the stamps.
`eth step <ns>` steps the clock for the bench. The fault was reproduced
with `eth step 31536000000000000` and `eth phy off` sent together while
streams ran, and `eth phy on` 5 s later. gPTP then stepped the clock back
a year:

| | Before the fix | After |
|---|---|---|
| Transmitted frames, 12 to 48 s after the link came back | 485,101 to 485,211: only the loop's Pdelay answers | 674,264 to 1,024,543 |
| gPTP sends refused | 2, then 12, 21, 30 | 2, unchanged |
| The board | asCapable no, not synchronized | asCapable and synchronized |
| Streams | none | the Mac connected them again; output 0 and input 0 running |

Three plain PHY power-down cycles on the fixed build each came back
asCapable, synchronized and streaming within 30 s.

## One hour with the Mac

The board on the fixed build (tones-bfix), its cable on the Mac's en17. The
Pi was on en7 and was grandmaster for both ports through the Mac. The Mac
connected its streams as it chose: the board's two outputs to the Mac, and
two AAF streams from the Mac to the board's inputs 0 and 1. Readings every
minute for 60 minutes from 18:00:31 PST
(`tools/tone_recorder/hour_run.sh`).

The audio was recorded and checked on the Mac by
`tools/tone_recorder/tonewatch`. That is a Swift program built with the
installed `swiftc`, using an AVAudioEngine tap on "AVB Audio IO": no
install, no root, and no permission was asked for. It analyses as it
streams. Each channel goes through a quadrature demodulator at its tone in
10 ms blocks, logging frequency and level each second. It flags a phase
step more than 0.02 rad from the running mean (a third of a sample), a
block more than 1 dB off, and a block below -60 dBFS.

A first attempt stopped after 7 minutes. Jeff switched the Mac's output
device at 17:50, the recorder's engine followed the default devices off
the board's, and no more audio came. Up to then it was clean. The
recorder now selects the board's device again after any such change and
logs it, and the run was started again.

### The audio on the Mac

| | One hour, 3,600 s |
|---|---|
| Frequency, each second, each channel | 1,000.000000 to 1,007.000000 Hz exactly, every second, against the Mac's sample count |
| Level | -20.000 dBFS on all 8 channels, every second |
| Phase jumps, level changes, dropouts | 0 on every channel |
| Recorder | 0 gaps in the tap's sample times; 1 restart, at 0 s, as the engine started |
| The Mac's device rate | nominal 96,000 Hz; actual, as the Mac reports it, 95,995.218 / 95,995.262 / 95,995.283 Hz; by the Mac's own clock 95,995.244 / 95,995.258 / 95,995.263 Hz, over 61 readings |

The tones are exact against the Mac's sample count, while that count runs
49.4 ppm slow against the Mac's own clock. So the Mac's audio device
follows the board's stream, whose samples follow gPTP time. It does not
follow the Mac's crystal. The 49 ppm is the Mac's crystal against the
grandmaster.

### gPTP with the Mac

| | One hour |
|---|---|
| Mac's port en17 | ASCapable and measuring Pdelay in all 60 readings; master |
| Pdelay | the Mac asked 3,537 times, all answered; 0 aborted (its kernel log); 0 raw delays over the limit; 0 lost responses over its allowance |
| The Mac's link delay | 195 / 198 / 201 ns over 60 readings |
| Syncs the Mac sent | 28,310 |
| Board | asCapable and synchronized in all 60, grandmaster the Pi; link delay 131 / 200 / 236 ns; neighbor rate ratio 0.999939 / 0.999951 / 0.999960 |
| Board's servo | -17.0 to +19.4 us over 28,310 Syncs; each minute's mean -23 / 0 / +16 ns; no step |
| Board's Pdelay answers | 3,536; turnaround 13 to 102 us, each minute's median 35 / 39 / 44 us; 24 corrected for a rate change after t2; none refused, unstamped or given up |
| Board's own Pdelay_Req | 24 send stamps came later than the 5 ms the control thread waits |
| The main clock by the crystal | +5,929 / +7,359 / +8,289 ppm |
| Pi | MASTER and asCapable in all 60; path delay 232 / 237 / 240 ns |

`avbdiagnose --no-enumeration` at the start, at 30 minutes and at the end
gave the same figures as `ioreg`, with the extremes since the port began.
Propagation delay was 198, 194 and 199 ns, within 193 to 207 ns. Raw delay
was 153 to 239 ns. Pdelay requests received rose 1,559, 3,397, 5,228, and
Syncs sent 12,433, 27,129, 41,763. Lost responses over the allowance, raw
delays over the limit and discards for not asCapable stayed at 0. Its
counts of 3 received and 2 sent frames discarded for an invalid timestamp
did not move in the hour; they date from before it. Neither tool shows the
Mac's neighbor rate ratio.

### The board's streams

| | One hour |
|---|---|
| Inputs 0 and 1, the Mac's AAF | 28,317,195 and 28,317,190 frames; no lock or unlock; 0 sequence mismatches, late or early |
| Outputs | AAF 28,317,192 and CRF 1,769,824 frames; 0 late drops; no packet 100 us or more after due; no media clock restart |
| Processor | 97.1 % busy (970.6 to 971.6 per 1,000) |
| A wake with a media step | median 54.0 us every minute; the minute's longest 106 / 110 / 122 us; 22.3 % of timer expiries missed |

### So

The 32 kHz crystal scheme held up with the Mac for the hour: no audio
fault on the Mac, no Pdelay abort, no step, and the board within 20 us of
the grandmaster. The margin is the processor. At 97 % with the media step
longer than the 50 us period, nothing was late in this hour, but there is
little room left.
