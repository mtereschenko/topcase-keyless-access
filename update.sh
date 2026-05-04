#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
OTA_PUSH_PASSWORD="${OTA_PUSH_PASSWORD:-CHANGE_ME_OTA_PUSH_PASSWORD}"

python "$HOME/Library/Arduino15/packages/esp32/hardware/esp32/3.3.8/tools/espota.py" \
  -i 192.168.4.1 \
  -p 3232 \
  -a "$OTA_PUSH_PASSWORD" \
  -f "$SCRIPT_DIR/sketch_apr16a.ino.bin"
