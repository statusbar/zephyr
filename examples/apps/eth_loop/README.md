# eth_loop

The own Ethernet loop on the NUCLEO-H753ZI: steps 1 and 2 of the plan to
take the MAC away from Zephyr's network stack. Zephyr boots the board and
runs the threads, the 50 us timer and the shell, with no networking. The
MAC is driven by `../../lib/h7_mac` from one loop, and gPTP is avb's
`GptpSlavePort` on the MAC's own stamps. Why, and what was measured:
[../../../docs/OWN_ETHERNET_DRIVER.md](../../../docs/OWN_ETHERNET_DRIVER.md).

## What runs

- **The loop** (`src/loop.cpp`), cooperative at the top priority, wakes
  every 50 us. In order: it reads the PTP clock, collects sent frames,
  takes received frames (at most 8), sends the test stream's frame when
  one is due, sends what the control thread queued (one frame after a
  stream frame while a stream runs, up to 4 a wake otherwise), applies a
  clock change the control thread asked for, and lets the driver look after
  its link and faults. It is the only code that writes to the MAC.
- **The control thread** (`src/gptp.cpp`), preemptive, runs the gPTP slave
  port. It trades frames, send stamps and clock changes with the loop
  through four single-writer queues (`src/loop.hpp`). It reads the PTP
  clock's time registers itself, which has no side effects.
- **The shell**, `eth ...` (`src/eth_shell.c`): `mac`, `wake`, `stream`,
  `talker [n]`, `time`, `phy on|off`, `cpu`, `gptp`, `offsets`, `anchors`.

## The bench's test stream

A frame laid out as a tagged AAF stream frame, 408 octets, VLAN 2,
priority 3, with a 32-bit count first in its payload
(`src/test_frames.hpp`). The Pi sends it to 91:E0:F0:00:FE:01 and the
board to 91:E0:F0:00:FE:02. `tools/eth_loop_pi_test.c` is the Linux end:
build it on the Pi with `cc -O2 -o eth_loop_pi_test eth_loop_pi_test.c`.
Its `rx` mode needs the Pi's receive filter to stamp every frame
(`sudo hwstamp_ctl -i eth0 -t 1 -r 1`); put it back after
(`-t 1 -r 12`, what ptp4l set).

## Building

    zbuild.sh nucleo_h753zi <build> <zephyr>/examples/apps/eth_loop -- \
        -DSTATUSBAR_CORE=<core> -DSTATUSBAR_AVB=<avb>

Options: `APP_PHY_LATENCY_NS` (392), `APP_PTP_HZ` (100 MHz),
`APP_GPTP_STEER` (1; 0 leaves the clock free after its rate is set, the
bench's way to see the oscillator alone), `APP_SERVO_PPM_LIMIT` (250).
