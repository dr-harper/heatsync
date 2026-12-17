#!/usr/bin/env bash
# Decode a coredump pulled from /api/coredump into a human-readable
# (and agent-readable) backtrace.
#
# Usage:
#
#   # 1. Pull the dump off the device:
#   curl -sH "Authorization: Bearer $(cat ~/.heatsync-token)" \
#       http://heatsync.local/api/coredump \
#       -o /tmp/heatsync-coredump.elf
#
#   # 2. Decode (auto-locates the matching .elf via build cache):
#   ./scripts/decode-coredump.sh /tmp/heatsync-coredump.elf
#
# The decoded output is the call stack at the moment of panic, plus
# register state. With this an agent can typically pinpoint the crash
# in a single round-trip — "carbon::performFetch at line 142" etc.
#
# Prerequisites:
#   - esp-coredump python package: `pip install esp-coredump`
#   - The firmware .elf from the SAME build that produced the dump.
#     arduino-cli puts it in `~/Library/Caches/arduino/sketches/<hash>/`
#     — this script auto-locates the most recent one.
#   - xtensa-esp32s3-elf-gdb. Ships with Arduino-ESP32 3.3.x under
#     `~/Library/Arduino15/packages/esp32/tools/xtensa-esp-elf-gdb`.
#
# macOS caveat (2026-06-19): the default xtensa-esp32s3-elf-gdb (the
# Python-3.12-embedded build shipped with Arduino-ESP32 3.3.9) crashes
# immediately on macOS 25.x with "Fatal signal: Abort trap: 6" — the
# embedded Python's _Py_Initialize fails under Rosetta. WORKAROUND:
# this script now selects the `-no-python` GDB variant from the same
# toolchain dir, which runs cleanly. esp-coredump handles FreeRTOS
# task awareness in its own Python regardless. Per-task backtraces
# are still "?? ()" without IDF FreeRTOS GDB scripts, but the panic
# reason + crashed task name + register state + memory regions all
# resolve correctly — enough to attack most crash classes.
#
# Exits 0 on success, non-zero with explanation on failure.

set -euo pipefail

DUMP_PATH="${1:-}"
if [[ -z "$DUMP_PATH" ]]; then
  echo "usage: $0 <path-to-coredump.elf>" >&2
  exit 1
fi
if [[ ! -f "$DUMP_PATH" ]]; then
  echo "error: dump file not found: $DUMP_PATH" >&2
  exit 1
fi

REPO_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$REPO_ROOT"

# Locate espcoredump.py — ships with ESP-IDF. The Arduino-ESP32 toolchain
# embeds it under the platform install, but it's also in any standalone
# IDF checkout.
ESPCOREDUMP=""
for CAND in \
  "$HOME/Library/Arduino15/packages/esp32/hardware/esp32/3.3.9/tools/esptool/espcoredump.py" \
  "$HOME/esp/esp-idf/components/espcoredump/espcoredump.py" \
  "$HOME/Code/esp32-arduino-lib-builder/esp-idf/components/espcoredump/espcoredump.py" \
  ; do
  if [[ -f "$CAND" ]]; then
    ESPCOREDUMP="$CAND"
    break
  fi
done
# Last-resort search
if [[ -z "$ESPCOREDUMP" ]]; then
  ESPCOREDUMP=$(find ~ -name "espcoredump.py" 2>/dev/null | head -1 || true)
fi
if [[ -z "$ESPCOREDUMP" ]]; then
  echo "error: can't find espcoredump.py. Install ESP-IDF or check Arduino-ESP32 install path." >&2
  exit 2
fi

# Find the matching .elf. The dump filename from the device looks like
# `heatsync-coredump-0.9.1-69-gXXXXX-dirty.elf` — that gives us the
# git-describe of the firmware that produced it.
DUMP_BASENAME=$(basename "$DUMP_PATH")
FW_VERSION=$(echo "$DUMP_BASENAME" | sed -nE 's/^heatsync-coredump-(.+)\.elf$/\1/p')

ELF_PATH=""
if [[ -n "$FW_VERSION" ]]; then
  # Try the build cache keyed by firmware version.
  CACHED="build/elf-cache/samsung_controller-$FW_VERSION.elf"
  if [[ -f "$CACHED" ]]; then
    ELF_PATH="$CACHED"
  fi
fi

if [[ -z "$ELF_PATH" ]]; then
  # Prefer build/last-flashed/ — pinned by `build.sh upload` so it's the
  # exact ELF that's running on the device, immune to arduino-cli cache
  # churn from subsequent verify-compiles. Without this, a single
  # `./build.sh build` between crash and decode silently breaks the
  # pairing (see incident 2026-06-23 — lost the v112 crash dump).
  if [[ -f build/last-flashed/samsung_controller.ino.elf ]]; then
    ELF_PATH="build/last-flashed/samsung_controller.ino.elf"
  fi
