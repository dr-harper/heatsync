#!/usr/bin/env bash
# Install NimBLE-Arduino at a specific master-branch commit, pinned by
# SHA so the toolchain is reproducible across machines and across
# library-manager refreshes.
#
# Why master and not a tagged release? See ADR-008 phase 3a
# "Status update (2026-06-04)". On Arduino-ESP32 3.3.8 the released
# NimBLE 2.5.0 (Apr 2026) had a task-notification race condition that
# manifested as a WebServer hang AND a Core 1 IllegalInstruction
# panic. The fix landed on master as commit c2fd9c76 ("Replace task
# notifications with semaphores to avoid conflicts") on 2026-04-24,
# after the 2.5.0 tag. This script installs the master HEAD known to
# work for us, by SHA.
#
# Re-run any time arduino-cli lib upgrade has clobbered the install,
# or when bringing up a new dev machine.
#
# Usage:
#   scripts/install-nimble-master.sh            # default pin
#   scripts/install-nimble-master.sh <sha>      # override pin
#
# To return to the upstream tagged release once h2zero ships the fix:
#   arduino-cli lib install NimBLE-Arduino@2.5.1  # or whatever
# (with the .bak-* backup also clearable from ~/Documents/Arduino/libraries/)
set -euo pipefail

# Pinned commit — h2zero/NimBLE-Arduino master HEAD as of 2026-06-04.
# Move forward deliberately; do not float on master HEAD.
DEFAULT_PIN="51d99b37"
PIN="${1:-$DEFAULT_PIN}"

LIBS_DIR="${ARDUINO_LIBRARIES_DIR:-$HOME/Documents/Arduino/libraries}"
INSTALL="$LIBS_DIR/NimBLE-Arduino"

if [ ! -d "$LIBS_DIR" ]; then
  echo "[nimble-pin] no Arduino libraries dir at $LIBS_DIR — set ARDUINO_LIBRARIES_DIR" >&2
  exit 1
fi

# Back up whatever is there now (only on first run — don't overwrite
# the long-term backup with the working master install).
if [ -d "$INSTALL" ] && [ ! -e "${INSTALL}.bak" ]; then
  mv "$INSTALL" "${INSTALL}.bak"
  echo "[nimble-pin] backed up existing install → ${INSTALL}.bak"
elif [ -d "$INSTALL" ]; then
  rm -rf "$INSTALL"
fi

# Clone shallow at the target SHA. We use a temp dir + cp to keep .git
# out of the install (arduino-cli scans the libraries dir and an extra
# .git per library slows it down significantly).
TMP=$(mktemp -d -t nimble-master)
trap 'rm -rf "$TMP"' EXIT
git clone --quiet https://github.com/h2zero/NimBLE-Arduino "$TMP/repo"
git -C "$TMP/repo" checkout --quiet "$PIN"
RESOLVED=$(git -C "$TMP/repo" rev-parse --short HEAD)
mkdir -p "$INSTALL"
# Copy everything except .git
( cd "$TMP/repo" && find . -mindepth 1 -maxdepth 1 ! -name .git -print0 \
    | xargs -0 -J '{}' cp -R '{}' "$INSTALL/" )

# Master removes library.properties to discourage PlatformIO picking up
# unstable code. arduino-cli's library scanner does want it though, so
# we synthesise a minimal one with a version string that makes clear
# this isn't a tagged release.
cat > "$INSTALL/library.properties" << EOF
name=NimBLE-Arduino
version=2.5.0+master.$RESOLVED
sentence=NimBLE-Arduino pinned at master HEAD ($RESOLVED) for Arduino-ESP32 3.3.x compatibility
paragraph=Installed by scripts/install-nimble-master.sh. See ADR-008 phase 3a for why this isn't 2.5.0.
url=https://github.com/h2zero/NimBLE-Arduino/commit/$RESOLVED
architectures=esp32
includes=NimBLEDevice.h
EOF

echo "[nimble-pin] installed $RESOLVED to $INSTALL"
