#!/usr/bin/env bash
#
# install.sh — one-shot toolchain installer for this XIAO ESP32-S3 Sense project.
#
# Installs everything needed to build & flash on Linux (apt-based) or macOS
# (Homebrew): system prerequisites, ESP-IDF, and the ESP32-S3 (Xtensa) toolchain.
#
#   ./install.sh
#
# Override the ESP-IDF version or install location if you like:
#   IDF_VERSION=v5.4.1 IDF_DIR=~/esp/esp-idf ./install.sh
#
# Tip: if a sibling project already has ESP-IDF under its ./packages, you can
# skip this and just run ./build.sh — .espenv.sh will reuse that install and
# add the ESP32-S3 toolchain automatically.
set -euo pipefail

# ---- Settings ------------------------------------------------------------
# Everything is kept self-contained under ./packages next to this script, so
# nothing pollutes your home directory and the whole project stays portable.
PROJECT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PACKAGES_DIR="${PACKAGES_DIR:-$PROJECT_DIR/packages}"

IDF_VERSION="${IDF_VERSION:-v5.4.1}"                    # ESP-IDF release
IDF_DIR="${IDF_DIR:-$PACKAGES_DIR/esp-idf}"            # where ESP-IDF is cloned
export IDF_TOOLS_PATH="${IDF_TOOLS_PATH:-$PACKAGES_DIR/tools}"  # compilers, etc.
TARGET="esp32s3"                                        # our chip

mkdir -p "$PACKAGES_DIR"

# ---- Pretty output -------------------------------------------------------
bold() { printf '\033[1m%s\033[0m\n' "$*"; }
info() { printf '\033[1;34m==>\033[0m %s\n' "$*"; }
ok()   { printf '\033[1;32m  ✓\033[0m %s\n' "$*"; }
warn() { printf '\033[1;33m  !\033[0m %s\n' "$*"; }

# ---- Detect OS -----------------------------------------------------------
OS="$(uname -s)"
info "Detected OS: $OS"

install_prereqs_linux() {
    info "Installing Linux prerequisites (needs sudo)…"
    sudo apt-get update
    sudo apt-get install -y \
        git wget flex bison gperf \
        python3 python3-pip python3-venv \
        cmake ninja-build ccache \
        libffi-dev libssl-dev dfu-util libusb-1.0-0
    ok "System packages installed."

    # Serial-port access without sudo.
    if ! id -nG "$USER" | grep -qw dialout; then
        info "Adding $USER to the 'dialout' group for serial access…"
        sudo usermod -aG dialout "$USER"
        warn "Log out and back in (or reboot) for group change to take effect."
    else
        ok "User already in 'dialout' group."
    fi
}

install_prereqs_macos() {
    info "Installing macOS prerequisites (Homebrew)…"
    if ! command -v brew >/dev/null 2>&1; then
        echo "Homebrew is required. Install it from https://brew.sh and re-run." >&2
        exit 1
    fi
    brew install cmake ninja dfu-util python3 git
    ok "System packages installed."
}

# ---- 1. System prerequisites --------------------------------------------
case "$OS" in
    Linux)  install_prereqs_linux ;;
    Darwin) install_prereqs_macos ;;
    *) echo "Unsupported OS: $OS (this script handles Linux and macOS)." >&2; exit 1 ;;
esac

# ---- 2. ESP-IDF ----------------------------------------------------------
if [ -d "$IDF_DIR/.git" ]; then
    ok "ESP-IDF already present at $IDF_DIR (skipping clone)."
else
    info "Cloning ESP-IDF $IDF_VERSION into $IDF_DIR (this is a large download)…"
    mkdir -p "$(dirname "$IDF_DIR")"
    if ! git clone --recursive --depth 1 --branch "$IDF_VERSION" \
            https://github.com/espressif/esp-idf.git "$IDF_DIR"; then
        warn "Tag $IDF_VERSION not found; falling back to release/${IDF_VERSION%.*} branch."
        git clone --recursive --depth 1 --branch "release/${IDF_VERSION%.*}" \
            https://github.com/espressif/esp-idf.git "$IDF_DIR"
    fi
    ok "ESP-IDF cloned."
fi

# ---- 3. Toolchain --------------------------------------------------------
info "Installing the $TARGET toolchain…"
"$IDF_DIR/install.sh" "$TARGET"
ok "Toolchain installed."

# ---- Done ----------------------------------------------------------------
bold ""
bold "✅  Installation complete."
echo
echo "Next steps:"
echo "  1. Make sure the Sense camera board is seated in the XIAO's back connector."
echo "  2. Build & flash & watch the log:   ./flash.sh"
echo "  3. Just watch serial output:        ./monitor.sh"
echo "  4. Open http://originsesp.local/ (or the hotspot 'Origins_ESP32', pwd"
echo "     12345678, at http://192.168.4.1/) to see the live video."
echo
echo "(On Linux, if this is your first install, log out/in once so serial"
echo " access without sudo takes effect.)"
