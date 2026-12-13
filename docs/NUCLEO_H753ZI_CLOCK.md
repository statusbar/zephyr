# The NUCLEO-H753ZI's clock is not good enough for gPTP as shipped

Measured on 2026-12-12: the MCU's reference clock on our board runs about
0.7 % fast. IEEE 802.1AS asks for a local clock within 100 ppm, which is
0.01 %. This note says where the error comes from and what can be done about
it. Nothing here has been tried yet.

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
