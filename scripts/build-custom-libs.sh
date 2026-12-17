#!/usr/bin/env bash
# Rebuild Arduino-ESP32's esp32s3 prebuilt libraries with the two
# patches that unlock OPI PSRAM on the AtomS3R, then drop them into
# the arduino-cli installation tree.
#
# Why this exists: see ADR-008 phase 3b. tl;dr — the official
# prebuilt libs ship with either the OPI cache-line=64 fix OR the
# WiFi-doesn't-use-PSRAM fix, never both. We need both. The patch is
# two lines in `configs/defconfig.esp32s3`. The build process is
# vanilla `esp32-arduino-lib-builder`.
#
# First run: ~30-60 min (downloads ESP-IDF ~3 GB, compiles toolchain).
# Subsequent runs (after a `git pull` of arduino-esp32 or lib-builder
# release branches): ~10-20 min (ccache helps).
#
# Required tools (all via brew):
#   ninja cmake gnu-sed gawk coreutils
#
# Usage:
#   scripts/build-custom-libs.sh            # full build + install
#   scripts/build-custom-libs.sh patch-only # apply patch, don't build
#   scripts/build-custom-libs.sh install    # skip build, copy out/ into Arduino15
#
# Override defaults via env:
#   LIB_BUILDER_DIR  — where to clone the builder (default: ~/code/esp32-arduino-lib-builder)
#   ARDUINO_VERSION  — esp32:esp32 version to install libs into (default: 3.3.9)
#   ARDUINO_BRANCH   — arduino-esp32 branch to build against (default: release/v3.3)
set -euo pipefail

LIB_BUILDER_DIR="${LIB_BUILDER_DIR:-$HOME/code/esp32-arduino-lib-builder}"
ARDUINO_VERSION="${ARDUINO_VERSION:-3.3.9}"
# arduino-esp32 has no `release/v3.3.x` branch — 3.3.x development happens
# on master. Pin to `master` until Espressif starts cutting a release branch
# for 3.3.x.
ARDUINO_BRANCH="${ARDUINO_BRANCH:-master}"

# Pin to the exact IDF tag matching arduino-esp32 3.3.9's release. If the
# IDF is on a newer release/v5.5 commit when we build, the resulting libs
# call symbols that aren't in the .a files shipped with the released
# arduino-esp32 tarball, and the link step fails with
#   "undefined reference to gdma_hal_is_tx_link_switch_event_supported"
# Bump this when arduino-cli's installed arduino-esp32 moves to a newer IDF.
IDF_TAG="${IDF_TAG:-v5.5.4}"
export IDF_TAG
ARDUINO_LIBS_DIR="${ARDUINO_LIBS_DIR:-$HOME/Library/Arduino15/packages/esp32/tools/esp32s3-libs/$ARDUINO_VERSION}"

REPO_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
PATCH_FILE="$REPO_ROOT/scripts/defconfig.esp32s3.patch"

cmd="${1:-full}"

# ── prereq check ──
for tool in ninja cmake gsed gawk grealpath; do
  command -v "$tool" >/dev/null 2>&1 || {
    echo "[ERR] missing $tool — install with: brew install ninja cmake gnu-sed gawk coreutils" >&2
    exit 1
  }
done

# ── clone or update the lib-builder ──
if [ ! -d "$LIB_BUILDER_DIR" ]; then
  echo "[clone] $LIB_BUILDER_DIR"
  git clone --depth 50 https://github.com/espressif/esp32-arduino-lib-builder "$LIB_BUILDER_DIR"
fi

# ── apply the patch (idempotent — re-applies cleanly if already there) ──
patch_marker="HeatSync local patch: OPI PSRAM data-cache line size"
defconfig="$LIB_BUILDER_DIR/configs/defconfig.esp32s3"
if grep -q "$patch_marker" "$defconfig" 2>/dev/null; then
  echo "[patch] already applied"
