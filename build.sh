#!/usr/bin/env bash
# Build/lint helper for the HeatSync sketch.
#
#   ./build.sh                 — compile for M5Stack-ATOM (default warnings)
#   ./build.sh more            — compile with -Wmore
#   ./build.sh upload          — compile + upload via USB (auto-detects port)
#   ./build.sh size            — compile + show binary section sizes
#   ./build.sh preview         — extract HTML to preview/dist + start local server
#   ./build.sh test            — run preview/extract smoke tests (no hardware)
#   ./build.sh smoke           — headless-Chrome render check of every page
#   ./build.sh live-smoke      — hit the real device's HTTP API (needs ~/.heatsync-token)
#   ./build.sh release-check [vX.Y.Z]
#                              — RUN THIS BEFORE TAGGING A RELEASE. Verifies
#                                final .bin fits the OTA install threshold,
#                                version is valid SemVer, demo coverage is
#                                green. Catches the failure classes that
#                                only blow up after a tag has been pushed.
#
# Requires: arduino-cli, esp32:esp32 core, Adafruit NeoPixel, PubSubClient,
#           NimBLE-Arduino, M5GFX (display only — auto-no-op'd by
#           HEATSYNC_HAS_DISPLAY=0). Preview also needs Python 3.
set -euo pipefail

# ── Board: HEATSYNC_BOARD ────────────────────────────────────────────────
#   atoms3   (default) M5Stack AtomS3 / AtomS3R + Atomic RS485 Base
#   devboard           the open-hardware HeatSync board, hardware/devboard/
#                      (ESP32-S3-WROOM-1-N16R8: 16 MB flash, 8 MB octal PSRAM)
#
#   HEATSYNC_BOARD=devboard ./build.sh upload
#
# The board picks the compile target here and its pin set in config.h
# (via -DHEATSYNC_BOARD_DEVBOARD=1).
HEATSYNC_BOARD="${HEATSYNC_BOARD:-atoms3}"
case "$HEATSYNC_BOARD" in
  atoms3)
    FQBN="esp32:esp32:m5stack_atoms3"
    # Board option defaults (set by the FQBN) that we rely on:
    #   USBMode=hwcdc       — Hardware CDC + JTAG (native USB-CDC, no extra serial chip)
    #   CDCOnBoot=cdc       — Serial.print over USB-CDC works at boot, no DTR fiddling
    #   FlashSize=8M        — 8 MB QIO @ 80 MHz
    #   CPUFreq=240         — 240 MHz (default, matches v0.8.21 thermal posture)
    # We only override PartitionScheme below to keep it in sync with HEATSYNC_OTA_ENABLED.
    BOARD_EXTRA=()
    ;;
  devboard)
    # Generic ESP32-S3 target, told what the N16R8 module is: QIO flash,
    # 16 MB, native USB-CDC on boot. PSRAM is chosen below exactly as for
    # the AtomS3R, whose octal PSRAM is the same. partitions.csv's 8 MB
    # layout still applies; the upper 8 MB is spare.
    FQBN="esp32:esp32:esp32s3"
    # compiler.*.extra_flags default to "-MMD -c" on this core, so keep them.
    BOARD_EXTRA=(
      --board-options "USBMode=hwcdc,CDCOnBoot=cdc,FlashMode=qio,FlashSize=16M"
      --build-property "compiler.cpp.extra_flags=-MMD -c -DHEATSYNC_BOARD_DEVBOARD=1"
      --build-property "compiler.c.extra_flags=-MMD -c -DHEATSYNC_BOARD_DEVBOARD=1"
    )
    ;;
  *)
    echo "Unknown HEATSYNC_BOARD '$HEATSYNC_BOARD' (expected atoms3 or devboard)" >&2
    exit 2
    ;;
esac
echo "[board] $HEATSYNC_BOARD ($FQBN)"
SKETCH_DIR="$(cd "$(dirname "$0")" && pwd)"

# ── Feature flag: HEATSYNC_OTA_ENABLED ────────────────────────────────────
# Lives in src/build/features.h (so the C++ side picks it up automatically
# regardless of build entry point). The flag chooses both the partition
# scheme AND whether the auto-updater + browser /update code paths are
# compiled in.
#
#   0 → USB-only:   huge_app partition (3.0 MB single app slot, no OTA),
#                   /api/update/* return "OTA disabled", browser /update
#                   upload disabled, manifest fetch + auto-install code
#                   stripped from the binary.
#   1 → OTA-on:    custom partitions.csv at sketch root (two 3 MB app
#                   slots on 8 MB flash + ~2 MB SPIFFS). Full auto-
#                   updater and browser-upload paths active. arduino-cli
#                   picks up partitions.csv automatically when it's
#                   sitting next to the sketch — no extra board option
#                   needed (the PartitionScheme= dropdown is ignored).
#
# To toggle: edit src/build/features.h.
OTA_ENABLED=$(grep -E '^#define HEATSYNC_OTA_ENABLED' \
              "$(dirname "$0")/src/core/features.h" 2>/dev/null \
              | awk '{print $3}')
