# CPU and memory wins on the NUCLEO-H753ZI, 2026-12-14

## Summary

- **What this is.** The cheap wins from `NUCLEO_H753ZI_CPU.md`, made one at
  a time overnight and each measured against the build before it, with a
  Pi 5 cabled straight to the board instead of the Mac.
- **The board now mixes with room to spare.** One Pi input, the board's
  eight tones out, both CRF streams and the mixer: the busy share went from
  878 to 780-800 per 1000 of the board's time, a received AAF frame from
  18.75 µs to 16.0-16.4 µs, a packet made from 46.0 µs to 41.1 µs. The
  output's 16 tones measure -20.00 dBFS each, the input stays locked,
  nothing is late. The night's first build ran at 934 by an earlier
  one-input script.
- **Two inputs mixed now run.** The Pi's stream into both mixer inputs,
  for 30 s: both locked, nothing late, early or dropped, the fill 40 to 46
  frames ahead, no clips. The board's output carries its own tones at
  -20.00 dBFS and the two inputs' sum at -13.98 dBFS (+6.02 dB, as it
  should). Earlier the same test collapsed the output to about 1,100 AAF
  frames a second. The room is tight: busy 944 per 1000, a packet 49.3 µs,
  a received frame 27.4 µs, a wake's work at most 128 µs. Ten minutes of
  it ran clean too (Test 2), with the wake timer often late.
- **What paid most**, in order: the audio queue's ring index (934 -> 876),
  the margin statistics made a build choice (842 -> 808), the cut watcher
  idle until armed (about 3 %), the input mix gathering in the pipe's slot
  (854 -> 842), and the int32 sample rounded in float arithmetic (packet
  46.0 -> 43.8 µs).
- **What did not pay.** 32-bit event counters: 807 against 808. The
  remaining 64-bit atomics are loads of 64-bit values (format words, gPTP
  time), not counters. Storing the tone bank's frame straight into place
  (no 32-byte clear and copy) did not show either; it is set aside.
- **Nothing allocates once started.** With the allocation guard set to
  panic, every shell report, connects, SETs and all streams for 30 s ran
  with no trip.
- **The program is a third smaller.** With no std::format, iostream or
  locale linked, flash went from 1,051,152 to 683,688 bytes and RAM from
  521,444 to 516,964. `entity memory` prints the room and the heap; the
  whole memory map is a build option (`APP_MEMORY_REPORT`), off.
- **Delay through the board:** a cut in the input shows in the output
  995,359 ns later, the same in 5 of 5 repeats: D = 48 frames (1 ms) less
  4,641 ns of grid phase.
