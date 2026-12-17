#!/usr/bin/env bash
# Live-device smoke test — hits the real HeatSync over HTTP using an
# API bearer token. Catches the bug class that the preview-side smoke
# test can't see: things only the real bus broadcasts (DHW values,
# disinfection settings, productCapaKw etc.) and write paths that
# actually publish_request to the protocol.
#
# Usage:
#   ./scripts/live-smoke.sh
#   HEATSYNC_HOST=192.168.1.121 ./scripts/live-smoke.sh
#
# Token comes from $HEATSYNC_TOKEN, ~/.heatsync-token (chmod 600),
# or the first arg. Generated via Settings → API token on the device.
#
# Exit 0: all assertions passed.
# Exit 1: an assertion failed (output shows which).
# Exit 2: setup problem (token missing, device unreachable).

set -euo pipefail

HOST="${HEATSYNC_HOST:-heatsync.local}"
TOKEN="${HEATSYNC_TOKEN:-}"
[ -z "$TOKEN" ] && [ -f "$HOME/.heatsync-token" ] && TOKEN="$(cat "$HOME/.heatsync-token")"
[ -z "$TOKEN" ] && [ -n "${1:-}" ] && TOKEN="$1"
if [ -z "$TOKEN" ]; then
  echo "ERROR: no API token. Set HEATSYNC_TOKEN, write ~/.heatsync-token, or pass as arg 1." >&2
  echo "Generate one at: http://${HOST}/config → API token → Generate" >&2
  exit 2
fi

echo "[smoke] host=$HOST  token=${TOKEN:0:8}…"

# Reachability first — if the device is offline (Tailscale dropped,
# rebooting, etc.) we get a clearer message than a generic curl fail.
if ! curl -s -o /dev/null --max-time 5 "http://${HOST}/login"; then
  echo "ERROR: ${HOST} not reachable. Check network / Tailscale." >&2
  exit 2
fi

# Token auth + structural shape on /api/live.
echo "[smoke] /api/live (auth + structure)"
python3 - <<PY
import json, sys, urllib.request
req = urllib.request.Request("http://${HOST}/api/live",
    headers={"Authorization": "Bearer ${TOKEN}"})
with urllib.request.urlopen(req, timeout=5) as r:
    j = json.load(r)
assert "devices" in j, "no devices array"
indoor = next((d for d in j["devices"] if d.get("type")=="indoor"), None)
outdoor = next((d for d in j["devices"] if d.get("type")=="outdoor"), None)
assert indoor,  "no indoor device on the bus"
assert outdoor, "no outdoor device on the bus"
# Phase A surfacing — the FSV poll should have at least the enable bit
# from the wired remote by now (fsvPoller cycles ~once a minute).
must_be_set = ["dhwTarget", "tankTemp", "disinfectionEnabled"]
missing = [k for k in must_be_set if indoor.get(k) is None]
if missing:
    print(f"  ⚠ indoor fields not seen yet: {missing} — try again in 30 s")
else:
    print(f"  ✓ indoor: dhw={indoor['dhwTarget']:.0f}° tank={indoor['tankTemp']:.1f}°"
          f" disinfect={indoor['disinfectionEnabled']} day={indoor['disinfectionDay']}"
          f" h={indoor['disinfectionHour']:02d}:00 tgt={indoor['disinfectionTargetC']:.0f}°"
          f" dur={indoor['disinfectionDurationMin']} min")
PY

# Token-required endpoints.
echo "[smoke] /api/config + /api/cost/status + /api/energy/daily"
for ep in /api/config /api/cost/status /api/energy/daily /api/schedule/heating /api/events/persisted; do
  http=$(curl -s -o /dev/null -w "%{http_code}" \
    -H "Authorization: Bearer $TOKEN" --max-time 5 "http://${HOST}${ep}")
  if [ "$http" = "200" ]; then
    echo "  ✓ $ep  $http"
  else
    echo "  ✗ $ep  $http"
    exit 1
  fi
done

# Bounds-check on /api/control/legionella — must reject obvious bad
# values without touching the bus.
echo "[smoke] /api/control/legionella bounds"
for q in "targetC=99|out of range" "durationMin=120|out of range" "day=99|out of range"; do
  query="${q%%|*}"
  expect="${q##*|}"
  body=$(curl -s -H "Authorization: Bearer $TOKEN" --max-time 5 \
    -X POST "http://${HOST}/api/control/legionella?${query}")
  if echo "$body" | grep -q "$expect"; then
    echo "  ✓ ${query}  rejected"
  else
    echo "  ✗ ${query}  unexpected: $body"
    exit 1
  fi
done

# Bounds-check on /api/control/heating-curve — same shape, more inputs.
# Each pair is "<query>|<expected substring in 400 response>". The
# cross-field check (ambMax >= ambMin) only fires when both pass their
# own ranges, hence ambMax=0 / ambMin=0 (both in-range, inverted pair).
echo "[smoke] /api/control/heating-curve bounds"
for q in \
    "ambMax=99|out of range" \
    "ambMin=99|out of range" \
    "flowMax=99&type=1|out of range" \
    "flowMin=5&type=1|out of range" \
    "type=3|type must be" \
    "flowMax=20&flowMin=30&type=1|must be greater" \
; do
  query="${q%%|*}"
  expect="${q##*|}"
  body=$(curl -s -H "Authorization: Bearer $TOKEN" --max-time 5 \
    -X POST "http://${HOST}/api/control/heating-curve?${query}")
  if echo "$body" | grep -q "$expect"; then
    echo "  ✓ ${query}  rejected"
  else
    echo "  ✗ ${query}  unexpected: $body"
    exit 1
  fi
done

# Weather endpoints — only assert shape, not freshness. Forecast may
# be invalid on a fresh boot (location not set) or while the device
# is still fetching — both are valid states.
echo "[smoke] /api/weather"
python3 - <<PY
import json, urllib.request, sys
req = urllib.request.Request("http://${HOST}/api/weather",
    headers={"Authorization": "Bearer ${TOKEN}"})
with urllib.request.urlopen(req, timeout=5) as r:
    j = json.load(r)
for k in ("valid", "lat", "lon", "hourly"):
    assert k in j, f"missing key {k}"
if j["valid"]:
    assert isinstance(j["hourly"], list) and len(j["hourly"]) > 0, "hourly empty despite valid"
    vs = [v for v in j["hourly"] if v is not None]
    lo = min(vs); hi = max(vs)
    assert -60 < lo and hi < 60, "implausible temp range"
    label = j.get("place") or ("%.2f,%.2f" % (j["lat"], j["lon"]))
    print("  OK %dh forecast for %s: min %.1f max %.1f" % (len(j["hourly"]), label, lo, hi))
else:
    print("  WARN weather not configured (lat=%s)" % j["lat"])
PY

# Unauth probe — make sure the protected endpoints actually require
# auth. Run the same /api/live without a token; expect 401 or 302.
echo "[smoke] unauth /api/live should 401"
http=$(curl -s -o /dev/null -w "%{http_code}" --max-time 5 "http://${HOST}/api/live")
if [ "$http" = "401" ] || [ "$http" = "302" ]; then
  echo "  ✓ unauth correctly rejected ($http)"
else
  echo "  ✗ unauth got $http — SECURITY REGRESSION, /api/live is open"
  exit 1
fi

echo
echo "All live smoke checks passed."