fi

if [[ -z "$ELF_PATH" ]]; then
  # Last-resort fallback: most recently modified ELF in arduino-cli's
  # sketch cache. Only correct if no compile happened between flash and
  # now — which is fragile, hence the warning printed below.
  SEARCH_DIRS=("$HOME/Library/Caches/arduino/sketches")
  [[ -d build ]] && SEARCH_DIRS+=(build)
  ELF_PATH=$(find "${SEARCH_DIRS[@]}" \
    -name "samsung_controller*.elf" -print 2>/dev/null \
    | xargs -I{} stat -f "%m %N" {} 2>/dev/null \
    | sort -rn | head -1 | cut -d' ' -f2- || true)
  if [[ -n "$ELF_PATH" ]]; then
    echo "WARN: falling back to Arduino cache ELF ($ELF_PATH)." >&2
    echo "      May not match the running firmware if compile-checks have happened" >&2
    echo "      since the flash. Run ./build.sh upload to refresh build/last-flashed/." >&2
  fi
fi

if [[ -z "$ELF_PATH" || ! -f "$ELF_PATH" ]]; then
  echo "error: no firmware .elf found." >&2
  echo "  Expected (firmware version from dump): build/elf-cache/samsung_controller-${FW_VERSION:-?}.elf" >&2
  echo "  Or any recent build: build/**/samsung_controller.ino.elf" >&2
  echo "  Hint: re-run ./build.sh build at the matching commit to regenerate." >&2
  exit 3
fi

echo "Using espcoredump: $ESPCOREDUMP"
echo "Using firmware elf: $ELF_PATH"
if [[ -n "$FW_VERSION" ]]; then
  echo "Firmware version:   $FW_VERSION"
fi

# Find xtensa GDB — espcoredump uses it for register/memory queries.
# On macOS the default `xtensa-esp32s3-elf-gdb` (python-embedded) aborts
# at startup, so we prefer the bundled `-no-python` variant which is in
# the same toolchain dir. esp-coredump's own Python drives FreeRTOS
# task awareness, so we don't lose much by skipping the embedded Python.
GDB_BIN=""
# Try -no-python first (works on macOS arm64), then fall back to the
# default. Sort -r picks the highest toolchain version when multiple
# are installed.
for CAND in \
  $(find "$HOME/Library/Arduino15/packages/esp32/tools/xtensa-esp-elf-gdb" \
       -name "xtensa-esp-elf-gdb-no-python" 2>/dev/null | sort -r) \
  $(find "$HOME/Library/Arduino15/packages/esp32/tools/xtensa-esp-elf-gdb" \
       -name "xtensa-esp32s3-elf-gdb" 2>/dev/null | sort -r) \
  ; do
  if [[ -x "$CAND" ]]; then
    GDB_BIN="$CAND"
    break
  fi
done
if [[ -z "$GDB_BIN" ]]; then
  echo "WARN: xtensa-esp32s3-elf-gdb not found — backtrace will be addresses-only" >&2
fi
echo "Using gdb:          ${GDB_BIN:-<not found>}"
echo

# Decode. --core-format=raw correctly skips the 20-byte IDF partition
# header that wraps the ELF coredump (newer IDFs add it for CRC/version
# tracking; espcoredump auto-strips it in raw mode).
#
# --gdb is passed to info_corefile (NOT the top-level parser) so we pin
# the no-python variant. Without this, esp-coredump finds the broken
# default xtensa-esp32s3-elf-gdb on PATH and BrokenPipes mid-decode.
#
# We prefer the standalone `esp-coredump` CLI when it's installed
# (newer, fewer surprises). Falls back to the bundled espcoredump.py.
GDB_ARGS=()
[[ -n "$GDB_BIN" ]] && GDB_ARGS=(--gdb "$GDB_BIN")

if command -v esp-coredump >/dev/null 2>&1; then
  esp-coredump --chip esp32s3 --gdb-timeout-sec 30 \
    info_corefile "${GDB_ARGS[@]}" --core-format=raw \
    --core "$DUMP_PATH" "$ELF_PATH"
else
  python3 "$ESPCOREDUMP" --chip esp32s3 --gdb-timeout-sec 30 \
    info_corefile "${GDB_ARGS[@]}" --core-format=raw \
    --core "$DUMP_PATH" "$ELF_PATH"
fi
