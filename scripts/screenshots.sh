#!/usr/bin/env bash
# Capture demo-mode screenshots of every HeatSync UI page for the docs site.
#
# Pipeline:
#   1. preview/extract.py rebuilds preview/dist/ from the C++ source
#   2. preview/serve.py serves it at localhost:8090
#   3. Headless Chrome screenshots each route at ?demo=1
#   4. PNGs land in site/src/assets/screenshots/
#
# Re-run any time the UI changes — docs pictures stay in sync without
# needing the device on the bench.
#
# Usage: ./scripts/screenshots.sh

set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
OUT="$ROOT/site/src/assets/screenshots"
PORT=8090

# Auto-detect a headless-capable Chromium. macOS dev box vs. Linux CI.
detect_chrome() {
  local mac_chrome="/Applications/Google Chrome.app/Contents/MacOS/Google Chrome"
  if [ -x "$mac_chrome" ]; then echo "$mac_chrome"; return; fi
  for candidate in google-chrome-stable google-chrome chromium chromium-browser; do
    if command -v "$candidate" >/dev/null 2>&1; then
      command -v "$candidate"; return
    fi
  done
  echo "" >&2
  echo "ERROR: no Chromium found. Install one of: google-chrome, chromium." >&2
  exit 1
}
CHROME="$(detect_chrome)"
echo "[chrome] $CHROME"

# Mobile viewport — iPhone 14 logical resolution. HeatSync's primary
# surface is a phone (the on-wall thermostat use case), so the marketing
# screenshots should reflect that. Bottom-nav only appears below 720 px,
# and the responsive sidebar collapse triggers at 50 em — both relevant.
#
# Every shot captures exactly one phone-screen's worth (390 × 844, iPhone
# 14 viewport). Anything below the fold doesn't appear — that mirrors
# what a real user sees at first glance, and stops the marketing shots
# from sprawling into a 1700-tall column that no phone could display.
WIDTH=390
HEIGHT=844

mkdir -p "$OUT"

echo "[1/3] Extracting HTML/CSS/JS from C++ source"
python3 "$ROOT/preview/extract.py" >/dev/null

echo "[2/3] Starting preview server on port ${PORT}"
# Kill any previous instance on this port.
lsof -ti tcp:$PORT | xargs -r kill 2>/dev/null || true
python3 "$ROOT/preview/serve.py" $PORT > /tmp/heatsync-preview.log 2>&1 &
SERVER_PID=$!
trap "kill $SERVER_PID 2>/dev/null || true" EXIT

# Wait for the server to come up.
for i in 1 2 3 4 5; do
  if curl -s -o /dev/null "http://localhost:$PORT/?demo=1"; then break; fi
  sleep 0.4
done

shot() {
  local route="$1" name="$2" wait_ms="${3:-1200}" height="${4:-$HEIGHT}"
  echo "  → $name.png  ($route, ${WIDTH}x${height})"
  "$CHROME" \
    --headless=new \
    --hide-scrollbars \
    --no-default-browser-check \
    --no-first-run \
    --disable-gpu \
    --no-sandbox \
    --disable-dev-shm-usage \
    --window-size=$WIDTH,$height \
    --virtual-time-budget=$wait_ms \
    --screenshot="$OUT/$name.png" \
    "http://localhost:$PORT$route" \
    >/dev/null 2>&1
}

echo "[3/3] Capturing pages"
# Every URL gets `nochrome=1` alongside `demo=1`. nochrome suppresses
# two things — the docs-demo's sticky "Demo mode" yellow banner, and
# the dashboard's "Update available" hero banner. The marketing shots
# should look like the real device idling cleanly, not a docs-mock
# nagging about an update. The /config/firmware shot still shows the
# Update Available panel — that's the right place for it.
#
# All shots use the global 390 × 844 viewport (iPhone 14 screen). The
# wait_ms differs per page — dashboard takes longest because refresh()
# populates seven panels in sequence.
shot "/?demo=1&nochrome=1"                  dashboard            2200
shot "/heating?demo=1&nochrome=1"           heating              1800
shot "/hot-water?demo=1&nochrome=1"         hot-water            1800
shot "/schedule?demo=1&nochrome=1"          schedule             1500
shot "/insights?demo=1&nochrome=1"          insights             1800
shot "/faults?demo=1&nochrome=1"            faults               1500
shot "/diagnostics?demo=1&nochrome=1"       diagnostics          1500
# /fsv removed in v0.8.11 — reference table lives on docs.
shot "/sniffer?demo=1&nochrome=1"           sniffer              1500
# v0.8.0 Settings hub + subpages
shot "/config?demo=1&nochrome=1"               config               1500
shot "/config/general?demo=1&nochrome=1"       config-general       1800
shot "/config/firmware?demo=1&nochrome=1"      config-firmware      1500
shot "/config/sensors?demo=1&nochrome=1"       config-sensors       1500
shot "/config/device-info?demo=1&nochrome=1"   config-device-info   1500
shot "/login"                    login                700
shot "/portal"                   portal               700

echo
echo "Done. $(ls "$OUT" | wc -l | tr -d ' ') screenshots in site/src/assets/screenshots/"