OTA_ENABLED="${OTA_ENABLED:-0}"   # default to USB-only if header missing
# PSRAM mode — auto-detect what the installed libs support. Shared by
# BOTH branches below (this used to live only in the OTA_ENABLED=1
# branch; the other branch hardcoded PSRAM=opi unconditionally, with
# no check for whether the custom libs are actually installed — a
# machine that hasn't run build-custom-libs.sh would get the exact
# cache-line-mismatch boot crash ADR-008 phase 3 identified, silently,
# the moment HEATSYNC_OTA_ENABLED was ever flipped to 0).
#
#   PSRAM=opi works ONLY when the AtomS3R-specific custom-built libs
#     are installed (scripts/build-custom-libs.sh). Detect by checking
#     for the cache-line-64 marker in the installed qio_opi
#     sdkconfig.h. With the custom libs the device boots cleanly and
#     reports 8 MB of PSRAM available. See ADR-008's "phase 3b, fourth
#     pass" status block + scripts/defconfig.esp32s3.patch for the
#     full cache-geometry + dual-knob-allocator tuning this depends
#     on, and CLAUDE.md's "PSRAM status" bullet under "Hardware
#     constraints at a glance" for the one-time setup command.
#   PSRAM=enabled (QSPI fallback) on stock installs. PSRAM init fails
#     at runtime since the chip is OPI hardware, but the device boots
#     normally on internal SRAM. Same heap headroom as the Atom S3
#     Lite. No PSRAM features, but stable — this is what every fresh
#     clone / CI runner gets, since nothing here runs the lib rebuild
#     automatically (it needs ~30-60 min and a local IDF toolchain).
PSRAM_MODE="enabled"
qio_opi_sdk="$HOME/Library/Arduino15/packages/esp32/tools/esp32s3-libs/3.3.9/qio_opi/include/sdkconfig.h"
if [ -f "$qio_opi_sdk" ] && grep -q "CONFIG_ESP32S3_DATA_CACHE_LINE_SIZE 64" "$qio_opi_sdk"; then
  PSRAM_MODE="opi"
fi
# 2026-06-16: HEATSYNC_DISABLE_PSRAM=1 emergency escape hatch — forces
# PSRAM=enabled (QSPI), which fails at runtime on AtomS3R's OPI
# hardware → device boots internal-only with ~190 KB internal heap.
# Used as a workaround when ALWAYSINTERNAL/RESERVE_INTERNAL tuning
# isn't sufficient. Default builds keep PSRAM enabled and rely on the
# tuned thresholds in defconfig.esp32s3.patch.
if [ "${HEATSYNC_DISABLE_PSRAM:-0}" = "1" ]; then
  PSRAM_MODE="enabled"
  echo "[psram] DISABLED via HEATSYNC_DISABLE_PSRAM=1 — internal-only mode"
fi

if [ "$OTA_ENABLED" = "1" ]; then
    # partitions.csv at the sketch root is copied into the build dir by
    # arduino-esp32's prebuild hook (`[ ! -f .../partitions.csv ] || cp`)
    # — that controls the actual flash layout. The PartitionScheme=
    # board option still pins upload.maximum_size though, so we override
    # it to match our 3 MB app slot, otherwise the "% used" report and
    # the platform's built-in too-big check are both wrong.
    BOARD_OPTS=(
      --board-options "PartitionScheme=min_spiffs,PSRAM=$PSRAM_MODE"
      --build-property "upload.maximum_size=3145728"
    )
else
    # 2026-06-12: lib rebuild with CONFIG_UART_ISR_IN_IRAM=y (fixes
    # Crash C — BLE-induced UART rx_mux corruption). The esp_adapter.c
    # source patch that forces wifi_malloc/calloc/realloc to
    # MALLOC_CAP_INTERNAL was ALSO added here as a workaround for
    # Crash A (wifi_malloc → PSRAM TLSF assert) — but Crash A turned
    # out to be unrelated to WiFi's allocator at all: its real cause
    # was initStatusLed()'s NeoPixel bit-bang corrupting the OPI PSRAM
    # cache (see samsung_controller.ino, where it's removed from
    # setup()). That source patch is therefore OFF by default now
    # (opt-in via HEATSYNC_FORCE_WIFI_INTERNAL=1 in
    # build-custom-libs.sh, kept only for diagnostic comparison) — see
    # scripts/build-custom-libs.sh + scripts/defconfig.esp32s3.patch
    # for the current cache-geometry + dual-knob-allocator tuning, and
    # ADR-008's "phase 3b, fourth pass" status block for the full
    # history.
    BOARD_OPTS=(--board-options "PartitionScheme=huge_app,PSRAM=$PSRAM_MODE")
