#!/usr/bin/env bash
# Open the serial monitor to watch the board's log output.
# Press Ctrl-] to exit.  Board: Seeed XIAO ESP32-S3 Sense.
set -euo pipefail
cd "$(dirname "$0")"
# shellcheck source=/dev/null
source .espenv.sh
idf.py "${IDF_ARGS[@]}" -p "$ESP_PORT" monitor
