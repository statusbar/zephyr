# Zephyr on the NUCLEO-H753ZI

Building a minimal Zephyr image for the board and flashing it with the same
open-source tooling we use bare-metal (OpenOCD over the on-board ST-LINK).

The Zephyr **workspace itself is large (~1–2 GB) and lives outside this repo**
in `~/zephyrproject` — only these notes + `setup.sh` are tracked here.

## Setup (once)

Host packages (needs sudo):

fedora:

```
sudo dnf install -y dtc gperf python3-pip python3-devel
```

Then:

```
./setup.sh
```

`setup.sh` creates a Python venv, installs `west`, pulls the Zephyr tree +
modules into `~/zephyrproject`, installs the Python requirements, and installs
the **Zephyr SDK ARM toolchain only** (`arm-zephyr-eabi`, ~0.5 GB).

## Build + flash

```
source ~/zephyrproject/.venv/bin/activate
cd ~/zephyrproject

# minimal LED blink (GPIO via devicetree) — the apples-to-apples vs bare metal
west build -b nucleo_h753zi zephyr/samples/basic/blinky
west flash -r openocd            # see runner note below — -r openocd is required

# smallest functional image; console comes out the ST-LINK VCP (/dev/ttyACM0)
west build -p -b nucleo_h753zi zephyr/samples/hello_world
west flash -r openocd
picocom -b 115200 /dev/ttyACM0   # or: screen /dev/ttyACM0 115200
```

`-p` (pristine) forces a clean build when switching samples.

> **Runner gotcha:** this board's *default* west runner is
> `stm32cubeprogrammer` — the x86-only ST tool we don't have, so a plain
> `west flash` fails with "STM32_Programmer_CLI not found". Always pass
> **`-r openocd`**. (openocd's `stm32h7x.cfg` prints a harmless
> `read_memory … failed` warning at connect on the ST-LINK/V3, then flashes
> fine.)

## Apps in this repo

Out-of-tree apps live under `apps/` (built with an absolute source path so they
can `#include` statusbar headers from `../../../../core`):

```
# status + buffer C++23 modules ported to the target
west build -b nucleo_h753zi -d build-status_buffer \
      ${STATUSBAR_DIR}/zephyr/apps/status_buffer
west flash -r openocd -d build-status_buffer
tio /dev/ttyACM0     # tap RESET — prints a serialize/deserialize round-trip
```

- `apps/status_buffer/` — exercises the `status` + `buffer` modules
  (`std::expected` / `std::error_code` / `std::string` via full libstdc++,
  ~44 KB flash). Proves desktop C++23 ports to Zephyr with no source changes.
- `apps/sm_demo/` — the `sm` compile-time state machine (header-only engine,
  `<source_location>` enum reflection; ~27 KB flash). Build with `-d build-sm`.
- `apps/nanoavb_entity/` — a minimal AVB entity: one AAF talker and one AAF
  listener (8 channels, 96 kHz, class A), with ADP, ACMP, AEM, MSRP, MVRP,
  MAAP and the gPTP slave port on the MessageReactor, from statusbar core and
  avb. It moves no audio. Built with Zephyr 4.5.0 and SDK 1.0.1:

  ```
  west build -b nucleo_h753zi -d build-entity \
        ${STATUSBAR_DIR}/zephyr/examples/apps/nanoavb_entity
  ```

  The preset compiles statusbar's logging out (`STATUSBAR_LOGGING=OFF`). For
  nucleo_h753zi: 295,752 B flash and 110,372 B RAM, plus the 64 KB malloc
  arena its `prj.conf` sets; 221,304 B flash with `CONFIG_CPP_EXCEPTIONS=n`
  and `CONFIG_CPP_RTTI=n`. With `-DSTATUSBAR_LOGGING=ON`, 632,512 B flash and
  114,788 B RAM: the logger's formatting brings in the standard library's
  formatting, locale and float conversion code. On QEMU's mps2/an385 it sends
  ADP, MSRP, MVRP and Pdelay_Req (a QEMU build needs `CONFIG_ETH_DRIVER=y`,
  `CONFIG_SLIP=n` and `CONFIG_TEST_RANDOM_GENERATOR=y` beside `prj.conf`).

## Platform choices

Where statusbar core does a thing differently on different platforms (the
clock, StopToken's waker, RawnetContext, a short critical section, 64-bit
atomics), a CMake option picks the source file: see core's
`docs/PLATFORM_CHOICES.md`. `statusbar-zephyr-platform.cmake` sets the Zephyr
choices; an application includes it, then core's
`cmake/platform_choices.cmake`, and compiles the files
`statusbar_platform_sources()` names (see `apps/nanoavb_entity/CMakeLists.txt`).
The preset also sets `STATUSBAR_LOGGING=OFF`; the application includes core's
`cmake/logging.cmake` and writes the header that carries it with
`statusbar_logging_config_header()`.

## Notes

- **Board target:** `nucleo_h753zi` (supported upstream).
- **Flash runner:** `openocd` (no STM32CubeProgrammer needed). `west flash
  -r openocd` to force it.
- **Console:** the board's ST-LINK/V3E exposes a USB CDC-ACM virtual COM port
  at `/dev/ttyACM0`, wired to USART3 — that's where `printf`/log output lands.
- **Footprint:** `west build` prints the FLASH/RAM usage at the end; that's the
  "how minimal is it" number.
