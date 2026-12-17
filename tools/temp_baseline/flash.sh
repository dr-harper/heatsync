#!/usr/bin/env bash
# Flash the baseline thermal-test sketch onto the M5 Atom Lite.
# After the 15-min run, return to HeatSync firmware with:
#   cd ../..; ./build.sh upload
set -euo pipefail
cd "$(dirname "$0")"

PORT="$(arduino-cli board list 2>/dev/null \
        | awk '/usbserial|wchusbserial|cu\.usbmodem/ {print $1; exit}')"
if [ -z "$PORT" ]; then
    echo "No serial port detected. Plug in the ATOM and retry." >&2
    exit 1
fi
echo "[flash] using $PORT"

arduino-cli compile \
    --fqbn esp32:esp32:m5stack_atoms3 \
    --upload -p "$PORT" \
    "$(pwd)"
echo
echo "Flashed. Watch the serial output with:"
echo "  screen $PORT 115200"
echo "  (or: arduino-cli monitor -p $PORT -c baudrate=115200)"
