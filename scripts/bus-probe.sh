#!/usr/bin/env bash
# Diagnostic wrapper around POST /api/bus/probe.
#
# Usage:
#   ./scripts/bus-probe.sh <bus> read  <reg>                 [--confirm]
#   ./scripts/bus-probe.sh <bus> write <reg> <value> [enc]   [--confirm]
#
# <bus> = f1 | f3  (f3 returns "no F3/F4 bus detected" until wired)
# <reg> = hex register id (0x4254) OR name (INDOOR_OUTER_TEMP, FSV_2011_*).
#         Names resolved via /api/registers/known. Case-insensitive
#         prefix match — typing "INDOOR_OUTER" matches "INDOOR_OUTER_TEMP".
# <enc> = int16x10 | u8 | u16 | int16 | bool | raw (default raw)
#
# Examples:
#   ./scripts/bus-probe.sh f1 read  0x4254 --confirm
#   ./scripts/bus-probe.sh f1 write 0x4254 -5 int16x10 --confirm
#   ./scripts/bus-probe.sh f3 read  0x4254              # expect 503
#
# Environment:
#   HEATSYNC_HOST   default: heatsync.local
#   HEATSYNC_TOKEN  bearer token; falls back to ~/.heatsync-token

set -euo pipefail

HOST="${HEATSYNC_HOST:-heatsync.local}"
TOKEN="${HEATSYNC_TOKEN:-$(cat "$HOME/.heatsync-token" 2>/dev/null || true)}"
if [ -z "$TOKEN" ]; then
  echo "error: no bearer token. Set HEATSYNC_TOKEN or write to ~/.heatsync-token" >&2
  exit 2
fi

if [ "$#" -lt 3 ]; then
  sed -n '3,20p' "$0" >&2
  exit 2
fi

BUS="$1"; OP="$2"; REG="$3"; shift 3

# Resolve a name to hex if `REG` isn't already hex (doesn't start with 0x).
# Fetches /api/registers/known once + prefix-matches the supplied string.
if [[ "$REG" != 0x* && "$REG" != 0X* ]]; then
  REG_UPPER=$(echo "$REG" | tr '[:lower:]' '[:upper:]')
  REG_HEX=$(curl -sS -H "Authorization: Bearer $TOKEN" "http://${HOST}/api/registers/known" \
    | python3 -c "
import json, sys
d = json.loads(sys.stdin.read())
needle = '$REG_UPPER'
for e in d.get('entries', []):
    if e['name'].upper().startswith(needle):
        print(e['msgNo']); sys.exit(0)
sys.exit(1)
" 2>/dev/null)
  if [ -z "$REG_HEX" ]; then
    echo "error: '$REG' didn't match any known register name. Use hex (0xNNNN) or check /api/registers/known." >&2
    exit 2
  fi
  echo "(resolved $REG → $REG_HEX)" >&2
  REG="$REG_HEX"
fi

QUERY="bus=$BUS&op=$OP&reg=$REG"

if [ "$OP" = "write" ]; then
  if [ "$#" -lt 1 ]; then
    echo "error: write needs a value" >&2
    exit 2
  fi
  VALUE="$1"; shift
  ENC="raw"
  if [ "$#" -gt 0 ] && [[ "$1" != --* ]]; then
    ENC="$1"; shift
  fi
  QUERY="${QUERY}&value=${VALUE}&encoding=${ENC}"
fi

# Look for --confirm anywhere in remaining args.
for arg in "$@"; do
  if [ "$arg" = "--confirm" ]; then
    QUERY="${QUERY}&confirm=1"
  fi
done

URL="http://${HOST}/api/bus/probe?${QUERY}"
echo "POST ${URL}" >&2
curl -sS -X POST -H "Authorization: Bearer ${TOKEN}" "$URL"
echo
