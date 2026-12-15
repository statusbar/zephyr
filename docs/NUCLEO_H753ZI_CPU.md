# Where the loop's time goes on the NUCLEO-H753ZI

## Summary

- **What this is.** Step 1 of the optimization plan (umbrella
  `docs/ZEPHYR_OPTIMIZATION_PLAN_2026-12-13.md`): the loop's time measured
  part by part with the Mac's streams in and ours out. Nothing has been
  made faster yet.
- **Today's build has 2 % to spare.** A wake that makes a packet takes
  51.8 µs, against the 50 µs timer. Of that, 46.4 µs is spent before the
  packet is sent: the media clock, the eight tones (16.7 µs alone), the
  AAF encode and the frame. Each received AAF frame takes 20.0 µs, and the
  Mac sends two streams, so 16,000 a second. CPU 97.9 %.
- **The mixer's build does not fit.** With the input mixer built in, the
  packet takes 54 µs at the least, 12.5 µs more, and each received frame
  takes 24.5 µs. The loop fell behind from the first minute. Wakes
  averaged 116 µs, packets went out late, and the watch crystal's captures
  were lost whenever a wake ran past 244 µs. gPTP then stepped the clock
  152 times in 10 minutes. The mixer's inputs never locked to the Mac's
  streams either, so most of the mixing was muted and the real worst case
  costs more again.
- **What costs most**, from a PC sampler, with the shares of all the
  board's time on today's build:
  - the tones' oscillator, 14.8 % (it stays as it is);
  - copies (memmove, memcpy), 10.3 %;
  - the AAF encode, called once per sample, 9.8 %;
  - the received audio delivered "as it is", 5.6 %;
  - the AAF decode, once per sample, 4.8 %;
  - 64-bit atomics through a lock, about 5 %;
  - 64-bit division, 2.4 %.
- **Decision needed:** which of the cheap wins below to make. To fit the
  mixer with room to spare, they must save about 25 µs in each 125 µs.

2026-12-13. Builds `bfix-probe` (today's tones entity) and `mix-pcs` (the
same with the input mixer, zephyr `ci/input-mix-integration`), with the
probes and the PC sampler of zephyr `6e7cd0b`, on the board on the Mac's
en17. 10 minutes each, readings every minute.

## How it was measured

- **Probes** (`examples/lib/own_loop/probe.hpp`, `eth probes`). Each is a
  histogram of cycle-counter (DWT CYCCNT) readings. The loop's probes
  record one wake in eight. Timing every wake overloaded a loop with 3 %
  to spare: the shell lost its output and the control thread starved. An
  empty probe costs 1 cycle. The packet is cut at the driver's send calls,
  the drain at the ring's takes.
- **PC sampler** (`examples/lib/own_loop/pc_sampler.cpp`, `eth pcs`).
  TIM5 interrupts 9,973 times a second and counts the interrupted thread's
  program counter in 32-octet buckets kept in DTCM. A bucket that holds
  the end of one function and the start of the next is credited to the
  first. Three such cases were found and moved by hand below.
- **The tones alone** (`entity bench`): the kit's oscillator bank, 8
  tones and 12 frames, timed on the shell's thread. The minimum is the
  uninterrupted figure.

## Today's build (`bfix-probe`)

| Part | Mean | Min / median / max | Per second | Share |
|---|---:|---|---:|---:|
| A whole wake | 52.5 µs | 6.3 / 56 / 114 µs | about 17,900 wakes | 95.3 % |
| A packet (8,000 a second) | 51.8 µs | 46.9 / 50 / 62.8 µs | 8,000 | 41.8 % |
| ... until the first send | 46.4 µs | 41.7 / 46 / 50.3 µs | | 37.4 % |
| ... the AAF frame's send | 2.4 µs | | 8,500 | 2.0 % |
| ... the CRF frame (1 packet in 16) | 5.9 µs | | 500 | 0.3 % |
| ... after the last send | 2.6 µs | | | 2.1 % |
| A received AAF frame | 20.0 µs | 16.9 / 19.5 / 27.0 µs | 16,000 | 31.3 % |
| Taking it from the ring | 1.35 µs | | 16,000 | 2.1 % |
| The loop's receive (ring put included) | 3.7 µs a wake | 0.4 / 4.0 / 17.9 µs | | 6.7 % |
| Send step, service, reclaim | 1.1, 0.9, 0.3 µs a wake | | | 4.2 % |
| Pdelay answer | 2.5 µs | 2.2 / 2.3 / 5.9 µs | 1 | 0.0 % |
| The tones alone, 12 frames | 16.7 µs (min) | | | |

CPU 97.9 %. No packet was late, no frame was lost, no step, and no
Pdelay abort at the Mac.

The PC sampler over one minute: the loop's thread 96.6 % of the samples,
idle 2.1 %, the control thread 1.3 %.

