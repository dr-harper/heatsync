#!/usr/bin/env bash
# Headless-Chrome smoke test for every UI page.
#
# Why: extract.py catches *parse-time* breakage in our PROGMEM strings,
# but the bug class that hurts us — JS that throws inside a setTimeout
# or async refresh() — leaves the markup valid but the page blank.
#
# What it does:
#   1. Extracts preview/dist/ from the current C++ source
#   2. Starts preview/serve.py on a free port
#   3. For each route, runs headless Chrome with --dump-dom + virtual
#      time budget, then asserts an expected marker is present in the
#      rendered DOM. Markers are picked so they only appear AFTER the
#      page's JS has populated its main container.
#
# Exits non-zero on any missing marker. Designed to run in CI on every
# push — would have caught the /hot-water render bug from commit cff09a7.
#
# Usage: ./scripts/smoke-test.sh

set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
PORT="${PORT:-8091}"

# Auto-detect Chromium (mirror screenshots.sh — same logic, lifted).
detect_chrome() {
  local mac_chrome="/Applications/Google Chrome.app/Contents/MacOS/Google Chrome"
  if [ -x "$mac_chrome" ]; then echo "$mac_chrome"; return; fi
  for candidate in google-chrome-stable google-chrome chromium chromium-browser; do
    if command -v "$candidate" >/dev/null 2>&1; then
      command -v "$candidate"; return
    fi
  done
  echo "ERROR: no Chromium found. Install one of: google-chrome, chromium." >&2
  exit 1
}
CHROME="$(detect_chrome)"
echo "[chrome] $CHROME"

echo "[1/3] Extracting HTML/CSS/JS from C++ source"
python3 "$ROOT/preview/extract.py" >/dev/null

echo "[2/3] Starting preview server on port ${PORT}"
# Kill anything on the port — twice if needed (first SIGTERM, then
# SIGKILL — Python's HTTPServer occasionally leaves the socket in
# TIME_WAIT and can't rebind cleanly otherwise).
for sig in TERM KILL; do
  if command -v lsof >/dev/null 2>&1; then
    lsof -ti tcp:$PORT 2>/dev/null | xargs -r kill -$sig 2>/dev/null || true
  fi
  pkill -$sig -f "serve.py $PORT" 2>/dev/null || true
  sleep 0.4
done
python3 "$ROOT/preview/serve.py" $PORT > /tmp/heatsync-smoke.log 2>&1 &
SERVER_PID=$!
trap "kill $SERVER_PID 2>/dev/null || true; pkill -f 'serve.py $PORT' 2>/dev/null || true" EXIT

# Wait for the server to actually bind and start responding. Fail fast
# if it crashed (typical reason: port still held → port-bind exception).
ready=0
for i in 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15; do
  if curl -s -f -o /dev/null "http://localhost:$PORT/?demo=1"; then ready=1; break; fi
  sleep 0.4
done
if [ "$ready" -ne 1 ]; then
  echo "ERROR: preview server didn't come up — see /tmp/heatsync-smoke.log" >&2
  tail -5 /tmp/heatsync-smoke.log >&2 || true
  exit 1
fi

# `route|name|marker` — marker MUST be content that only appears inside
# the main dynamic container *after* the page's JS has finished render().
# A marker that's in the static page header would pass even when render()
# throws and leaves the body blank — exactly the bug class we're trying
# to catch.
PAGES=(
  # Pages that render dynamic content into a known container — marker
  # is content from /api/live (demo shim), so its presence is proof
  # that refresh() ran to completion.
  "/?demo=1|home|today-panel"
  "/heating?demo=1|heating|What the heat pump is trying"
  "/hot-water?demo=1|hot-water|heat pump only"
  "/schedule?demo=1|schedule|Add block"
  "/diagnostics?demo=1|diagnostics|Heating water"
  "/sniffer?demo=1|sniffer|tank temp"
  "/system?demo=1|system|Uptime"
  # Pages whose body is mostly static — but still proves the head /
  # nav / brand markup landed.
  "/config?demo=1|config|Sign out"
  # /config/general is the pre-v0.9.0 URL; the server 301s it to
  # /config/device and the preview server mirrors that by serving the
  # same page directly (see preview/serve.py). "MQTT broker" was this
  # page's own content before the IA split moved Home Assistant/MQTT
  # settings to their own /config/home-assistant page — it's never
  # been on /config/device and this check has been silently vacuous
  # since. Marker below is config_device.cpp's own hero-sub text.
  "/config/general?demo=1|config-general|installer-level tuning"
  # /fsv removed in v0.8.11; reference table now on docs site.
  "/faults?demo=1|faults|plain English"
  "/insights?demo=1|insights|heat-loss coefficient"
  "/update?demo=1|update|firmware"
  "/login|login|See the demo"
  "/portal|portal|Heat-pump bus"
  "/wizard?demo=1|wizard|F1/F2"
  "/ble?demo=1|ble|Bluetooth"
)

echo "[3/3] Checking ${#PAGES[@]} pages"
FAIL=0
for entry in "${PAGES[@]}"; do
  IFS='|' read -r route name marker <<< "$entry"
  url="http://localhost:$PORT$route"
  # --virtual-time-budget gives the page's setTimeout / setInterval a
  # chance to run before the DOM is dumped.
  dom=$("$CHROME" \
    --headless=new \
    --no-default-browser-check \
    --no-first-run \
    --disable-gpu \
    --no-sandbox \
    --disable-dev-shm-usage \
    --virtual-time-budget=2500 \
    --dump-dom \
    "$url" 2>/dev/null)
  # Strip <script> blocks first — template literals inside them contain
  # the same strings we use as markers, so the raw dump would match
  # even when render() never ran. We only care about *visible* DOM.
  rendered=$(echo "$dom" | python3 -c "
import sys, re
s = sys.stdin.read()
s = re.sub(r'<script[^>]*>.*?</script>', '', s, flags=re.S)
sys.stdout.write(s)
")
  if echo "$rendered" | grep -qF "$marker"; then
    echo "  ✓ $name  ($route)"
  else
    echo "  ✗ $name  ($route)  — missing marker: ${marker}"
    FAIL=1
  fi
done

if [ "$FAIL" -ne 0 ]; then
  echo
  echo "One or more pages didn't render their expected content." >&2
  echo "Check /tmp/heatsync-smoke.log for the preview server's output." >&2
  exit 1
fi

echo
echo "All pages rendered."
