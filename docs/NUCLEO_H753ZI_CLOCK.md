# The NUCLEO-H753ZI's clock is not good enough for gPTP as shipped

## Summary

- **The problem.** As shipped, the board's main clock comes from a cheap
  RC oscillator in the debugger chip, not from a crystal. It runs about
  0.7 % fast, and its rate drifts by up to about 0.1 % within a fraction of
  a second. IEEE 802.1AS (gPTP) expects a clock within 0.01 %.
- **Why it matters.** gPTP keeps correcting the board, but it cannot keep up
  with that drift. The board's network time ends up wandering about 0.6 ms
  either side of the grandmaster's, with jumps to 1 ms. Audio timed from
  that clock would wobble. Everything else on the board works.
- **The fixes, cheapest first:**
  1. Reprogram the debugger chip to feed the board from its own crystal.
     No soldering; it needs a firmware update in ST's tool. At 5 MHz the CPU
     still runs at exactly 480 MHz. The build for it is ready
     (`NUCLEO_HSE_MHZ=5`); the ST-LINK has not been changed yet.
  2. Solder in the empty crystal footprint (X3).
  3. Feed in an external oscillator.
  4. Software only: measure the bad clock against the 32.768 kHz watch
     crystal the board already has, and correct for it. This also suits
     other boards built the same way. **Tried on 2026-12-13, and it works:**
     the board's time stays within about 11 us of the grandmaster's,
     against up to 1 ms before ([LSE_RATE_REFERENCE.md](LSE_RATE_REFERENCE.md)).
- **Decided for now.** Keep the bad clock and correct it by the watch
  crystal (option 4), with gPTP's servo at its normal limit. Options 1 to 3
  remain better for a board meant for use.

Measured on 2026-12-12: the MCU's reference clock on our board runs about
0.7 % fast. IEEE 802.1AS asks for a local clock within 100 ppm, which is
0.01 %. This note says where the error comes from and what can be done about
it. Option 4 is in use; options 1 to 3 have not been tried.

## What was measured

- The origin timestamps in the board's gPTP Follow_Up messages advanced
  7244 ppm faster than a Linux peer's clock, over 12 s.
- The board's kernel uptime advanced 7001 ppm faster than a host's
  NTP-disciplined clock, over 40 s.

Both the MAC's PTP clock and the system clock are off by the same amount, so
the error is in the clock that feeds the MCU and not in Zephyr's PTP
arithmetic.

As a grandmaster the board gave a peer running ptp4l a time base 0.7 % fast,
and the peer's servo followed it. As a slave the board locks: Zephyr's STM32
PTP driver allows a rate adjustment of 10 % either way
(`CONFIG_ETH_STM32_HAL_PTP_CLOCK_ADJ_MIN_PCT`, `_MAX_PCT`).

## Where the clock comes from

Zephyr's board file takes the MCU's HSE as 8 MHz in bypass mode, from the
on-board debugger:

    &clk_hse {
            hse-bypass;
            clock-frequency = <DT_FREQ_M(8)>; /* STLink 8MHz clock */
    };

On this board (PCB MB1364, also the NUCLEO-H743ZI2 and NUCLEO-H723ZG) the
debugger is an STLINK-V3E. Its clock output (MCO) is, by default, its own
MCU's internal RC oscillator divided by two. ST's firmware release note
RN0093 gives the default as "HSI / 2 = 8 MHz". It is not a crystal and it is
not a ceramic resonator, and there is no jumper that selects a better source.

ST has said so: in a thread on its community forum an ST employee called it
"a mistake in the product definition" and wrote that trimming the STLINK-V3's
oscillator "is not enough to reach the accuracy of the ST-Link/V2-1". Users
there measured 8.08 MHz and 8.04 MHz on a NUCLEO-H743ZI2. The older
NUCLEO-H743ZI (PCB MB1137, ST-LINK/V2-1) takes its 8 MHz from a crystal.

The STLINK-V3E does have a 25 MHz crystal of its own. The default output
does not use it.

## Options

### 1. Tell the ST-LINK to make the clock from its crystal

No soldering. Newer ST-LINK firmware offers a choice for the MCO output:

