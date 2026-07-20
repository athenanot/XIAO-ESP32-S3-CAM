#!/usr/bin/env bash
# Compile the firmware (no flashing). The first build also fetches the
# esp32-camera / mdns managed components and may take a few minutes.
# Board: Seeed XIAO ESP32-S3 Sense.
set -euo pipefail
cd "$(dirname "$0")"
# shellcheck source=/dev/null
source .espenv.sh
idf.py "${IDF_ARGS[@]}" build
