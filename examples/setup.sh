#!/usr/bin/env bash
# One-time Zephyr setup for the NUCLEO-H753ZI experiment on Fedora (aarch64).
# The Zephyr workspace (~1-2 GB) lives in ~/zephyrproject, OUTSIDE this repo.
#
# Host prerequisite (run once, needs sudo):
#   sudo dnf install -y dtc gperf python3-pip python3-devel
#
# Then run this script. It is safe to re-run (idempotent-ish).

set -euo pipefail

WS="${ZEPHYR_WS:-$HOME/zephyrproject}"
VENV="$WS/.venv"

echo "==> Workspace: $WS"
mkdir -p "$WS"

echo "==> Python venv + west"
[ -d "$VENV" ] || python3 -m venv "$VENV"
# shellcheck disable=SC1091
source "$VENV/bin/activate"
python -m pip install --upgrade pip >/dev/null
python -m pip install west

echo "==> west init + update (pulls Zephyr + modules — the big download)"
[ -e "$WS/.west/config" ] || west init "$WS"
cd "$WS"
west update
west zephyr-export

echo "==> Python requirements"
python -m pip install -r zephyr/scripts/requirements.txt

echo "==> Zephyr SDK (ARM toolchain only)"
west sdk install -t arm-zephyr-eabi

cat <<EOF

==> Done. Build + flash the minimal blinky:

  source $VENV/bin/activate
  cd $WS
  west build -b nucleo_h753zi zephyr/samples/basic/blinky
  west flash -r openocd
EOF
