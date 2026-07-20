#!/usr/bin/env bash
# Build, flash, and then open the serial monitor so you see the boot log.
# Press Ctrl-] to exit the monitor.  Board: Seeed XIAO ESP32-S3 Sense.
set -euo pipefail
cd "$(dirname "$0")"
# shellcheck source=/dev/null
source .espenv.sh
idf.py "${IDF_ARGS[@]}" -p "$ESP_PORT" flash monitor
