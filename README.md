# zephyr

Example applications that run statusbar core and avb on the Zephyr RTOS,
with the CMake preset that picks the Zephyr versions of core's platform
code. The target board is the NUCLEO-H753ZI (Cortex-M7).

- The main example, `examples/apps/tones_entity`, is an AVB device: avb's
  entity kit with its eight tones at 48 kHz, one AAF stream each way and a
  CRF stream each way. What its AAF input receives is mixed into the
  tones. The model is avb's `audio-tones-aaf-48k-mac`, whose AAF input has
  fixed channel mappings, the kind a Mac can use; a controller cannot
  remap it, as a Milan listener's can be. ACMP starts and stops its
  streams and MSRP declares them. It runs on our own MAC driver and
  loop (`examples/lib`), with no Zephyr networking, avb's gPTP port on the
  MAC's stamps, and the board's clock corrected by its watch crystal. It
  takes about 525 KB of flash and 293 KB of RAM, the entity's room and a
  32 KB heap included. It needs avb changes that are not yet in avb's main
  branch.
- `examples/apps/nanoavb_entity` is the minimal AVB entity, with one
  talker and one listener, on Zephyr's network stack. With logging
  compiled out it takes about 309 KB of flash and 116 KB of RAM, plus a
  64 KB heap.
- `examples/apps/eth_loop` is the bench app of our own MAC driver and
  loop.
- The other apps test one thing each: the status and buffer modules, the
  state machine engine, Ethernet frame parsing, and raw and hardware
  timestamped Layer 2 receive and transmit.

## Status: experimental and incomplete

Everything here is bench work in progress. Read it as a record of what has
been tried on one board, and expect it to change.

- **Nothing here goes through CI.** The CI machine has no Zephyr workspace,
  so no change to this repository is built or tested there, and changes
  land without the gates the other statusbar repositories pass. The house
  rules that clang-tidy checks elsewhere (a block of at most six
  statements, no `Status` cast to void without a reason) are kept by hand
  here and checked by no tool.
- **What a change does get:** a build by hand for nucleo_h753zi and for
  QEMU's mps2/an385 against core and avb, and a run on the one board on
  the bench. The notes in `docs/` say what was measured and what was not.
- **The `nanoavb_entity` app is not a usable AVB device yet.**
  - Its talker's stream is started and stopped by hand on the shell. ACMP
    does not start it, and no MSRP Talker Advertise is declared for it.
  - Its listener receives no audio.
  - The talker's timing is a grid of gPTP time. There is no media clock, no
    CRF in either direction, and the tu bit is never set.
  - It has been run against one Linux peer over a direct cable: no AVB
    bridge, no other vendor's controller, talker or listener, and no
    conformance test.
- **`tones_entity` has run on the one board**, cabled straight to a
  Raspberry Pi 5 or a Mac: no AVB bridge and no conformance test. Its
  gPTP is a slave only, and the PHY latency values are estimates.
- **`nanoavb_entity`'s gPTP is Zephyr 4.5.0's own stack, patched**
  (`patches/zephyr-4.5.0`), as a slave only. On this board its time
  wanders about 0.6 ms either side of the grandmaster's.
- **The board's reference clock is 0.6 % to 0.7 % off** as shipped, far
  outside what IEEE 802.1AS allows: that is why `nanoavb_entity`'s time
  wanders. The loop under `tones_entity` and `eth_loop` corrects it by the
  board's 32.768 kHz watch crystal
  ([docs/LSE_RATE_REFERENCE.md](docs/LSE_RATE_REFERENCE.md)).

## Building

Set up once with `examples/setup.sh` (Python venv, west, the Zephyr tree
and the ARM SDK, in `~/zephyrproject`), then take Zephyr 4.5.0 and apply
`patches/zephyr-4.5.0` as "Zephyr 4.5.0 and the patches" in
[examples/README.md](examples/README.md) shows. Then:

    source ~/zephyrproject/.venv/bin/activate
    cd ~/zephyrproject
    west build -b nucleo_h753zi -d build-tones \
          <umbrella>/zephyr/examples/apps/tones_entity
    west flash -r openocd -d build-tones

The apps find core, avb and audio at `../../../../core`,
`../../../../avb` and `../../../../audio` from their own directory, which
is where they are in a statusbar umbrella checkout. `tones_entity`,
`eth_loop` and `nanoavb_entity` can be pointed elsewhere, with
`west build ... -- -DSTATUSBAR_CORE=<core> -DSTATUSBAR_AVB=<avb>`, and
`-DSTATUSBAR_AUDIO=<audio>` for `tones_entity`.

Read next: [examples/README.md](examples/README.md) for every app, the
flash runner and the footprint numbers, and core's
`docs/PLATFORM_CHOICES.md` for the platform options the preset sets.

