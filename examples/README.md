# Zephyr on the NUCLEO-H753ZI

Nine Zephyr applications that run statusbar code on the NUCLEO-H753ZI, and
the script that sets up the Zephyr workspace to build them. Flashing uses
the same open-source tooling as the bare-metal `../blinky` (OpenOCD over the
on-board ST-LINK).

Tracked here: `setup.sh`, the apps under `apps/`, and
`statusbar-zephyr-platform.cmake`. The Zephyr **workspace itself is large
(~1–2 GB) and lives outside this repo**, in `~/zephyrproject` (or
`$ZEPHYR_WS`).

## Setup (once)

Host packages (needs sudo), on Fedora:

```
sudo dnf install -y dtc gperf python3-pip python3-devel
```

Then:

```
./setup.sh
```

`setup.sh` creates a Python venv in the workspace, installs `west`, runs
`west init` and `west update` to pull the Zephyr tree and its modules,
installs Zephyr's Python requirements, and installs the **Zephyr SDK ARM
toolchain only** (`west sdk install -t arm-zephyr-eabi`, ~0.5 GB). It pins
no Zephyr or SDK version: `west init` takes Zephyr's current main branch,
and `west sdk install` the SDK that tree asks for. It is safe to re-run.

## Build + flash

```
source ~/zephyrproject/.venv/bin/activate
cd ~/zephyrproject

# minimal LED blink (GPIO via devicetree), to compare with ../blinky
west build -b nucleo_h753zi zephyr/samples/basic/blinky
west flash -r openocd            # see runner note below — -r openocd is required

# smallest functional image; console comes out the ST-LINK VCP (/dev/ttyACM0)
west build -p -b nucleo_h753zi zephyr/samples/hello_world
west flash -r openocd
picocom -b 115200 /dev/ttyACM0   # or: screen /dev/ttyACM0 115200
```

`-p` (pristine) forces a clean build when switching samples.

> **Runner gotcha:** this board's *default* west runner is
> `stm32cubeprogrammer`, an ST tool we don't use, so a plain `west flash`
> fails with "STM32_Programmer_CLI not found". Always pass **`-r openocd`**.
> (openocd's `stm32h7x.cfg` prints a harmless `read_memory … failed`
> warning at connect on the ST-LINK/V3, then flashes fine.)

## Apps in this repo

The apps are out-of-tree Zephyr applications under `apps/`. Build each one
with an absolute source path and its own build directory:

```
west build -b nucleo_h753zi -d build-status_buffer \
      <umbrella>/zephyr/examples/apps/status_buffer
west flash -r openocd -d build-status_buffer
tio /dev/ttyACM0     # tap RESET — prints a serialize/deserialize round-trip
```

Each app finds statusbar core at `../../../../core` from its own directory,
which is where core sits in a statusbar umbrella checkout. `nanoavb_entity`
also needs avb at `../../../../avb`, and is the only app that takes other
paths: `west build ... -- -DSTATUSBAR_CORE=<core> -DSTATUSBAR_AVB=<avb>`.

| App | What it does |
|---|---|
| `apps/status_buffer/` | Serializes and parses a small header with the `status` and `buffer` modules (`std::expected`, `std::error_code`, `std::string` via full libstdc++). Shows desktop C++23 code building for Zephyr unchanged. |
| `apps/sm_demo/` | Runs the `sm` compile-time state machine engine (header only) as a traffic light, the desktop `sm_traffic_light` example on an explicit time point. |
| `apps/ieee_demo/` | Parses a plain and a VLAN-tagged Ethernet frame with the `ieee` module and prints the fields, MACs formatted with `ieee::to_string()`. |
| `apps/ieee_slim/` | The same as `ieee_demo` with MACs formatted by hand with `printk`. `ieee::to_string()` once pulled in `std::format`, which made this variant about 330 KB smaller; it now formats with core's heap-free `fmt`, and the two images differ by about 1 KB. |
| `apps/l2_sniffer/` | Receives raw frames on an `AF_PACKET`/`SOCK_RAW` socket (no IP stack, no gPTP) and prints source, destination, ethertype and VLAN, parsed by `ieee`. |
| `apps/l2_ts_sniffer/` | Captures frames through Zephyr's promiscuous `net_pkt` API and prints each one's hardware RX timestamp from the STM32H7 MAC's IEEE 1588 clock, with the frame parsed by `ieee`. |
| `apps/l2_tx_gptp/` | Sends a hand-built 802.1AS two-step Sync once a second and prints the MAC's hardware TX timestamp. It uses Zephyr only, no statusbar code. |
| `apps/eth_port_demo/` | Drives core's `net::ZephyrEthPort` through the generic `EthernetPort` helpers: sends a VLAN-tagged AVTP test frame once a second with `send_frame()` and prints each received frame and its timestamp from `rx_guard()`. |
| `apps/nanoavb_entity/` | A minimal AVB entity (below). |

### Footprint

What `west build` reports for nucleo_h753zi, built on 2026-12-05 from the
mains of core, avb and this repository with Zephyr 4.5.0 and Zephyr SDK
1.0.1. `setup.sh` takes whatever Zephyr and SDK are current, so expect
small differences.

| App | Flash | RAM |
|---|---:|---:|
| `sm_demo` | 28,952 B | 11,648 B |
| `ieee_slim` | 45,440 B | 11,968 B |
| `ieee_demo` | 46,544 B | 11,968 B |
| `status_buffer` | 46,920 B | 11,968 B |
| `l2_tx_gptp` | 61,476 B | 22,720 B |
| `l2_sniffer` | 88,704 B | 29,392 B |
| `l2_ts_sniffer` | 92,380 B | 31,600 B |
| `eth_port_demo` | 133,768 B | 38,300 B |
| `nanoavb_entity` | 295,752 B | 175,908 B, 64 KB of it the malloc arena |