- **The board now has one AAF stream each way.** With a Mac's stream mixed
  into its tones the processor is 74 % busy, against 96 % with two, and no
  packet goes out late ([below](#one-aaf-stream-each-way)).
- **Open:** the 64-bit divisions (next_departure, the listener's
  nominal step, the presentation queue), and std::filesystem (7.6 KB,
  the state directory).

## How it was measured

The Pi's eth0 is cabled to the board. The Pi runs the 48 kHz tones entity
from a scratch directory, its tones moved to 1500 + c Hz. One script
(`pi48/all-streams.sh`, in the bench scratch, not in the tree) connects:

- the Pi's AAF to the board's input 0, the Pi's CRF to the board's CRF
  input 2;
- the board's AAF and CRF to the Pi's inputs 0 and 2;

clears the board's probes, CPU share and PC sampler, waits 30 s, reads them,
captures 2 s of the board's AAF on the Pi with hardware stamps and measures
the two tones of each channel.

The busy share (`eth cpu`) counts every cycle the idle thread did not run.
It does not follow every saving: time freed in the media path partly shows
up as loop overhead, since the loop then polls more. The probe means
(`eth probes`: a packet made, a received frame) and the PC sampler's shares
follow the costs more closely, so each A/B below gives all three.

## The wins, one at a time

| Build | Change | Busy /1000 | Packet µs | RX frame µs |
|---|---|---|---|---|
| base | before tonight (earlier one-input script) | 934 | | |
| queue | audio queue ring index, 32-bit stamps (same script) | 876 | | |
| before-cvt | batch AAF codec, cut watcher | 878 | 46.0 | 18.75 |
| cvt | int32 rounded in float, `-fno-math-errno` | 879 | 43.8 | 18.4 |
| callers | cut watcher idle until armed | 852-856 | 41.2-41.9 | 18.3-18.5 |
| inplace | input mix gathers in the pipe's slot | 842 | | 18.0 |
| margin | `STATUSBAR_STREAM_MARGIN=counts` | 808 | 42.3 | 16.4 |
| c32 | `STATUSBAR_COUNTER_BITS=32` | 807 | 41.7 | 16.7 |
| nofmt2 | no std::format; the loop's histograms' least and most 32-bit | 780 | 41.1 | 16.0 |
| guard | the allocation guard set to panic; reports in a reserved buffer | 800 | 41.1 | 16.4 |

Between two runs of the same build the busy share moves by about 20 per
1000; the probe means move by less than 0.5 µs.

## Where the copies were

The PC sampler's callers mode (`eth pcs callers <from> <to>`) counts the
stacked return address of a sample whose PC is inside a leaf function, so
it names who calls memcpy and memmove. Before the input mix gathered in
place:

- memmove: the input mix's channel write 35 %, its mix 20 %, the stream
  port's ring 14 %, the MAC's send 13 %, the driver's RX 12 %;
- memcpy: the input mix's take 34 %, the listener's RX frame 18 %, the input
  mix's publish 16 %, the tone set 15 %, the talker's send 15 %.

The pipe's claim and commit (core `2989b00`) let the input mix write each
channel straight into the slot it will publish, which removed a 512-byte
clear and a 520-byte copy in and out per packet.

## The program's size

| | c32 | nofmt2 |
|---|---|---|
| FLASH | 1,051,152 | 683,688 |
| RAM | 521,444 | 516,964 |
| float to_chars | 132,551 | 3,422 |
| locale | 89,719 | 1,642 |
| std::string | 63,250 | 24,794 |
| iostream | 34,890 | 0 |
| std::format | 25,322 | 0 |
| filesystem | 7,669 | 7,589 |

What linked them, and what changed:

- the memory map's text (`format_memory_map`): behind `APP_MEMORY_REPORT`;
- the listener's timing print and margin CSV: empty under
  `STATUSBAR_STREAM_MARGIN=counts`, which keeps nothing for them to print;
- `mvu_version_to_dotted` and `entity_state_dir_name`: integer `to_chars`
  and a hex loop in place of std::format. One std::format call anywhere
  links the floating point and locale formatters, since its arguments are
  type-erased.

std::filesystem stays, for the state directory's functions, which the kit
calls even when its state directory is empty. A `STATUSBAR_STATE_STORE=none`
form of `avb_entity_state_dir.hpp` would drop it.

## Two inputs mixed

`INPUTS="0 1" all-streams.sh 30`, on the build with every change above
(zephyr `d9502cb` and `272e0ab`, the guard set to panic):

| | |
|---|---|
| busy share | 944 per 1000 |
| packet made, mean | 49.3 µs |
| received frame, mean | 27.4 µs |
| a wake's work, most | 128 µs |
| inputs | both locked; late 0, too early 0, dropped 0 |
| fill | 40 to 46 frames ahead of the read (D = 48) |
| board's output | its tones -20.00 dBFS, the inputs' sum -13.98 dBFS |
| allocation guard | armed, no trip |

The received frame costs 27.4 µs against 16.0 µs with one input. The
Pi sends one stream, bound to both inputs, so each frame is decoded and
gathered twice; that is the likely cause, not yet profiled.

### Ten minutes (Test 2)

The same, for 600 s:

| | |
|---|---|
| busy share | 942 per 1000 |
| packet made | mean 57.4 µs, most 68.8 µs |
| received frame | mean 28.1 µs, most 32.3 µs |
| inputs | locked throughout (no lock lost); late 0, too early 0, dropped 0 |
| fill | 34 to 46 frames ahead |
| board's output | no TX drops, no late drops; tones -20.00 and -13.98 dBFS |
| gPTP | no clock steps, no send stamp missed |
| allocation guard | armed, no trip |

The loop's 50 µs wake timer ran late on 3.87 million of 13.6 million
wakes: a wake that makes a packet takes 58 µs on average, more than the
timer's period. The 125 µs packet cadence holds, since no packet went out
late, but nothing is left for a third input or a busier control thread.

## One AAF stream each way

Two inputs left the board 4 % of its time. Its default model is now avb's
`audio-tones-aaf-48k-mac`: one AAF stream and one CRF stream each way. The
two-input model stays as a build option, for a stress test.

Measured against a Mac cabled to the board, the bench shell built in. The
Mac's clock followed the board's AAF stream, the board's input was locked
and mixed, and no CRF arrived. The two-input figures are from the same
setup earlier the same day, with both of the Mac's streams in and no CRF. Their
wake times come from a build that also recorded the CRF input's stamps,
which read 960 per 1000.

| | Two AAF in | One AAF in |
|---|---:|---:|
| busy share | 957 per 1000 | 736 per 1000 |
| a wake's work, mean | 53 µs | 33 µs |
| a wake's work, most | 116 µs | 89 µs |
| packets late | 0 | 0 |
| the entity's room, used | 212,528 B | 183,472 B |
| main RAM | 333,124 B | 300,356 B |
| flash | 571,972 B | 570,956 B |

With one input a packet's work began 25 µs after it was due on average, and
51 µs at most. That run was 35 s.

Bursts of 500, 1,000 and 2,000 control frames, three of each, were sent at
the board while it streamed. No packet was dropped late, no received stream
frame was lost, and the latest packet still began 51 µs after it was due.
The Mac logged no fault. The two-input build lost up to 1,300 received
frames in the same test, and its latest packet began about 137 µs after it
was due.

Then it ran for an hour with the Mac, read every five minutes:

| | One hour |
|---|---|
| busy share | 736 to 737 per 1000 in all 12 readings |
| packets made | 28,309,732; none late, the latest begun 52 µs after it was due |
| a wake's work | mean 33 µs, most 92 µs |
| received AAF frames | 8,000 a second; none lost, late or out of sequence |
| the input | locked throughout, nothing muted |
| gPTP | no clock step, no send stamp missed |
| memory | the heap as it was at start; no pool block held at the end |
| allocation guard | armed, no trip |
| the Mac's log | no fault |

**Open:** each time the Mac connects, about 1,050 of its first AAF frames
are counted out of sequence and too early. Then the counts stop and the
stream is clean. The cause is not known.
