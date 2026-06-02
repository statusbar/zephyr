#!/usr/bin/env bash
# Download a firmware image to the NUCLEO-H753ZI over USB, using the board's
# on-board ST-LINK/V2-1. No external power or jumpers needed — just the USB
# cable to the ST-LINK (CN1) port.
#
#   ./flash.sh [image.bin]      # default: blinky.bin
#
# Uses st-flash (Fedora package: stlink). If you get a permission error, the
# stlink udev rules may not be active yet — replug the board, or run with sudo.
#
# OpenOCD alternative (also USB, gives a gdb server too):
#   openocd -f interface/stlink.cfg -f target/stm32h7x.cfg \
#           -c "program blinky.elf verify reset exit"

set -euo pipefail

BIN="${1:-blinky.bin}"
FLASH_BASE=0x08000000   # start of STM32H7 internal flash (bank 1)

if [ ! -f "$BIN" ]; then
  echo "error: no such image '$BIN' — run 'make' first" >&2
  exit 1
fi

if ! command -v st-flash >/dev/null 2>&1; then
  echo "error: st-flash not found — 'sudo dnf install stlink'" >&2
  exit 1
fi

echo "==> Probing ST-LINK:"
st-info --probe || {
  echo "   (no probe — is the board plugged into the ST-LINK USB port?)" >&2
  exit 1
}

echo "==> Writing $BIN to $FLASH_BASE and resetting:"
st-flash --reset write "$BIN" "$FLASH_BASE"
echo "==> Done. The user LEDs (LD1 green / LD3 red) should be blinking."