Notes from the bench:

- [docs/NUCLEO_H753ZI_CLOCK.md](docs/NUCLEO_H753ZI_CLOCK.md): the board's
  reference clock is about 0.7 % off as shipped, why, and the ways to fix it.
- [docs/GPTP_PHY_LATENCY.md](docs/GPTP_PHY_LATENCY.md): what Zephyr's gPTP
  stack measures against a Linux peer, the PHY latency it does not correct,
  and the bench patch in `patches/` that corrects it.
- [docs/TALKER_SOAK_NUCLEO_H753ZI.md](docs/TALKER_SOAK_NUCLEO_H753ZI.md): one
  hour of the entity's AAF stream to a Linux peer with every frame checked,
  and how far the board's gPTP time wanders.
- [docs/TONES_ENTITY_NUCLEO_H753ZI.md](docs/TONES_ENTITY_NUCLEO_H753ZI.md):
  the kit's tones entity against a Pi 5, each problem found, its cause, the
  change and why we chose it.
- [docs/OWN_ETHERNET_PLAN.md](docs/OWN_ETHERNET_PLAN.md): the next step,
  our own interrupt-free Ethernet driver run by the media thread, and avb's
  gPTP port on the MAC's hardware timestamps.
- [docs/TONES_ENTITY_OWN_LOOP_SOAK.md](docs/TONES_ENTITY_OWN_LOOP_SOAK.md):
  the tones entity on that driver with the watch crystal: 300 connect
  cycles and an hour of all four streams, what was left behind, and the
  tones at the start and the end.
- [docs/NUCLEO_H753ZI_CPU.md](docs/NUCLEO_H753ZI_CPU.md): where the loop's
  time goes, part by part and function by function, on today's build and
  the mixer's, and the cheap wins ranked.
- [docs/NUCLEO_H753ZI_CPU_WINS_2026-12-14.md](docs/NUCLEO_H753ZI_CPU_WINS_2026-12-14.md):
  those wins made one at a time, each measured, and what the board costs
  now with one AAF stream each way.
- [docs/NUCLEO_H753ZI_MEMORY.md](docs/NUCLEO_H753ZI_MEMORY.md): program
  memory, stacks, static memory and heap: what the board uses now, and the
  account made before the memory work, with the placement it proposed.
- [docs/MAC_GPTP_TEST.md](docs/MAC_GPTP_TEST.md): the board against a
  Mac's gPTP and AVB, with and without the watch crystal's correction, and
  why the Mac aborts some of the board's Pdelay answers.

`nanoavb_entity` can take its gPTP from Zephyr's stack in place of the
statusbar slave port, and then reports that stack's grandmaster, path delay
and asCapable flag in ADP and GET_AVB_INFO: see "gPTP: the statusbar slave
port, or Zephyr's stack" in [examples/README.md](examples/README.md).

## Layout

| Path | What it is |
|---|---|
| `examples/apps/` | the eleven Zephyr applications |
| `examples/lib/` | our own MAC driver (`h7_mac`), the loop that runs it with gPTP (`own_loop`), and the watch crystal's capture (`lse_capture`), shared by `tones_entity` and `eth_loop` |
| `examples/statusbar-zephyr-platform.cmake` | the preset: core's platform choices for Zephyr, and `STATUSBAR_LOGGING=OFF` |
| `examples/setup.sh` | one-time Zephyr workspace and SDK setup (Fedora) |
| `docs/` | bench notes: the board's clock, PHY latency in gPTP, the talker's one-hour run, the tones entity, and the Ethernet plan |
| `tools/tone_recorder/` | the board's tones recorded and checked on the controller host as they stream, and a one-hour run of the host's gPTP and the board's figures |
| `patches/zephyr-4.5.0/` | patches to the Zephyr tree: the bench patch (PHY latency, a wider rate ratio window in gPTP) and five fixes for the H7 Ethernet and gPTP, listed in docs/TONES_ENTITY_NUCLEO_H753ZI.md |
| `blinky/` | a bare-metal LED blink for the same board: a toolchain and flashing smoke test that uses no statusbar or Zephyr code |
| `scripts/install-toolchain.sh` | installs the bare-metal ARM toolchain and flashing tools blinky uses (Fedora) |
| `reformat.sh`, `.clang-format`, `.clang-tidy` | formatting and lint settings: `.clang-format` is a copy of core's, enforced on everything under `examples/` by `reformat.sh --check`, which wants clang-format 19.1.7, as core's does, from PATH or `CLANG_FORMAT` (`blinky/` keeps its own, with formatting off); `.clang-tidy` turns every check off |

## License

MIT. See [LICENSE](LICENSE).
