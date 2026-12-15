# Memory on the NUCLEO-H753ZI: program, stacks, static and heap

## Summary

- **Where it stands.** The tones entity, with one 8 channel AAF stream and
  one CRF stream each way at 48 kHz, takes 525 KB of flash and 293 KB of
  main RAM. That is 25 % and 56 % of the chip's. With the bench shell it is
  571 KB and 301 KB.
- **Before the memory work** the bench build took 1,052 KB of flash and
  522 KB of main RAM, which was 99.5 % full.
- **What made the difference:** std::format, iostreams and locales no
  longer linked; a 48 kHz model with one AAF input; a malloc arena sized
  from its measured peak; and control frames that travel in pool blocks in
  SRAM1, in place of queues of whole frames in main RAM.
- **Nothing allocates once the entity runs.** A guard panics if anything
  does, so the heap's peak is its size at start: 25,576 B.
- **Still idle:** ITCM (64 KB), SRAM2 (128 KB), SRAM4 (64 KB) and most of
  DTCM (128 KB).

The first section has today's figures. The rest is the account made on
2026-12-13, before the changes, kept for its method and its proposals.

## Today, 2026-12-15

From the linker's map and `entity memory`, with the default model
(`audio-tones-aaf-48k-mac`).

| Region | Size | Plain build | With `bench.conf` |
|---|---:|---:|---:|
| Flash | 2 MB | 524,644 B (25 %) | 571,036 B (27 %) |
| Main RAM (AXI SRAM) | 512 KB | 293,828 B (56 %) | 300,868 B (57 %) |
| DTCM | 128 KB | 7,488 B | 7,488 B |
| SRAM1 | 128 KB | 56,064 B | 56,064 B |
| SRAM3 | 32 KB | all reserved | all reserved |
| ITCM, SRAM2, SRAM4 | 64, 128, 64 KB | 0 | 0 |

SRAM1 holds the MAC's receive buffers (36,864 B) and the blocks the control
frames travel in (19,200 B). Zephyr's linker section reserves all of SRAM3;
our driver keeps its descriptors (512 B) and send buffers (12,288 B) there.

What is in main RAM, bench build:

| Bytes | What | Sized by |
|---:|---|---|
| 196,608 | the entity's room | `APP_ENTITY_ROOM_BYTES`; 183,472 used |
| 32,768 | the malloc arena | `prj.conf`; 25,576 at most |
| 16,976 | the media step's state, the received streams' ring in it | |
| 16,512 | the main thread's stack (the control thread) | 12,096 used |
| 8,320 | the loop's stack | 1,384 used |
| 29,684 | everything else, the shell's 4 KB stack included | |

The model with two AAF inputs (`APP_MODEL_JSON`) takes 212,528 B of the
room and needs `-DAPP_ENTITY_ROOM_BYTES=229376`. Its main RAM is then
333,636 B with `bench.conf`.

## The account of 2026-12-13

Everything from here on describes the build before the changes.

- **What this is.** Step 7 of the optimization plan (umbrella
  `docs/ZEPHYR_OPTIMIZATION_PLAN_2026-12-13.md`). It is a measured
  account of where the tones entity's memory goes, made before any memory
  change. The build is the worst case: the tones entity with the input
  mixer (zephyr `ci/input-mix-integration`, avb and audio `ci/input-mix`),
  with the bench's probes.
- **Main RAM is full, and most of the rest of the chip is idle.** Main
  RAM (512 KB) is 99.5 % used with the probes and 96.9 % without. DTCM
  (128 KB), ITCM (64 KB), SRAM2 (128 KB) and SRAM4 (64 KB) hold nothing
  of ours. The bench's PC sampler now borrows 112 KB of DTCM.
- **Five things hold 79 % of main RAM:**

  | | Bytes |
  |---|---:|
  | The entity's room, sized from the model | 229,376 |
  | The C library's malloc arena | 114,688 |
  | The loop's queues | 28,096 |
  | The owned interface's frame store | 25,000 |
  | The main thread's stack | 16,384 |

  The room has 8.7 KB to spare with the mixer and 50 KB without it. The
  malloc arena's peak was 91,764 B, against 43,532 B held once the entity
  runs.
- **Stacks have room under the worst case.** That case is the Mac's
  streams in, ours out, the mixer on, and a burst of 20,000 controller
  commands. The highest marks: the main thread 12,056 of 16,384 B, the
  loop 3,472 of 8,192, the shell 1,208 of 2,048, interrupts 272 of 2,048.
- **Flash is half used**, and about 330 KB of it is the C++ library's
  locales, iostreams and floating-point formatting. One fstream in the
  identify LED's code pulls them in, and that code does nothing on this
  board.