### nanoavb_entity

A minimal AVB entity: one AAF talker and one AAF listener (8 channels,
96 kHz, class A), with ADP, ACMP, AEM, MSRP, MVRP, MAAP and gPTP on one
MessageReactor, from statusbar core and avb. It moves no audio:
the streams are declared and connectable, and nothing fills or drains them.

```
west build -b nucleo_h753zi -d build-entity \
      <umbrella>/zephyr/examples/apps/nanoavb_entity
west flash -r openocd -d build-entity
```

The preset compiles statusbar's logging out (`STATUSBAR_LOGGING=OFF`). For
nucleo_h753zi: 295,752 B flash and 110,372 B RAM, plus the 64 KB malloc
arena its `prj.conf` sets; 221,304 B flash with `CONFIG_CPP_EXCEPTIONS=n`
and `CONFIG_CPP_RTTI=n`. With `-DSTATUSBAR_LOGGING=ON`, 632,512 B flash and
114,788 B RAM: the logger's formatting brings in the standard library's
formatting, locale and float conversion code. These numbers move a little
with the Zephyr and SDK versions.

On QEMU's mps2/an385 it sends ADP, MSRP, MVRP and Pdelay_Req. A QEMU build
needs `CONFIG_ETH_DRIVER=y`, `CONFIG_SLIP=n` and
`CONFIG_TEST_RANDOM_GENERATOR=y` beside `prj.conf`.

#### gPTP: the statusbar slave port, or Zephyr's stack

The entity's gPTP is one of two source files, chosen by the configuration
(`src/app_gptp.hpp`):

- `src/gptp_own.cpp`, the default: the statusbar slave port on a packet
  socket. A packet socket gives no hardware timestamps, so the port follows
  Announce and Sync and cannot measure the link delay. The QEMU build uses
  this one.
- `src/gptp_zephyr.cpp`, with `CONFIG_NET_GPTP=y`: Zephyr's gPTP stack, with
  the MAC's timestamps. `gptp-zephyr.conf` turns it on with grandmaster
  capability off, so the board follows a grandmaster and is never one:

```
west build -b nucleo_h753zi -d build-entity-gptp \
      <umbrella>/zephyr/examples/apps/nanoavb_entity -- \
      -DEXTRA_CONF_FILE=gptp-zephyr.conf
```

With Zephyr's stack the gPTP frames never reach the entity's sockets: the
stack takes them inside the network stack. The entity reads the stack's
data sets on its own thread, four times a second and whenever a controller
asks:

- The grandmaster the port follows goes to nanoavb's `GptpAnnounceHandler`
  as a followed grandmaster (`use_followed_grandmaster()`), the way an
  entity beside ptp4l is told it on Linux. ADP's `gptp_grandmaster_id` and
  GET_AVB_INFO both come from it. With no grandmaster the ID is zero.
- GET_AVB_INFO's propagation delay and AS_CAPABLE flag are the port's, read
  when the command arrives. The delay is one unfiltered measurement: it
  moves by tens of nanoseconds from one reading to the next.

Zephyr 4.5.0 keeps the selected grandmaster in the global data set's
priority vector. Its parent data set is written once at start, with the
system's own clock, and not again, so `src/gptp_zephyr_state.c` does not
read it. The data sets are in headers private to Zephyr's gPTP subsystem,
which Zephyr's net shell includes the same way; a Zephyr update can move
them.

Two more configuration files go with `gptp-zephyr.conf`:

- `nucleo-h753zi-latency.conf`: the PHY latency correction for this board.
  It needs the bench patch in `patches/zephyr-4.5.0` (see
  [docs/GPTP_PHY_LATENCY.md](../docs/GPTP_PHY_LATENCY.md)). Without the
  patch leave it out: Kconfig refuses options it does not know.
- `bench-shell.conf`: the shell on the console, for `net gptp 1`.

What `west build` reports for nucleo_h753zi, built on 2026-12-12 from core
9afe190 and avb cf21e77e with Zephyr 4.5.0 and Zephyr SDK 1.0.1:

| Build | Flash | RAM |
|---|---:|---:|
| the statusbar slave port (the default) | 319,408 B | 181,348 B |
| `gptp-zephyr.conf` and the latency file | 322,188 B | 200,228 B |
| the same with `bench-shell.conf` | 411,696 B | 207,140 B |

Zephyr's stack costs 2.8 KB of flash over the statusbar port, which it
replaces. Of the 18.9 KB of RAM, part is the stack's own and part is the
larger packet and buffer pools `gptp-zephyr.conf` asks for; the pool sizes
were doubled as a margin and have not been trimmed.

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
`statusbar_logging_config_header()`. Each setting is a cache default, so
`-DSTATUSBAR_ATOMIC64=native` (on a 64-bit core, say) overrides it.

## Notes

- **Board target:** `nucleo_h753zi` (supported upstream).
- **Flash runner:** `openocd` (no STM32CubeProgrammer needed). `west flash
  -r openocd` to force it.
- **Console:** the board's ST-LINK/V3E exposes a USB CDC-ACM virtual COM port
  at `/dev/ttyACM0`, wired to USART3 — that's where `printf`/log output lands.
- **Footprint:** `west build` prints the FLASH/RAM usage at the end; that's the
  "how minimal is it" number.
