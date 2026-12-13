# zephyr

Example applications that run statusbar core and avb on the Zephyr RTOS,
with the CMake preset that picks the Zephyr versions of core's platform
code. The target board is the NUCLEO-H753ZI (Cortex-M7).

- The main example, `examples/apps/nanoavb_entity`, is a minimal AVB
  entity with one talker and one listener. With logging compiled out it
  takes about 296 KB of flash and 110 KB of RAM, plus a 64 KB heap.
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
- **The entity is not a usable AVB device yet.**
  - Its talker's stream is started and stopped by hand on the shell. ACMP
    does not start it, and no MSRP Talker Advertise is declared for it.
  - Its listener receives no audio.
  - The talker's timing is a grid of gPTP time. There is no media clock, no
    CRF in either direction, and the tu bit is never set.
  - It has been run against one Linux peer over a direct cable: no AVB
    bridge, no other vendor's controller, talker or listener, and no
    conformance test.
- **gPTP is Zephyr 4.5.0's own stack, patched** (`patches/zephyr-4.5.0`),
  as a slave only. The PHY latency values are estimates. On this board its
  time wanders about 0.6 ms either side of the grandmaster's, and the cause
  is not found.
- **The board's reference clock is 0.6 % to 0.7 % off** as shipped, far
  outside what IEEE 802.1AS allows. Nothing here fixes that.

## Building

Set up once with `examples/setup.sh` (Python venv, west, the Zephyr tree
and the ARM SDK, in `~/zephyrproject`). Then:

    source ~/zephyrproject/.venv/bin/activate
    cd ~/zephyrproject
    west build -b nucleo_h753zi -d build-entity \
          <umbrella>/zephyr/examples/apps/nanoavb_entity
    west flash -r openocd -d build-entity

The apps find core (and avb) at `../../../../core` from their own
directory, which is where they are in a statusbar umbrella checkout.
Only `nanoavb_entity` can be pointed elsewhere, with
`west build ... -- -DSTATUSBAR_CORE=<core> -DSTATUSBAR_AVB=<avb>`.

Read next: [examples/README.md](examples/README.md) for every app, the
flash runner and the footprint numbers, and core's
`docs/PLATFORM_CHOICES.md` for the platform options the preset sets.

Three notes from the bench, about gPTP and the talker on this board:

- [docs/NUCLEO_H753ZI_CLOCK.md](docs/NUCLEO_H753ZI_CLOCK.md): the board's
  reference clock is about 0.7 % off as shipped, why, and the ways to fix it.
- [docs/GPTP_PHY_LATENCY.md](docs/GPTP_PHY_LATENCY.md): what Zephyr's gPTP
  stack measures against a Linux peer, the PHY latency it does not correct,
  and the bench patch in `patches/` that corrects it.
- [docs/TALKER_SOAK_NUCLEO_H753ZI.md](docs/TALKER_SOAK_NUCLEO_H753ZI.md): one
  hour of the entity's AAF stream to a Linux peer with every frame checked,
  and how far the board's gPTP time wanders.

`nanoavb_entity` can take its gPTP from Zephyr's stack in place of the
statusbar slave port, and then reports that stack's grandmaster, path delay
and asCapable flag in ADP and GET_AVB_INFO: see "gPTP: the statusbar slave
port, or Zephyr's stack" in [examples/README.md](examples/README.md).

## Layout

| Path | What it is |
|---|---|
| `examples/apps/` | the nine Zephyr applications |
| `examples/statusbar-zephyr-platform.cmake` | the preset: core's platform choices for Zephyr, and `STATUSBAR_LOGGING=OFF` |
| `examples/setup.sh` | one-time Zephyr workspace and SDK setup (Fedora) |
| `docs/` | bench notes: the board's clock, PHY latency in gPTP, and the talker's one-hour run |
| `patches/zephyr-4.5.0/` | a bench patch for the Zephyr tree (PHY latency options for the STM32 driver, a wider rate ratio window in gPTP) |
| `blinky/` | a bare-metal LED blink for the same board: a toolchain and flashing smoke test that uses no statusbar or Zephyr code |
| `scripts/install-toolchain.sh` | installs the bare-metal ARM toolchain and flashing tools blinky uses (Fedora) |
| `reformat.sh`, `.clang-format`, `.clang-tidy` | formatting and lint settings for the sources |

## License

MIT. See [LICENSE](LICENSE).
