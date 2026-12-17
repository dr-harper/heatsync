#!/usr/bin/env bash
# tail-serial.sh — persistent serial capture that survives reboots.
#
# Plain `cat /dev/cu.usbmodem101` dies the moment the device reboots
# (USB CDC re-enumerates and the old TTY disappears for ~1 s). This
# means a panic + reboot drops you out of the stream just as the
# interesting bytes are flowing past. This wrapper:
#
#   - re-opens the port when it disappears, with backoff
#   - logs to a per-boot file under serial/, named by UTC start time
#   - splits at the "=== HeatSync starting ===" banner so each boot
#     lives in its own file (easy to diff across crashes)
#   - retains the last $KEEP files, deletes older ones
#
# Limits (honestly): the ~1-2 s USB re-enumeration window can still
# eat the trailing bytes of the previous boot AND the leading bytes
# of the new one. The coredump captures the panic-moment register
# state; this wrapper captures the seconds *before* the panic.
#
# Usage:
#   ./scripts/tail-serial.sh                          # foreground
#   nohup ./scripts/tail-serial.sh > /tmp/tail.log 2>&1 &   # background
#
# Stop:  Ctrl-C  or  kill <pid>

set -uo pipefail   # no -e — we want the loop to keep going on USB churn

PORT="${HEATSYNC_PORT:-/dev/cu.usbmodem101}"
LOGDIR="${HEATSYNC_SERIAL_DIR:-serial}"
KEEP="${HEATSYNC_SERIAL_KEEP:-20}"
BACKOFF_MS="${HEATSYNC_TAIL_BACKOFF_MS:-500}"

REPO_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
LOGDIR="$REPO_ROOT/$LOGDIR"
mkdir -p "$LOGDIR"

log() { printf '[%s] %s\n' "$(date -u '+%Y-%m-%d %H:%M:%SZ')" "$*" >&2; }

new_logfile() {
    echo "$LOGDIR/$(date -u '+%Y%m%d-%H%M%SZ').log"
}

retain() {
    # Keep the newest $KEEP files, delete older. -t sorts by mtime desc.
    local n=0
    while IFS= read -r f; do
        n=$((n + 1))
        if [[ $n -gt $KEEP ]]; then
            rm -f -- "$f"
        fi
    done < <(ls -t "$LOGDIR"/*.log 2>/dev/null || true)
}

log "tailing $PORT → $LOGDIR/  (keep last $KEEP boot logs)"

CURRENT="$(new_logfile)"
log "logfile: $(basename "$CURRENT")"

while true; do
    if [[ ! -e "$PORT" ]]; then
        sleep $(echo "scale=3; $BACKOFF_MS / 1000" | bc 2>/dev/null || echo "1")
        continue
    fi

    # cat blocks until the port disappears (or EOF). We pipe through
    # awk so we can split logs at the boot banner without re-reading
    # the file. awk writes to the current logfile and exits when cat
    # exits; the outer while-loop re-opens.
    cat "$PORT" 2>/dev/null | while IFS= read -r line; do
        printf '%s\n' "$line" | tee -a "$CURRENT" > /dev/null
        if [[ "$line" == *"=== HeatSync starting ==="* ]]; then
            # New boot detected — close current log, open next.
            NEW="$(new_logfile)"
            if [[ "$NEW" != "$CURRENT" ]]; then
                log "boot banner — rotating to $(basename "$NEW")"
                CURRENT="$NEW"
                retain
            fi
        fi
    done

    log "port closed (likely reboot) — re-opening in ${BACKOFF_MS}ms"
    sleep $(echo "scale=3; $BACKOFF_MS / 1000" | bc 2>/dev/null || echo "1")
done
