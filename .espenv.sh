#!/usr/bin/env bash
# Shared helper sourced by build.sh / flash.sh / monitor.sh.
# Activates ESP-IDF and auto-detects the serial port.  Board: XIAO ESP32-S3 Sense.

PROJECT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"

# An ESP-IDF install is usable only if export.sh AND an installed toolchain
# (python venv under its tools dir) are both present. Cloning ESP-IDF alone is
# not enough — that's what leaves you without a `python` on PATH.
_idf_complete() {   # $1 = esp-idf dir   $2 = tools dir
    [ -f "$1/export.sh" ] && ls "$2"/python_env/*/bin/python >/dev/null 2>&1
}

# Resolve which ESP-IDF to use, in priority order:
#   1. explicit $IDF_DIR (+ $IDF_TOOLS_PATH) from the environment
#   2. this project's ./packages (if its toolchain is installed)
#   3. a sibling project's ./packages (share one install across projects) —
#      lets this project reuse the ESP-IDF already installed next door, e.g.
#      ../XIAO-ESP32-S3/packages.
_resolve_idf() {
    local pkg="${PACKAGES_DIR:-$PROJECT_DIR/packages}"
    if [ -n "${IDF_DIR:-}" ] && _idf_complete "$IDF_DIR" "${IDF_TOOLS_PATH:-$IDF_DIR/../tools}"; then
        export IDF_TOOLS_PATH="${IDF_TOOLS_PATH:-$IDF_DIR/../tools}"; return 0
    fi
    if _idf_complete "$pkg/esp-idf" "$pkg/tools"; then
        IDF_DIR="$pkg/esp-idf"; export IDF_TOOLS_PATH="$pkg/tools"; return 0
    fi
    local sib
    for sib in "$PROJECT_DIR"/../*/packages; do
        if _idf_complete "$sib/esp-idf" "$sib/tools"; then
            IDF_DIR="$(cd "$sib/esp-idf" && pwd)"
            export IDF_TOOLS_PATH="$(cd "$sib/tools" && pwd)"
            echo "Reusing ESP-IDF toolchain from $IDF_DIR"
            return 0
        fi
    done
    return 1
}

if ! _resolve_idf; then
    echo "No fully-installed ESP-IDF found. Run ./install.sh first" >&2
    echo "(or set IDF_DIR + IDF_TOOLS_PATH to an existing install)." >&2
    exit 1
fi

# Bring idf.py, the toolchain, and the Python env into this shell.
# shellcheck disable=SC1091
. "$IDF_DIR/export.sh" >/dev/null

# Reusing a sibling ESP-IDF only gives us its checkout; the Xtensa toolchain for
# the ESP32-S3 may not be installed there yet. Make sure it is.
if ! command -v xtensa-esp32s3-elf-gcc >/dev/null 2>&1; then
    echo "The ESP32-S3 (Xtensa) toolchain isn't installed for this ESP-IDF." >&2
    echo "Installing it now:  \$IDF_DIR/install.sh esp32s3" >&2
    "$IDF_DIR/install.sh" esp32s3
    # shellcheck disable=SC1091
    . "$IDF_DIR/export.sh" >/dev/null
fi

# Auto-detect the board's serial port unless the user forced one via $PORT.
detect_port() {
    if [ -n "${PORT:-}" ]; then echo "$PORT"; return; fi
    local p
    # Native USB (ESP32-S3 USB-Serial-JTAG) first, then any UART bridge.
    for p in /dev/ttyACM* /dev/ttyUSB* \
             /dev/cu.usbmodem* /dev/cu.usbserial* /dev/cu.wchusbserial*; do
        [ -e "$p" ] && { echo "$p"; return; }
    done
    echo ""   # nothing found
}

ESP_PORT="$(detect_port)"
if [ -z "$ESP_PORT" ]; then
    echo "No ESP32 serial port found. Plug the board in via USB-C," >&2
    echo "or set PORT=/dev/… explicitly." >&2
    exit 1
fi
echo "Using serial port: $ESP_PORT"

# Expanded before the idf.py subcommand in each script (room for extra flags).
IDF_ARGS=()
