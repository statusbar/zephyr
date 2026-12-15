# gPTP on the NUCLEO-H753ZI: PHY latency and the path delay

## Summary

- **The problem.** gPTP times each message where it meets the cable, but
  this board's chip timestamps it a little earlier, inside the chip. The
  Ethernet PHY chip in between adds delay. Uncorrected, a 1-metre cable
  measures as about 1,000 ns of delay.
- **Why it matters.** A Linux peer gives up on a link that measures over
  900 ns, so the link kept dropping in and out of gPTP.
- **The fix.** Subtract an estimate of the PHY's delay from every
  timestamp. A bench patch does this for Zephyr's driver, and our own
  Ethernet driver does it too. The link then measures a few tens to a few
  hundred nanoseconds and stays up.
- **What is still unknown.** The PHY's datasheet gives no delay figures, so
  the values are estimates: 482 ns each way in this note, 392 ns in later
  runs. If the two directions really differ, the board's time carries a
  small fixed error, well under a microsecond. Measuring it needs a pulse
  output on both ends. No decision is needed now.

What Zephyr 4.5.0's gPTP stack measures on this board, why the measured path
delay is wrong without a correction, and the bench patch that corrects it.
The companion note for the Linux end is `docs/PHY_LATENCY.md` in the
linuxptp4avb repository.

## The reference plane

IEEE 802.1AS wants every event timestamp taken where the PHY meets the cable.
The STM32H7's MAC stamps a frame where it meets the MAC. The PHY's latency
lies between the two: a frame leaves the connector some time after its
transmit timestamp and arrived at the connector some time before its receive
timestamp. The board's PHY is a LAN8742A on RMII, at 100BASE-TX.

Pdelay does not cancel the latencies of the two ports. It adds them:

    measured = cable + (tx_A + rx_A + tx_B + rx_B) / 2

Each port can correct only its own two, and a correction by either port
lowers what both measure.

## What was measured

2026-12-12. The board ran Zephyr's `samples/net/ethernet/gptp`, cabled
directly to a Raspberry Pi 5 running ptp4l, over one metre of cable (about
5 ns). The link was 100BASE-TX.

| Correction applied | Delay measured by the board | Delay measured by ptp4l |
|---|---|---|
| none on either port | 988 to 1010 ns | 967 to 988 ns |
| 482 ns in and 482 ns out on the board only | 387 ns | 486 to 495 ns |
| the same on both ports | 33 ns | 12 to 17 ns |

Uncorrected, the delay sat on ptp4l's 900 ns limit and its asCapable flag
went up and down. Zephyr's own limit, `CONFIG_NET_GPTP_NEIGHBOR_PROP_DELAY_THR`,
defaults to 100000 ns, so the board called the same link asCapable throughout.
A peer with a stricter limit would not.

The 482 ns is an estimate. The uncorrected reading says the four latencies
add up to about 1930 ns; that was divided evenly between the two ports and
between the two directions. The LAN8742A data sheet states no transmit or
receive latency, so the real division is not known. The estimate makes the
path delay right. It does not make the time offset right: a difference
between transmit and receive latency is a fixed time error that the path
delay does not show, and it needs each direction measured.

The board's timestamps have a resolution of 20 ns (the MAC's PTP counter
steps at 50 MHz), which is the size of the remaining difference between the
two ends.

## What Zephyr 4.5.0 has

- No latency correction, in the gPTP stack or in the STM32 Ethernet driver.
- A PHY's latency depends on the link speed. This PHY has one speed worth
  using; a board with a gigabit PHY needs a pair of values for each speed,
  chosen at link up.
- The stack scales a Pdelay turn-around time by the neighbour rate ratio only
  while that ratio is within 0.2 % of one (`gptp_md.c`, with a comment that
  the limits came from another implementation). Outside the window the
  turn-around goes unscaled and the path delay is wrong by the turn-around
  times the rate error. The board's clock was 0.7 % fast when this was
  measured; see [NUCLEO_H753ZI_CLOCK.md](NUCLEO_H753ZI_CLOCK.md).
- asCapable depends on the path delay limit and on a valid rate ratio. It
  does not depend on how far the ratio is from one.

## The bench patch

`patches/zephyr-4.5.0/0001-bench-gptp-rate-window-and-stm32-phy-latency.patch`,
against the Zephyr v4.5.0 tree. It is for the bench, not for upstream as it
stands.

- `CONFIG_ETH_STM32_HAL_PTP_INGRESS_LATENCY_NS`: taken off every receive
  timestamp. Default 0.
- `CONFIG_ETH_STM32_HAL_PTP_EGRESS_LATENCY_NS`: added to every transmit
  timestamp. Default 0.
- The rate ratio window widened from 0.2 % to 2 %, so a board with a poor
  reference clock still measures its path delay.

Apply and build:

    git -C <zephyr tree> apply <this repo>/patches/zephyr-4.5.0/0001-bench-gptp-rate-window-and-stm32-phy-latency.patch
    west build -b nucleo_h753zi <zephyr tree>/samples/net/ethernet/gptp -- \
        -DEXTRA_CONF_FILE=<file with the lines below>

    CONFIG_NET_GPTP_GM_CAPABLE=n
    CONFIG_ETH_STM32_HAL_PTP_INGRESS_LATENCY_NS=482
    CONFIG_ETH_STM32_HAL_PTP_EGRESS_LATENCY_NS=482

`CONFIG_NET_GPTP_GM_CAPABLE=n` sets the board's priority1 to 255, so the peer
is grandmaster. With the sample's defaults the board has priority1 248 and
priority2 248 and wins against a ptp4l that uses 248 and 254.

`net gptp 1` in the board's shell prints the port's role, its asCapable flag
and the path delay it measures.

## Open

- The real latency of each direction, for this PHY at 100BASE-TX.
- Whether the latency options belong in the driver, as here, or with the PHY
  in the devicetree, where a value for each speed has a natural place.
- The offset between the board's clock and its grandmaster's was not
  measured to better than a millisecond. It needs a pulse output on both
  ends, or the stack's own servo figures.