else
  if [ ! -f "$PATCH_FILE" ]; then
    echo "[ERR] patch file not found at $PATCH_FILE" >&2
    exit 1
  fi
  echo "[patch] applying $PATCH_FILE → $defconfig"
  # Append-mode patch: the lib-builder's defconfig is a flat key=value
  # list, so appending our overrides at the end is safe — later wins.
  cat "$PATCH_FILE" >> "$defconfig"
fi


# ── source-patch esp_adapter.c so WiFi RX/TX always allocates from internal SRAM ──
# The OPI PSRAM heap on AtomS3R has a cache-coherency TLSF metadata corruption
# (Crash A). Stock wifi_malloc routes through malloc → heap_caps_malloc_default,
# which uses PSRAM when SPIRAM_USE_MALLOC=y. Patching the IDF source forces
# WiFi allocations to internal SRAM, sidestepping the corrupt PSRAM heap for
# all WiFi packet allocations. The patch is idempotent (checks for the marker).
#
# 2026-06-14: SKIP THE PATCH by default. The PSRAM corruption (Crash A) is
# now fixed properly via NeoPixel removal + esp_cache_msync, so wifi_malloc
# can safely use the PSRAM-aware default allocator again. Forcing WiFi to
# internal SRAM constrained the buffer pool and was likely a contributor
# to the "device drops the strong AP every 30 s" symptom observed on
# Vodafone Pro mesh under load. Set HEATSYNC_FORCE_WIFI_INTERNAL=1 to
# re-apply the patch (kept as an opt-in for diagnostic comparison).
adapter="$LIB_BUILDER_DIR/esp-idf/components/esp_wifi/esp32s3/esp_adapter.c"
adapter_marker="HeatSync local patch: force WiFi alloc to internal"
if [ "${HEATSYNC_FORCE_WIFI_INTERNAL:-0}" != "1" ]; then
  echo "[src-patch] esp_adapter.c — NOT patching (default stance: let WiFi alloc through PSRAM-aware default)"
elif grep -q "$adapter_marker" "$adapter" 2>/dev/null; then
  echo "[src-patch] esp_adapter.c already patched"
else
  echo "[src-patch] forcing wifi_malloc/calloc/realloc to internal SRAM in $adapter"
  python3 - "$adapter" <<'PY'
import sys, pathlib, re
p = pathlib.Path(sys.argv[1])
s = p.read_text()
# Force WiFi allocations to internal SRAM. Prefer-with-PSRAM-fallback
# made things worse because the fallback hit the corrupt PSRAM heap
# more often. Force-internal exhausts internal eventually under heavy
# load but survives longer (199 s vs ~50 s).
INT = "MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT"
s = re.sub(
    r"IRAM_ATTR void \*wifi_malloc\(size_t size\)\s*\{[^}]*?\}",
    "IRAM_ATTR void *wifi_malloc(size_t size)\n{\n"
    "    /* HeatSync local patch: force WiFi alloc to internal SRAM */\n"
    f"    return heap_caps_malloc(size, {INT});\n"
    "}",
    s, count=1, flags=re.DOTALL)
s = re.sub(
    r"IRAM_ATTR void \*wifi_realloc\(void \*ptr, size_t size\)\s*\{[^}]*?\}",
    "IRAM_ATTR void *wifi_realloc(void *ptr, size_t size)\n{\n"
    "    /* HeatSync local patch: force WiFi alloc to internal SRAM */\n"
    f"    return heap_caps_realloc(ptr, size, {INT});\n"
    "}",
    s, count=1, flags=re.DOTALL)
s = re.sub(
    r"IRAM_ATTR void \*wifi_calloc\(size_t n, size_t size\)\s*\{[^}]*?\}",
    "IRAM_ATTR void *wifi_calloc(size_t n, size_t size)\n{\n"
    "    /* HeatSync local patch: force WiFi alloc to internal SRAM */\n"
    f"    return heap_caps_calloc(n, size, {INT});\n"
    "}",
    s, count=1, flags=re.DOTALL)
p.write_text(s)
PY
fi

