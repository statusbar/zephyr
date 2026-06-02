# blinky — toolchain smoke test for NUCLEO-H753ZI

The smallest thing that proves the whole compile → link → flash → run path on
real hardware. Bare-metal, **no HAL/CMSIS/libc dependencies** — registers are
poked by hand, so there is nothing to download but the toolchain itself.

Blinks both GPIOB user LEDs (LD1 green = PB0, LD3 red = PB14) on the default
~64 MHz HSI clock.

## Files

| File | What it is |
|---|---|
| `main.c` | enable GPIOB, set PB0/PB14 as outputs, toggle in a delay loop |
| `startup.c` | Cortex-M vector table + `Reset_Handler` (.data copy, .bss zero, call `main`) |
| `stm32h753zi.ld` | linker script — FLASH @ 0x08000000 (2 MB), stack/RAM in DTCM (128 KB) |
| `Makefile` | build `blinky.elf`/`.bin`/`.hex` with the Cortex-M7 hard-float flags |
| `flash.sh` | download the `.bin` over USB via the on-board ST-LINK (`st-flash`) |

## Build

```
make
```

Produces `blinky.elf`, `blinky.bin`, `blinky.hex`, a `.map`, and prints the
size. Needs only `arm-none-eabi-gcc` (see `../scripts/install-toolchain.sh`).

## Flash

Plug the board's **ST-LINK USB** port (CN1) into the host, then:

```
make flash        # or: ./flash.sh blinky.bin
```

Both user LEDs should blink ~every 0.5 s. If `st-flash` reports a permission
error, replug the board (udev rules) or run with `sudo`.

OpenOCD alternative (also gives a `gdb` server on :3333):

```
openocd -f interface/stlink.cfg -f target/stm32h7x.cfg \
        -c "program blinky.elf verify reset exit"
```

## Notes

- No clock setup: runs on reset-default HSI. The PLL (up to 480 MHz) is a later
  step once we care about performance.
- RAM is DTCM only. The H7's other RAMs (AXI SRAM @ 0x24000000, D2/D3 SRAM)
  come into play when we need more than 128 KB or DMA-accessible buffers.
- IRQ vectors beyond the core exceptions are omitted — add them when a
  peripheral needs an interrupt.
