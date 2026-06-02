#!/usr/bin/env bash
# Install the bare-metal ARM toolchain + flashing tools for the NUCLEO-H753ZI
# on Fedora (aarch64 / Asahi). Uses sudo; run it directly:
#
#   ./nucleo-h753zi/scripts/install-toolchain.sh
#
# Everything here is a native aarch64 package from the Fedora repos — no x86
# emulation, no official ST GUI tools.

set -euo pipefail

pkgs=(
  arm-none-eabi-gcc-cs        # C cross-compiler (GCC 15.x, arm-none-eabi)
  arm-none-eabi-gcc-cs-c++    # C++ cross-compiler
  arm-none-eabi-newlib        # freestanding libc (newlib + newlib-nano)
  stlink                      # st-flash / st-info — on-board ST-LINK
  openocd                     # flashing + gdb-server debug
  dfu-util                    # flash via STM32 system USB bootloader
  cmake ninja-build           # build system
)

echo "==> Installing: ${pkgs[*]}"
sudo dnf install -y "${pkgs[@]}"

echo
echo "==> Versions:"
arm-none-eabi-gcc --version | head -1
arm-none-eabi-g++ --version | head -1
st-flash --version 2>&1 | head -1 || true
openocd --version 2>&1 | head -1 || true

echo
echo "Done. Cortex-M7 (STM32H753ZI) flags:"
echo "  -mcpu=cortex-m7 -mthumb -mfpu=fpv5-d16 -mfloat-abi=hard"
echo
echo "A source-level debugger (arm-none-eabi-gdb) is not in the Fedora repos —"
echo "use gdb-multiarch, the Arm GNU Toolchain tarball's gdb, or probe-rs (cargo)."