[ "$cmd" = "patch-only" ] && { echo "[done] patch applied; skipping build"; exit 0; }

# ── build (skip if user asked install-only) ──
if [ "$cmd" != "install" ]; then
  echo "[build] starting (30-60 min on first run, 10-20 min on subsequent)..."
  cd "$LIB_BUILDER_DIR"
  ./build.sh -t esp32s3 -A "$ARDUINO_BRANCH"
fi

# ── install: copy all rebuilt dirs into the Arduino-cli tree ──
# Layout (lib-builder out vs arduino-cli install):
#   out/tools/esp32-arduino-libs/esp32s3/{qio_opi,lib,ld,bin,include,flags}/
#     → esp32s3-libs/$ARDUINO_VERSION/{qio_opi,lib,ld,bin,include,flags}/
#
# The critical insight: swapping just qio_opi/ is not enough. The
# shared lib/ (especially libheap.a / libdriver.a) has ABI expectations
# tied to the defconfig the libs were built against. Mixing our cache=64
# qio_opi with upstream lib/ produces a self-inconsistent install that
# crashes with a TLSF assert on the first heap_caps_calloc. Swapping
# the full set keeps everything consistent.
#
# We leave the OTHER memory_type variants (dio_opi / opi_opi / dio_qspi /
# qio_qspi) plus esp_sr/ in place — we don't use them and the upstream
# versions are fine for any sketch that doesn't pick PSRAM=opi.
SWAP_DIRS=(qio_opi lib ld bin include flags)

if [ ! -d "$ARDUINO_LIBS_DIR" ]; then
  echo "[ERR] target Arduino install not found: $ARDUINO_LIBS_DIR" >&2
  echo "      run 'arduino-cli core install esp32:esp32@$ARDUINO_VERSION' first" >&2
  exit 1
fi

src_root="$LIB_BUILDER_DIR/out/tools/esp32-arduino-libs/esp32s3"
for d in "${SWAP_DIRS[@]}"; do
  src="$src_root/$d"
  if [ ! -e "$src" ]; then
    echo "[ERR] missing built output: $src" >&2
    exit 1
  fi
  # One-shot upstream backup the first time we touch each dir.
  bak="${ARDUINO_LIBS_DIR}.${d}.upstream"
  if [ ! -e "$bak" ] && [ -e "$ARDUINO_LIBS_DIR/$d" ]; then
    cp -R "$ARDUINO_LIBS_DIR/$d" "$bak"
    echo "[backup] $d → $(basename "$bak")"
  fi
  rm -rf "$ARDUINO_LIBS_DIR/$d"
  cp -R "$src" "$ARDUINO_LIBS_DIR/$d"
  echo "[install] $d"
done

# Verify the install
if grep -q "CONFIG_ESP32S3_DATA_CACHE_LINE_SIZE 64" "$ARDUINO_LIBS_DIR/qio_opi/include/sdkconfig.h" 2>/dev/null \
   && ! grep -q "CONFIG_SPIRAM_TRY_ALLOCATE_WIFI_LWIP 1" "$ARDUINO_LIBS_DIR/qio_opi/include/sdkconfig.h"; then
  echo "[verify] both fixes present in installed sdkconfig.h ✓"
else
  echo "[WARN] installed sdkconfig.h does not match expected patch state — inspect manually"
  grep -E "CACHE_LINE_SIZE|SPIRAM_TRY_ALLOCATE_WIFI_LWIP" "$ARDUINO_LIBS_DIR/qio_opi/include/sdkconfig.h" || true
  exit 1
fi

echo
echo "[done] custom libs installed."
echo "       Next: ./build.sh upload  (with PSRAM=opi in build.sh's BOARD_OPTS)."
echo "       To restore upstream:"
for d in "${SWAP_DIRS[@]}"; do
  echo "         rm -rf '$ARDUINO_LIBS_DIR/$d'; mv '${ARDUINO_LIBS_DIR}.${d}.upstream' '$ARDUINO_LIBS_DIR/$d'"
done