| Firmware | Choice added |
|---|---|
| V3J7M2 | HSI / 2 = 8 MHz (the default), HSE / 3 = 8.33 MHz, or off |
| V3J11M3 | fixes a change to a non-default value being ignored on some boards |
| V3J14M5 | HSE / 4 = 6.25 MHz and HSE / 5 = 5 MHz |

Our board's ST-LINK reported firmware V3J5M2, which is older than the choice.

The choice is made in STM32CubeProgrammer or STLinkUpgrade: "Firmware
upgrade", "Open in update mode", then the "MCO Output" menu. Upgrading the
firmware alone leaves the output as it was. ST's article on the subject
recommends 5 MHz and says HSI / 2 is to be avoided.

The Zephyr build then has to be told, in a devicetree overlay: the HSE
frequency, and PLL dividers that still give the system clock the board file
asks for. With 5 MHz, 8.33 MHz or 6.25 MHz in place of 8 MHz the PLL input
dividers and multipliers change.

For 5 MHz this is done: tones_entity and eth_loop take
`-DNUCLEO_HSE_MHZ=5` (`examples/lib/own_loop/nucleo_hse.cmake`), which adds
`examples/lib/own_loop/nucleo_h753zi_hse_5mhz.overlay`. PLL1 becomes
5 MHz / 1 x 192 = 960 MHz, / 2 = 480 MHz, as 8 MHz / 2 x 240 was. PLL2
becomes 5 MHz / 1 x 48 = 240 MHz, / 3 = 80 MHz for FDCAN. Every clock after
the PLLs is unchanged: HCLK 240 MHz for the PTP unit, the MDIO divider and
the LSE capture's timer; APB 120 MHz for the console; SysTick on the
480 MHz core. The ST-LINK on our board reports firmware V3J5M2 (read
with OpenOCD on 2026-12-13), so its firmware needs upgrading before the
choice appears.

### 2. Fit the MCU's own crystal

The board has a footprint for it. From the user manual UM2407, section
"HSE clock":

- X3: a 25 MHz crystal, 6 pF, 20 ppm. Not fitted.
- C69 and C70: 5.6 pF.
- Solder bridges: SB3 and SB4 closed, SB45 open, SB44 and SB46 open.
- In the devicetree: 25 MHz, without `hse-bypass`, and the PLL to match.

### 3. An external oscillator

Into PH0 through connector CN11 pin 29: SB46 closed, SB45 open, SB3 and SB4
open.

### 4. Measure it against the watch crystal

The board's 32.768 kHz LSE crystal (X2) is fitted. TIM16 captures the main
clock's counter at the crystal's edges with no wiring, core's
`realtime::RateReference` turns the captures into the main clock's rate,
and the loop divides the PTP clock's rate by it every 10 ms. Over 10
minutes the board's time stayed within -9.9 / +11.5 us of the
grandmaster's, and gPTP never stepped the clock after it locked. Details
and the method for other designs: [LSE_RATE_REFERENCE.md](LSE_RATE_REFERENCE.md).

## What is already accurate

The Ethernet PHY has its own 25 MHz crystal (X4) and gives the MAC its 50 MHz
RMII reference clock. No documented way of using that as the MCU's clock was
found.

## Sources

- ST user manual UM2407, STM32H7 Nucleo-144 boards (MB1364):
  <https://www.st.com/resource/en/user_manual/um2407-stm32h7-nucleo144-boards-mb1364-stmicroelectronics.pdf>
- ST release note RN0093, firmware upgrade for ST-LINK boards:
  <https://www.st.com/resource/en/release_note/rn0093-firmware-upgrade-for-stlink-stlinkv2-stlinkv21-and-stlinkv3-boards-stmicroelectronics.pdf>
- ST community thread on the 8.08 MHz clock of the NUCLEO-H743ZI2:
  <https://community.st.com/t5/stm32-mcus-boards-and-hardware/st-link-provides-8-08-mhz-instead-of-8-000-on-new-nucleo-h743zi2/m-p/314416>
- ST community article on the STLINK-V3 MCO output as a precise clock:
  <https://community.st.com/t5/stm32-mcus/how-to-use-stlink-v3-mco-output-on-nucleo-boards-as-a-precise/ta-p/723361>