fi
BOARD_OPTS+=(${BOARD_EXTRA[@]+"${BOARD_EXTRA[@]}"})   # guarded: empty arrays trip set -u on bash 3.2
HEATSYNC_OTA_ENABLED="$OTA_ENABLED"   # exposed for release-check below

cmd="${1:-build}"

# Refresh src/build/version.h from the current git tag before any compile.
# Cheap (~10 ms) and the script only rewrites the file if the version
# string changed, so it doesn't trigger needless rebuilds.
"$SKETCH_DIR/scripts/gen-version.sh" >/dev/null

# Refresh src/build/wifi_secret.h from ~/.heatsync-wifi if present.
# Lets a local USB flash auto-rejoin WiFi after an NVS wipe (the
# captive-portal dance gets old). When the file is absent (e.g. CI
# release builds) the header is deleted so dev creds can't leak into
# distributed binaries.
"$SKETCH_DIR/scripts/gen-wifi-secret.sh"

# Same pattern for the API bearer token in ~/.heatsync-token. Only the
# SHA-256 hash is baked in — the plaintext never enters the binary.
"$SKETCH_DIR/scripts/gen-api-token-secret.sh"

# ADR-013 chunk 4: build the shared Preact web bundle + embed it as
# a PROGMEM array served by src/web/routes/embedded_ui.cpp at /app/*.
# Missing cloud/web-preact/ = empty bundle (build still succeeds,
# device serves legacy PROGMEM pages only).
"$SKETCH_DIR/scripts/gen-web-bundle.sh"

# Regenerate src/build/web_assets_gz.{h,cpp} — gzipped CSS / JS / SVG
# that the web handlers serve with `Content-Encoding: gzip`. Output is
# deterministic (mtime=0), so unchanged sources produce identical bytes
# and arduino-cli's incremental build skips recompiling.
python3 "$SKETCH_DIR/scripts/gzip-assets.py"

