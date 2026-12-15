# Zephyr on the NUCLEO-H753ZI

Eleven Zephyr applications that run statusbar code on the NUCLEO-H753ZI,
and the script that sets up the Zephyr workspace to build them. Flashing uses
the same open-source tooling as the bare-metal `../blinky` (OpenOCD over the
on-board ST-LINK).

Tracked here: `setup.sh`, the apps under `apps/`, the libraries under
`lib/` that `tones_entity` and `eth_loop` share (our own MAC driver, the
loop that runs it, and the watch crystal's capture), and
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

### Zephyr 4.5.0 and the patches

The apps were last built with Zephyr 4.5.0 and Zephyr SDK 1.0.1.
`tones_entity` and `eth_loop` need patch 0005 of `../patches/zephyr-4.5.0`:
our MAC driver keeps its descriptors in the first 512 bytes of SRAM3 and
its send buffers in the rest, which the patch lays out and makes uncached.
The others fix Zephyr's own STM32 Ethernet driver and gPTP, which
`nanoavb_entity` and the `l2_*` apps use. To take 4.5.0 and apply them
all, in this order (0006 carries the Zephyr half of 0004):

```
cd ~/zephyrproject
git -C zephyr checkout v4.5.0
west update
P=<umbrella>/zephyr/patches/zephyr-4.5.0
for n in 0001 0003 0005 0006; do git -C zephyr apply $P/$n-*.patch; done
git -C modules/hal/stm32 apply $P/0002-*.patch
git -C modules/hal/stm32 apply --include='stm32cube/*' $P/0004-*.patch
```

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
and `eth_loop` also need avb at `../../../../avb`, and `tones_entity` avb
and audio (`../../../../audio`). Those three take other paths:
`west build ... -- -DSTATUSBAR_CORE=<core> -DSTATUSBAR_AVB=<avb>`, and
`-DSTATUSBAR_AUDIO=<audio>` for `tones_entity`.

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
| `apps/nanoavb_entity/` | A minimal AVB entity on Zephyr's network stack (below). |
| `apps/tones_entity/` | avb's tones entity, an AVB device on our own MAC driver and loop (below). |
| `apps/eth_loop/` | The bench app of our own MAC driver and loop: test streams to and from a Raspberry Pi 5, and gPTP ([its README](apps/eth_loop/README.md)). |

### Footprint

What `west build` reports for nucleo_h753zi, built on 2026-12-14 with
Zephyr 4.5.0, its patches and Zephyr SDK 1.0.1, from core 2307bcc,
audio bafd2b6 and avb 2c69b5bb (`tones_entity` needs avb changes that are
not in avb's main branch yet). `eth_port_demo` does not build against
that core, whose `net/net_posix_util.hpp` includes `net/if.h`, which
Zephyr does not have; its line is from 2026-12-05. The `tones_entity` line
is from later the same day, with its one-input model. `setup.sh` takes whatever Zephyr and SDK are current, so
expect small differences.

| App | Flash | RAM |
|---|---:|---:|
| `sm_demo` | 27,860 B | 11,648 B |
| `ieee_slim` | 45,440 B | 11,968 B |
| `ieee_demo` | 46,544 B | 11,968 B |
| `status_buffer` | 46,920 B | 11,968 B |
| `l2_tx_gptp` | 61,652 B | 22,784 B |
| `l2_sniffer` | 88,712 B | 29,392 B |
| `l2_ts_sniffer` | 92,588 B | 31,664 B |
| `eth_port_demo` | 133,768 B | 38,300 B |
| `eth_loop` | 144,704 B | 143,872 B, plus 51,968 B of SRAM1 and 116,992 B of DTCM (the bench's PC sampler) |
| `nanoavb_entity` | 309,400 B | 181,476 B, 64 KB of it the malloc arena |
| `tones_entity` | 524,572 B | 293,316 B, 192 KB of it the entity's room and 32 KB the malloc arena; plus 51,968 B of SRAM1 and 7,488 B of DTCM |

RAM here is the main 512 KB bank. The MAC driver's receive buffers and
control frame pools are in SRAM1, its send buffers in SRAM3, and the
loop's probes in DTCM, banks of their own.

### tones_entity

avb's tones entity (`AvbEntityTones`) made from the
`audio-tones-aaf-48k-mac` model, linked into flash: an AVB device at 48 kHz
whose AAF output carries eight tones with its AAF input mixed into them,
and a CRF input and output. The AAF input's channel mappings are fixed in
the model, which a Mac needs; a controller cannot change them, so the
input is not a full Milan listener. ACMP starts and stops its streams and MSRP declares
them. It runs on our own MAC driver and loop (`lib/`), with no Zephyr
networking, and avb's gPTP port on the MAC's stamps; the board's RC clock
is corrected by its 32.768 kHz watch crystal. `src/main.cpp` says how it
is put together,
and the notes in `../docs` what was measured.

```
west build -b nucleo_h753zi -d build-tones \
      <umbrella>/zephyr/examples/apps/tones_entity
west flash -r openocd -d build-tones
```

`-- -DEXTRA_CONF_FILE=bench.conf` adds the shell on the console
(`entity ...`, `eth ...`), and `-DAPP_BENCH=ON` the bench's instruments.

The build compiles the model, and gives it avb's version as the firmware
version a controller reads; `-DAPP_FIRMWARE_VERSION=x.y.z` names another.
`-DAPP_MODEL_JSON=<model.json>` serves another model:

- avb's `examples/audio-tones-aaf-48k.json` has two AAF inputs, one of them
  a Milan input with mappings a controller can change. It needs
  `-DAPP_ENTITY_ROOM_BYTES=229376`, and mixing both inputs keeps the
  processor about 96 % busy, so it serves as a stress test.
- avb's `examples/audio-tones-aaf.json` is the 96 kHz model, with twice the
  samples in each packet.

`-DAPP_MODEL_BIN=<model.bin>` serves a compiled model in place of a JSON one.
The firmware version a controller reads is the build's there too.

### nanoavb_entity

A minimal AVB entity: one AAF talker and one AAF listener (8 channels,
96 kHz, class A), with ADP, ACMP, AEM, MSRP, MVRP, MAAP and gPTP on one
MessageReactor, from statusbar core and avb. ACMP moves no audio yet: the
streams are declared and connectable. With Zephyr's gPTP the talker's stream
can be started by hand (see "The talker's stream" below).

This entity is experimental and incomplete, and no change to it goes
through CI: see "Status" in the [top README](../README.md).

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
- `bench-shell.conf`: the shell on the console, for `net gptp 1` and the
  `talker` commands.

What `west build` reports for nucleo_h753zi, built on 2026-12-12 from core
9afe190 and avb cf21e77e with Zephyr 4.5.0 and Zephyr SDK 1.0.1:

| Build | Flash | RAM |
|---|---:|---:|
| the statusbar slave port (the default) | 319,456 B | 181,348 B |
| `gptp-zephyr.conf` and the latency file | 330,344 B | 207,588 B |
| the same with `bench-shell.conf` | 421,556 B | 214,628 B |

Zephyr's stack and the talker cost 10.9 KB of flash over the statusbar
port. Of the 26.2 KB of RAM, 7.3 KB is the talker's (its sine table, its
thread's stack and its frame), and the rest is the stack's own and the
larger packet and buffer pools `gptp-zephyr.conf` asks for; the pool sizes
were doubled as a margin and have not been trimmed.

#### The talker's stream

With Zephyr's gPTP the entity can send its AAF stream: a first test of the
transmit path, started and stopped by hand on the shell (`talker start`,
`talker stop`; `talker stats` prints the counters and clears them). ACMP
does not start it yet, and no Talker Advertise is declared for it.

- The stream: AAF, 96 kHz, 32-bit integer samples, 8 channels, 12 samples
  in an AVTPDU, VLAN 2 with priority 3; a 426 octet frame before its FCS,
  8000 of them in a second. The stream ID is the interface's MAC address
  and the unique ID 0. The destination is the address MAAP defended. The
  channels carry tones of 1000 Hz to 1007 Hz at -20 dBFS, from an integer
  sine table (`src/aaf_tone_frame.hpp`). The tone generator of the Linux
  tone entity is not used yet.
- Timing (`src/launch_schedule.hpp`): packets have launch times on a
  125 us grid of gPTP time, and `avtp_timestamp` is the launch time plus
  2 ms. A kernel timer gives an opportunity to transmit every 50 us of the
  system clock (`gptp-zephyr.conf` sets the kernel's tick to match). At an
  opportunity the talker reads gPTP time from the MAC's PTP clock and
  sends the packet whose launch time has come. So a packet's departure is
  quantized to the timer: it leaves at the first opportunity at or after
  its launch time, and the frames follow each other 100 us and 150 us
  apart. `avtp_timestamp` is not quantized. A packet found 100 us or more
  after its launch time is not sent and is counted; its sequence number
  and its samples are skipped. That limit is two periods of the timer,
  which leaves about 50 us for an opportunity that comes late. The system
  clock's error does not set the stream's rate.
- Sending (`src/talker_zephyr.cpp`): one `net_pkt`, allocated once, is
  refilled for every frame and handed to the Ethernet driver's send
  function with the interface's transmit lock held. Nothing on that path
  allocates or prints. The STM32 driver returns when the frame has left
  the MAC, so the talker's thread sleeps for the frame's time on the wire.

Measured on 2026-12-12 on a NUCLEO-H753ZI, one metre of cable to a ptp4l
grandmaster, which captured the stream:

| | |
|---|---|
| Sent, 309 s | 2,468,905 of 2,468,905 launch times; none dropped; no send errors |
| Lateness of a sent packet | 13 ns / 24.8 us / 73.6 us (min / mean / max), even over 0 to 49.7 us; 2,761 packets (0.11 %) were 50 us or more late |
| Opportunities | 6,207,454; the thread was not awake for 16 of them |
| Filling a frame | 5.9 / 6.2 / 10.1 us (min / mean / max) |
| Send call, until the frame has left the MAC | 44.6 / 45.3 / 106.1 us |
| Processor | 16 % busy with the stream (17 % while the shell was read every two seconds), 2 % without |
| gPTP beside it, 5 minutes | the board's port SLAVE and asCapable in 121 of 121 readings, the peer's asCapable in 150 of 150; path delay as without the stream |
| Received, two captures of 100,000 frames | the second has every sequence number and every timestamp in step; the first lacks three frames, 1.5 ms after it began, which the board counted as sent (see below); every tone within 0.00002 Hz of its frequency by the stream's own sample clock, and at -20.000 dBFS |
| Gap between frames, peer's hardware timestamps | 78.8 / 147.7 / 170.9 us (min / median / max): two periods of the timer for 48.6 % of the frames (median 99.5 us) and three for 51.4 % (median 149.0 us) |
| `avtp_timestamp` less arrival, peer's hardware timestamps | 1.427 / 1.800 / 2.014 ms and 1.468 / 1.857 / 2.443 ms |

Three things these numbers show:

- With the timer at 100 us and the limit at one period, 0.02 % to 0.03 %
  of the launch times were dropped: the timer's period is 0.7 % short of
  its name in gPTP time on this board (its system clock is fast), so a
  launch time that fell just after an opportunity was seen a period
  later, and a wake a microsecond late took it over the limit. With a
  period of 50 us under the same 100 us limit none is dropped.
- A send takes about as long as the timer's period, so the opportunity
  after a packet's own is taken late, when the send returns. No packet is
  due at that one. Sixteen sends in 309 s ran past two opportunities
  (the longest took 106 us); no packet was dropped for it.
- The three frames the first capture lacks are most likely the capture's
  own doing: starting it changes the peer's hardware timestamp filter,
  the frames are missing 1.5 ms after its first frame, and the board
  counted no drop and no send error. That was not proven.
- The board's clock does not hold the grandmaster's time closely. Read
  from the board's Pdelay responses against the peer's hardware
  timestamps, once a second for a minute, the board's clock less the
  grandmaster's was -485 us to +402 us with the stream running and
  -620 us to +547 us with it stopped. `avtp_timestamp` carries that error:
  with a perfect clock it would be about 1.9 ms ahead of arrival.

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