| Share of all time | Function |
|---:|---|
| 14.8 % | `ToneSet::generate` (the oscillator, double precision) |
| 9.8 % | `encode_aaf_sample` (7.9 %, and 1.9 % of a bucket it shares with the end of `open_tx`) |
| 6.8 % | `memmove` |
| 5.6 % | `ListenerStreams::deliver_aaf_as_it_is` |
| 4.8 % | `decode_aaf_sample` |
| 3.7 % | the loop's own code (`run`, the inlined steps) |
| 3.5 % | `memcpy` |
| 2.8 % | `TalkerStreams::serialize_aaf` |
| 2.6 % + 1.2 % + 0.5 % + 0.8 % | `__atomic_load_8`, `__atomic_fetch_add_8`, `__atomic_compare_exchange_8`, and the critical section they take |
| 1.9 % + 0.5 % | `__udivmoddi4`, `__aeabi_ldivmod` (64-bit division) |
| 1.7 % | `milan_stream_input_notified` |
| 1.2 % | `tally_stream_input_packet` |
| 1.2 % | `memset` |

## The mixer's build (`mix-pcs`)

| Part | Mean | Min / median / max |
|---|---:|---|
| A whole wake | 116.7 µs | 6.2 / 72 / 515 µs |
| A packet | 83.1 µs | 54.2 / 66 / 282 µs |
| ... until the first send | 76.2 µs | 54.2 / 58 / 271 µs |
| A received AAF frame | 24.5 µs | 20.6 / 24.5 / 31.1 µs |

From the first minute: 7,635 packets ran 100 µs or more late, the media
clock restarted 234,692 times, and 96,353 packets were dropped late. gPTP
stepped the clock 152 times in 10 minutes. The Mac aborted 2 Pdelay
exchanges. The cause is a loop over budget. Wakes past 244 µs lose the
watch crystal's captures (17 % lost, `eth lse`), the clock's correction
goes wrong, gPTP steps, and each step restarts the media clock, which
costs more again.

The mixer's own share of the time, from the sampler: the presentation
queue's read 2.7 %, the frames' copies (memcpy up from 3.5 % to 5.5 %),
`on_channel` 1.2 %, `index_for` 1.1 %, the buffer write 0.8 %, and the
64-bit and float conversions around them (`__floatdisf`, `lroundf`,
`__fixdfdi`).

**The mix did not lock to the Mac's streams.** Each input lost its lock
about 90 times in 12 minutes and was muted for 99.7 % of its packets. Its
frames fell from 13,087 frames late to 25,533 frames early against the
board's grid. The Mac's AAF presentation times do not sit on the board's
sample grid within the quarter-sample bound. So this run measured the
mixer's decode and queueing with the mixing itself mostly muted. Mixing
every packet costs more.

## The compiled code

- **`encode_aaf_sample`** is called once per sample: 96 calls a packet.
  Each call spills its span to the stack and switches on the format. For
  32-bit samples it converts the float to double, multiplies, rounds and
  clamps in double precision, then converts and byte-swaps. A loop over
  the whole packet with the format chosen once, and the M7's saturating
  float-to-integer conversion, would do the same work in a few
  instructions a sample.
- **`decode_aaf_sample`** is compact (a load, `rev`, a fixed-point
  `vcvt`), but it is called once per sample too, with its switch.
- **`ToneSet::generate`** (1,088 B) uses the FPU's double operations
  (`vmul.f64` and loads and stores of doubles). It is measured and not
  changed.
- **Copies:** `memmove` is called from the ring's put and take (each
  received frame is copied twice before the kit sees it), from
  `serve_aaf` (three calls), from `TalkerStreams::store_held` (every frame
  sent is also kept), and from `Mac::send` (into the send buffer).
- **64-bit atomics:** the listener's and the talker's stream counters,
  the talker's frame headers (`finish_aaf` reads four), and the media
  clock's last time are `std::atomic` of 64 bits. On this CPU each access
  takes a lock through libatomic.
- **64-bit division:** `tally_stream_input_packet`, `serve_crf`,
  `next_departure`, the CRF pairing, and the media hook.

## Cheap wins, ranked by expected saving

Each saving is per 125 µs packet period, from the shares above. None is
made; each needs its unit tests and a measurement.

| Rank | Change | Where | Saves (est.) |
|---:|---|---|---:|
| 1 | 48 kHz streams: half the samples per packet for tones, encode, decode and mix | a format choice for the controller | 20 to 25 µs |
| 2 | AAF encode over a whole packet, the format chosen once, float to int32 with the saturating convert | avtp | 9 to 11 µs |
| 3 | Copies: received frames read from the ring in place, not copied twice; frames kept by `store_held` only when needed; one copy into the send buffer | own_loop, kit | 5 to 8 µs |
| 4 | 64-bit atomics: 32-bit counters, or plain stores where one thread writes | kit | 4 to 6 µs |
| 5 | AAF decode over a whole frame, the format chosen once | avtp | 3 to 5 µs |
| 6 | `deliver_aaf_as_it_is`: find what it does for every frame and whether the routed decode repeats it | kit | up to 5 µs |
| 7 | 64-bit division on the per-packet path: multiply and shift, or 32-bit | kit | 2 to 3 µs |
| 8 | The mixer's per-frame conversions (64-bit and float) | kit (mixer) | 2 to 3 µs |
| 9 | `milan_stream_input_notified` per frame: check once per state change | atdecc | about 2 µs |
| 10 | Hot code into ITCM, the loop's stack and ring into DTCM | build | to be measured |

Ranks 2 to 9 together come to about 32 to 43 µs per period, enough for
the mixer with some room. Rank 1 is larger on its own, but it changes
the streams the board offers.