case "$cmd" in
  test)
    # Run the Python preview/extract smoke tests. Catches markup
    # regressions and IA changes (missing routes, lost sub-tabs etc.)
    # without needing to flash or boot the device.
    cd "$SKETCH_DIR"
    python3 -m unittest preview.test_extract -v
    ;;
  smoke)
    # Headless-Chrome render check. Boots the preview, visits every
    # page with ?demo=1, and asserts that the JS has populated the
    # main containers — catches the bug class where refresh() silently
    # throws and leaves the page blank.
    exec "$SKETCH_DIR/scripts/smoke-test.sh"
    ;;
  live-smoke)
    # Hits the real device via HTTP with the bearer token in
    # ~/.heatsync-token. Verifies auth, schema shape, bounds-checks
    # on writes, and that unauth-ed calls are still rejected.
    exec "$SKETCH_DIR/scripts/live-smoke.sh"
    ;;
  build)
    arduino-cli compile --fqbn "$FQBN" "${BOARD_OPTS[@]}" --warnings default "$SKETCH_DIR"
    ;;
  more)
    arduino-cli compile --fqbn "$FQBN" "${BOARD_OPTS[@]}" --warnings more "$SKETCH_DIR"
    ;;
  size)
    arduino-cli compile --fqbn "$FQBN" "${BOARD_OPTS[@]}" --show-properties "$SKETCH_DIR" \
      | grep -E "size|maximum" | head -10
    arduino-cli compile --fqbn "$FQBN" "${BOARD_OPTS[@]}" "$SKETCH_DIR"
    ;;
  upload)
    port="$(arduino-cli board list 2>/dev/null | awk '/usbserial|wchusbserial|cu\.usbmodem/ {print $1; exit}')"
    if [ -z "$port" ]; then
      echo "No serial port detected. Plug in the board and retry." >&2
      exit 1
    fi
    echo "[upload] Using port $port"
    # --output-dir pins the artifacts in our repo build/ so the ELF survives
    # arduino-cli's volatile sketch cache (which gets overwritten by any
    # subsequent compile, including verify-compiles with different --warnings
    # flags that land in a DIFFERENT cache hash dir). Without this, a
    # post-flash compile-check between crash time and watcher capture
    # silently corrupts the ELF↔dump pairing — see incident 2026-06-23.
    OUT_DIR="$SKETCH_DIR/build/last-flashed"
    mkdir -p "$OUT_DIR"
    arduino-cli compile --fqbn "$FQBN" "${BOARD_OPTS[@]}" \
        --output-dir "$OUT_DIR" --upload -p "$port" "$SKETCH_DIR"
    echo "[upload] ELF archived at $OUT_DIR/samsung_controller.ino.elf"
    ;;
  preview)
    echo "[preview] extracting HTML/CSS/JS from source…"
    python3 "$SKETCH_DIR/preview/extract.py"
    python3 "$SKETCH_DIR/preview/serve.py"
    ;;
  ota)
    # Push firmware via ArduinoOTA (UDP/3232, espota.py protocol — much
    # more reliable than the WebServer /update path on this hardware).
    # arduino-cli's `upload --port <host>` defaults to esptool for this
    # board, so we call espota.py from the ESP32 core directly.
    host="${HOST:-heatsync.local}"
    pw="${PASSWORD:-heatsync}"
    espota="$(find "$HOME/Library/Arduino15/packages/esp32/hardware/esp32" \
              -name espota.py 2>/dev/null | sort -V | tail -1)"
    [ -z "$espota" ] && { echo "[ota] espota.py not found in ESP32 core" >&2; exit 1; }
    mkdir -p "$SKETCH_DIR/build"
    arduino-cli compile --fqbn "$FQBN" "${BOARD_OPTS[@]}" --output-dir "$SKETCH_DIR/build" "$SKETCH_DIR" >/dev/null
    bin="$SKETCH_DIR/build/samsung_controller.ino.bin"
    size=$(stat -f%z "$bin" 2>/dev/null || stat -c%s "$bin")
    [ "$size" -gt 3145728 ] && { echo "[ota] refusing $size bytes (>3 MB OTA slot)" >&2; exit 1; }
    echo "[ota] uploading $size bytes → $host:3232 (espota)"
    python3 "$espota" -i "$host" -p 3232 -a "$pw" -f "$bin" -r
    echo "[ota] device rebooting. Watch http://$host for it to come back."
    ;;
  ota-http)
    # Legacy HTTP /update upload (unreliable on our hardware — stalls at
    # ~8%). Kept for emergency use if mDNS / port 3232 are blocked.
    host="${HOST:-heatsync.local}"
    pw="${PASSWORD:-heatsync}"
    mkdir -p "$SKETCH_DIR/build"
    arduino-cli compile --fqbn "$FQBN" "${BOARD_OPTS[@]}" --output-dir "$SKETCH_DIR/build" "$SKETCH_DIR" >/dev/null
    bin="$SKETCH_DIR/build/samsung_controller.ino.bin"
    size=$(stat -f%z "$bin" 2>/dev/null || stat -c%s "$bin")
    [ "$size" -gt 3145728 ] && { echo "[ota-http] refusing $size bytes (>3 MB OTA slot)" >&2; exit 1; }
    jar=$(mktemp -t heatsync-cookies)
    curl -s -o /dev/null -c "$jar" -X POST --data-urlencode "password=$pw" "http://$host/login"
    curl -# -b "$jar" -F "firmware=@$bin" "http://$host/update"
    rm "$jar"; echo
    ;;
  release-check)
    # Pre-tag validation. Run BEFORE `git tag` to catch the failure
    # classes that only surface in CI (or worse — only on the device
    # after the tag is published).
    #
    # Checks:
    #   1. Tag is valid SemVer  (mirrors .github/workflows/release.yml).
    #   2. Demo coverage gate passes (no missing /api/* stubs).
    #   3. Final .bin fits the OTA install threshold (NOT just the
    #      partition size — Update.begin() in the ESP32 Updater rejects
    #      binaries that don't leave a sector of erase headroom).
    #
    # Why this exists: arduino-cli's "Sketch uses N bytes" summary is a
    # SECTION SUM. The actual .bin file is ~6 KB larger (image header +
    # segment metadata + sector padding + SHA appendix). A "99 %" build
    # can still produce a .bin that's too big to OTA-flash, and the
    # failure mode is silent: Update.begin returns false with
    # errorString=="No Error" and the watchdog reboots the device.
    # Caught us with v0.8.17 (4 KB over threshold).
    SEMVER_RE='^[0-9]+\.[0-9]+\.[0-9]+(-[0-9A-Za-z.-]+)?$'
    # Partition layout depends on HEATSYNC_OTA_ENABLED:
    #   1 → custom partitions.csv at sketch root: 3,145,728 B app slot
    #       (each of app0/app1). Update.begin needs −1 sector headroom,
    #       so hard limit is 3,141,632. Phase 2 of the Atom S3 port —
    #       see partitions.csv for layout rationale.
    #   0 → huge_app: 3,145,728 B single slot, no OTA install path, so
    #       the only constraint is fitting the partition. Apply a small
    #       safety margin anyway (keep 8 KB free for boot metadata growth)
    if [ "$HEATSYNC_OTA_ENABLED" = "1" ]; then
      OTA_PARTITION=3145728
      OTA_LIMIT=$((OTA_PARTITION - 4096))
      LIMIT_KIND="OTA install threshold (partition − 1 sector)"
    else
      OTA_PARTITION=3145728
      OTA_LIMIT=$((OTA_PARTITION - 8192))
      LIMIT_KIND="huge_app partition (USB-flash only)"
    fi

    ver="${2:-}"
    if [ -z "$ver" ]; then
      # Infer from the most recent ## [X.Y.Z] heading in CHANGELOG.md
      # (Unreleased is skipped). This is what the user is presumably
      # about to tag.
      ver=$(grep -E '^## \[[0-9]' "$SKETCH_DIR/CHANGELOG.md" | head -1 \
            | sed -E 's/^## \[([^]]+)\].*/\1/')
      [ -n "$ver" ] && echo "[release-check] inferred version from CHANGELOG: $ver"
    fi
    if [ -z "$ver" ]; then
      echo "[release-check] No version on CLI or in CHANGELOG — pass as: $0 release-check 0.8.18" >&2
      exit 2
    fi

    fail=0

    # ── 1. SemVer shape ──
    if echo "$ver" | grep -qE "$SEMVER_RE"; then
      echo "  ✓ SemVer:        v$ver matches release.yml regex"
    else
      echo "  ✗ SemVer:        v$ver is not vX.Y.Z (release.yml will reject this tag)" >&2
      echo "                   Four-part versions (e.g. 0.8.17.1) are not valid — bump the patch." >&2
      fail=1
    fi

    # ── 2. Demo coverage ──
    if "$SKETCH_DIR/scripts/check-demo-coverage.py" >/dev/null 2>&1; then
      echo "  ✓ Demo coverage: all GET endpoints have a fake stub"
    else
      echo "  ✗ Demo coverage: missing stubs (re-run ./scripts/check-demo-coverage.py for details)" >&2
      fail=1
    fi

    # ── 3. Final .bin size against OTA install threshold ──
    mkdir -p "$SKETCH_DIR/build"
    echo "  · compiling for size check…"
    if ! arduino-cli compile --fqbn "$FQBN" "${BOARD_OPTS[@]}" \
          --output-dir "$SKETCH_DIR/build" --warnings default \
          "$SKETCH_DIR" >/dev/null 2>&1; then
      echo "  ✗ Compile:       failed (run plain ./build.sh for details)" >&2
      fail=1
    else
      bin="$SKETCH_DIR/build/samsung_controller.ino.bin"
      size=$(stat -f%z "$bin" 2>/dev/null || stat -c%s "$bin")
      pct=$((size * 100 / OTA_PARTITION))
      if [ "$size" -le "$OTA_LIMIT" ]; then
        headroom=$((OTA_LIMIT - size))
        echo "  ✓ Bin size:      $size bytes ($pct% of partition, $headroom bytes free)"
        echo "                   App slot: $OTA_PARTITION B. Constraint: $LIMIT_KIND"
      else
        over=$((size - OTA_LIMIT))
        echo "  ✗ Bin size:      $size bytes — $over bytes over the $OTA_LIMIT limit ($LIMIT_KIND)" >&2
        if [ "$HEATSYNC_OTA_ENABLED" = "1" ]; then
          echo "                   Devices will fail Update.begin() silently and watchdog-reboot." >&2
          echo "                   Trim before tagging, or set HEATSYNC_OTA_ENABLED=0 for USB-only mode." >&2
        else
          echo "                   Trim before flashing." >&2
        fi
        fail=1
      fi
    fi

    echo
    if [ "$fail" -eq 0 ]; then
      echo "[release-check] READY — safe to tag v$ver"
      exit 0
    else
      echo "[release-check] NOT READY — fix the failures above before tagging" >&2
      exit 1
    fi
    ;;
  *)
    echo "Unknown command: $cmd" >&2
    echo "Usage: $0 [build|more|size|upload|preview|test|smoke|live-smoke|ota|ota-http|release-check]" >&2
    exit 2
    ;;
esac