- **Cheap wins found** (none made at the time):
  - the queues and the frame store sit in initialised data, so their
    53 KB is stored in flash as well and copied at start;
  - the malloc arena is 23 KB over its peak;
  - the bench readouts, probes included, take over 40 KB of main RAM and
    could live in SRAM2;
  - flash could drop by about 330 KB.
- **Open.** What `-O2` costs over `-Os` part by part was not measured.
  One sample in the CPU profile fell in a pmr monotonic buffer's allocate
  on the loop's thread, which needs checking: nothing should allocate
  there after start.

2026-12-13. Figures are from the map file and `nm` of build `mix-final`
(1,052,492 B flash, 521,572 B main RAM), and from the board's shell under
load (`kernel thread stacks`, `entity memory`).

## The memory regions

| Region | Size | Used | What is there |
|---|---:|---:|---|
| Flash | 2 MB | 1,052,492 B (50 %) | program and constants |
| Main RAM (AXI SRAM) | 512 KB | 521,572 B (99.5 %) | everything below unless named |
| DTCM | 128 KB | 112 KB | the bench PC sampler's buckets only |
| ITCM | 64 KB | 0 | |
| SRAM1 | 128 KB | 48 KB | the MAC's frame buffers, non-cacheable (36,864 B receive, 12,288 B send) |
| SRAM2 | 128 KB | 0 | |
| SRAM3 | 32 KB | 32 KB | reserved by Zephyr's Ethernet driver section; our driver's descriptors use 512 B of it |
| SRAM4 | 64 KB | 0 | |

The Ethernet DMA cannot reach DTCM or ITCM, so frame buffers must stay in
SRAM1 to SRAM3.

## Program memory (flash)

By library:

| Library | Bytes |
|---|---:|
| the app (kit, core, board code) | 619,888 |
| libstdc++ | 296,180 |
| libc (picolibc) | 56,634 |
| Zephyr | 31,616 |
| kernel | 13,569 |
| libgcc | 6,268 |
| the rest | 22,153 |

Largest objects:

| Bytes | Object |
|---:|---|
| 128,218 | `floating_to_chars.o` (libstdc++: shortest float formatting and its ryu tables, 115 KB of them constants) |
| 93,573 | `avb_entity_kit.cpp` |
| 47,881 | `loop.cpp` (own_loop) |
| 45,068 | `avb_entity_memory_map.cpp` |
| 43,726 | `avb_entity_host.cpp` |
| 42,864 | `avb_entity_tones.cpp` |
| 39,132 | `nanoavb_entity.cpp` |
| 32,541 | `srp_msrp_participant.cpp` |
| 30,060 + 29,757 + 14,561 + 14,429 | the locale instantiations (`wlocale-inst`, `locale-inst`, and their cxx11 forms) |
| 26,377 | `nanoavb_components.cpp` |
| 24,893 | `avb_entity_listener_streams.cpp` |
| 21,171 | the locale shims (`cxx11-shim_facets`, `cow-shim_facets`) |

Families of symbols:

| Family | Bytes |
|---|---:|
| `std::locale` and its facets | 107,398 |
| iostreams | 86,360 |
| `std::pmr` | 41,016 |
| floating `to_chars` (and `std::format`-like code) | 69,360 in code, plus 115,000 of tables |
| exception tables (`.ARM.extab`, `.ARM.exidx`) | 15,116 |
| printf family | 9,042 |

Our code's only path into iostreams is `IdentifyLed::blink()`, which
writes an LED through a stream. On this board `identify_led` is empty, so
that code never runs. It still links iostreams, locales (wide and narrow,
old and cxx11 ABIs) and the floating-point formatter, about 330 KB in all.
`sscanf` and `vswprintf` are linked too, from library code.

`loop.cpp` at 47,881 B is larger than expected for the loop. It inlines
the driver, the queues' templates and the shell's readers. It was not
looked at further.

The model blob is 11,989 B of constants.

## Static memory (.data, .bss, noinit)

| Section | Bytes |
|---|---:|
| `.data` (initialised: in flash and in RAM) | 55,256 |
| `.bss` | 318,908 |
| noinit (stacks, malloc arena) | 146,916 |

Largest symbols, and how each is sized:

| Bytes | Symbol | What, and sized by |
|---:|---|---|
| 229,376 | `entity_bytes` | the entity's room; from the model on the host (`APP_ENTITY_ROOM_BYTES`) |
| 114,688 | `malloc_arena` | the C library's heap; a guess, peak 91,764 |
| 36,864 | `rx_buffers` (SRAM1) | the MAC's receive buffers; 24 of 1,536 B |
| 28,096 | `own::queues` (.data) | the loop's queues: gPTP 16, control 8 + 8, stamps 8, clock 4; guesses |
| 25,000 | `owned_interface` (.data) | the owned interface's frames for the kit's contexts; guesses |
| 16,512 | `z_main_stack` | the main thread, which runs the control thread; measured 12,056 used |
| 12,288 | `tx_buffers` (SRAM1) | the MAC's send buffers |
| 8,464 + 8,464 | the LSE state and the media state | the LSE's histograms and logs; the media step's stream ring (16 × 512 B) |
| 8,320 | `loop_stack` | the loop; measured 3,472 used |
| 8,280 + 4,152 | the loop's `stats` | bench histograms (wake work, media work) |
| 8,264, 4,168, 4,160 | `s.5`, `s.0` | the shell commands' static readouts |
| 4,240 | gPTP `shared` | gPTP's readouts and its offset histogram |
| 4,168 | media `counters` | the media step's late histogram |
| 4,128 + 4,128 | `hist_a`, `hist_b` | the shell's shared histogram room |
| 2,560 | gPTP `anchors` | the bench's Sync anchors |
| 2,176 | `z_interrupt_stacks` | the ISR stack |
| 2,176 | `shell_uart_stack` | the shell |
| 1,680 | `posix_thread_pool` | POSIX threads; the app makes none |
| 1,544 | `run_control::loop` | the control thread's state |
| 1,536 | LSE `samples` | the LSE log |
| 1,248 | `ctype_w` | the wide locale's table (see flash) |
| 1,024 | LSE `steps` | the LSE's step log |
| 928 | `tone_bench` | the bench's oscillator bank |

The bench readouts (histograms, logs, shell copies and the probes) come to
more than 40 KB; the plan's earlier count, without the probes, was 33 KB.

`own::queues` and the owned interface are in `.data`, not `.bss`. Some
member has a non-zero initialiser, so the linker stores the whole 53 KB
image in flash and the start-up code copies it. Made zero-initialised,
they would move to `.bss` with no change in RAM.

## Stacks

The worst case, measured with `kernel thread stacks` (the stacks are
painted at start). The mixer build with the Mac's two AAF streams in and
the board's AAF and CRF out, then a burst of 20,000 READ_DESCRIPTOR
commands sent from the Mac in 0.04 s. Of those the board took 24,714
control frames, dropped 4,394 for room, and answered 84 that were seen.

| Thread | Size | Most used | Room |
|---|---:|---:|---:|
| main (the entity's control thread) | 16,384 | 12,056 | 26 % |
| loop | 8,192 | 3,472 | 58 % |
| shell | 2,048 | 1,208 | 41 % |
| system work queue | 1,024 | 252 | 75 % |
| idle | 384 | 64 | 83 % |
| interrupts (one stack) | 2,048 | 272 | 87 % |

The marks were the same before and after the burst, and the same on the
build without the mixer. So the main thread's 12 KB most likely comes from
start-up (the model and the entity's start), not from load. A mark taken
right after start would confirm it.

## Heap

- **The malloc arena** is 114,688 B. Once the entity runs it holds
  43,532 B (the kit's start-up objects outside the room and the C++
  runtime). Its peak was 89,700 B without the mixer and 91,764 B with it.
  The peak was reached before the runs: the bytes held stayed at 43,532
  through every run, so nothing was seen to keep memory after start.
- **The entity's room** is 229,376 B, sized on the host from the model.
  Without the mixer it uses 178,992 B. With it, 220,720 B: the mix's two
  presentation buffers and their blocks take 41,728 B, and the room has
  8,656 B left. `entity memory` lists it part by part.
- **To check:** a few PC samples on the loop's thread fell in
  `std::pmr::monotonic_buffer_resource::do_allocate`. The bucket is
  shared with the next function, so this may be a misattribution. It
  needs a probe to say.

## A proposed placement

This was the proposal; not every move was made.

| What | Now | Proposed | Why |
|---|---|---|---|
| The loop's stack, the media state (stream ring), the hot queues | main RAM | DTCM | no wait states, never evicted; none is touched by DMA |
| The loop's hot code (the media step, the driver's rings, encode and decode) | flash | ITCM | step 3 of the plan; the CPU profile names the functions |
| Bench readouts (over 40 KB) and the PC sampler | main RAM, DTCM | SRAM2 | bench aids; SRAM2 is idle |
| The malloc arena | main RAM, 114,688 | main RAM at peak plus a stated margin, or SRAM2 | 23 KB over its peak |
| Queues and the owned interface | `.data` | `.bss` | 53 KB of flash and the copy at start; no RAM change |
| iostreams, locales, float formatting | flash | out | about 330 KB of flash, from one unused fstream |
| POSIX thread pool | 1,680 B | out | the app makes no POSIX thread |

With the bench readouts, the probes and the malloc margin moved, main RAM
would drop by about 70 KB, to near 87 %.
