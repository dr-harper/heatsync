#!/usr/bin/env bash
# watch-crashes.sh — poll the live HeatSync for new coredumps and save
# them locally before the next crash overwrites them.
#
# The device only has space for ONE coredump on its dedicated partition.
# Each new panic overwrites the previous. If we don't grab a dump
# promptly we lose it — sometimes a hours-after-the-fact /api/coredump
# returns the dump we wanted, sometimes a fresh crash already clobbered
# it. This script eliminates that window: every 60 s, ask the device
# what's in its dump partition; if it's a new dump, save it to
# crashdumps/ with a matching ELF copy for later decode.
#
# Dedup is by (size, fwVersion) — never erase explicitly (would race
# a fresh crash arriving mid-fetch and lose data; device overwrites
# on next crash anyway).
#
# Usage:
#   ./scripts/watch-crashes.sh                   # foreground, default host
#   HEATSYNC_HOST=192.168.1.226 ./scripts/watch-crashes.sh
#   nohup ./scripts/watch-crashes.sh > /tmp/watch.log 2>&1 &   # background
#
# Stop:  Ctrl-C  or  kill <pid>
#
# Outputs (per captured crash):
#   crashdumps/<UTC>-<fwVersion>-<size>.bin       raw coredump
#   crashdumps/<UTC>-<fwVersion>-<size>.elf       paired firmware ELF
#                                                  (idempotent — re-uses
#                                                   existing copy if present)
#   crashdumps/<UTC>-<fwVersion>-<size>.diagnose.json
#                                                  /api/diagnose snapshot
#                                                  for heap/event context

set -uo pipefail   # no -e — we want the loop to keep going on transient errors

HOST="${HEATSYNC_HOST:-192.168.1.226}"
INTERVAL="${WATCH_INTERVAL_SEC:-60}"
TOKEN_FILE="${HEATSYNC_TOKEN_FILE:-$HOME/.heatsync-token}"
REPO_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
CRASHDIR="$REPO_ROOT/crashdumps"
STATE_FILE="$CRASHDIR/.last_seen.json"
# Prefer build/last-flashed/ (pinned by build.sh upload — exact ELF that's
# running on the device, immune to arduino-cli cache churn). Fall back to
# the Arduino cache only if last-flashed/ is missing (e.g. fresh checkout,
# OTA flash, or a hand-driven arduino-cli invocation).
ELF_CANDIDATES=(
    "$(cd "$(dirname "$0")/.." && pwd)/build/last-flashed/samsung_controller.ino.elf"
    "$HOME/Library/Caches/arduino/sketches/DE6671FC3506B7AD77FD7C0EFEE5DA00/samsung_controller.ino.elf"
)
ELF_SOURCE=""
for cand in "${ELF_CANDIDATES[@]}"; do
    [ -f "$cand" ] && { ELF_SOURCE="$cand"; break; }
done

mkdir -p "$CRASHDIR"

if [[ ! -f "$TOKEN_FILE" ]]; then
    echo "ERROR: bearer token not found at $TOKEN_FILE" >&2
    exit 1
fi
TOKEN=$(cat "$TOKEN_FILE")

log() { printf '[%s] %s\n' "$(date -u '+%Y-%m-%d %H:%M:%SZ')" "$*"; }

curl_auth() {
    curl -s -m 8 -H "Authorization: Bearer $TOKEN" "$@"
}

read_state() {
    # Returns "size:fwVersion" or empty if no state.
    [[ -f "$STATE_FILE" ]] || return
    /opt/anaconda3/bin/python3 -c "
import json, sys
try:
    d = json.load(open('$STATE_FILE'))
    print(f\"{d.get('size','')}:{d.get('fwVersion','')}\")
except Exception:
    pass
"
}

write_state() {
    local size="$1" fw="$2"
    printf '{"size":%d,"fwVersion":"%s","seenAt":"%s"}\n' \
        "$size" "$fw" "$(date -u '+%Y-%m-%dT%H:%M:%SZ')" > "$STATE_FILE"
}

capture() {
    local size="$1" fw="$2"
    local ts="$(date -u '+%Y%m%d-%H%M%SZ')"
    local base="$CRASHDIR/${ts}-${fw}-${size}"
    local bin="${base}.bin"
    local elf="$CRASHDIR/${fw}.elf"     # shared per-fwVersion ELF
    local diag="${base}.diagnose.json"

    log "  → saving ${ts}-${fw}-${size}.bin (${size} bytes)"
    if ! curl_auth -o "$bin" -w "" "http://$HOST/api/coredump"; then
        log "  ✗ coredump fetch failed — will retry next tick"
        rm -f "$bin"
        return 1
    fi
    if [[ ! -s "$bin" ]]; then
        log "  ✗ coredump fetch returned empty file — retry"
        rm -f "$bin"
        return 1
    fi

    if [[ -f "$ELF_SOURCE" && ! -f "$elf" ]]; then
        cp "$ELF_SOURCE" "$elf"
        log "  → paired firmware ELF cached at ${fw}.elf"
    elif [[ ! -f "$ELF_SOURCE" ]]; then
        log "  ! no current ELF in Arduino build cache — decoder will need one manually"
    fi

    # Snapshot /api/diagnose for context (heap state, recent events, uptime).
    curl_auth -m 6 -o "$diag" "http://$HOST/api/diagnose" >/dev/null 2>&1 || \
        log "  ! diagnose snapshot failed (non-fatal)"

    log "  ✓ captured. Decode with: ./scripts/decode-coredump.sh ${bin}"
    return 0
}

log "watching $HOST/api/coredump every ${INTERVAL}s — Ctrl-C to stop"
log "saving to $CRASHDIR"

while true; do
    info=$(curl_auth -m 6 "http://$HOST/api/coredump/info" 2>/dev/null || true)
    if [[ -z "$info" ]]; then
        log "device unreachable — next poll in ${INTERVAL}s"
        sleep "$INTERVAL"
        continue
    fi

    has=$(echo "$info" | /opt/anaconda3/bin/python3 -c \
        "import json,sys; d=json.load(sys.stdin); print(d.get('hasDump',False))" \
        2>/dev/null || echo "False")

    if [[ "$has" != "True" ]]; then
        sleep "$INTERVAL"
        continue
    fi

    cur=$(echo "$info" | /opt/anaconda3/bin/python3 -c \
        "import json,sys; d=json.load(sys.stdin); print(f\"{d['size']}:{d['fwVersion']}\")" \
        2>/dev/null)
    last=$(read_state)

    if [[ "$cur" == "$last" ]]; then
        sleep "$INTERVAL"
        continue
    fi

    size="${cur%%:*}"
    fw="${cur#*:}"
    log "NEW dump detected (size=$size fw=$fw)"
    if capture "$size" "$fw"; then
        write_state "$size" "$fw"
    fi

    sleep "$INTERVAL"
done
