#!/usr/bin/env bash
# Render src/ui/logo.cpp to a PNG locally so we can iterate on the
# display layout without flashing the AtomS3R every time.
#
# Usage:
#   tools/preview_logo.sh             # 128×128 (LCD-native)
#   tools/preview_logo.sh 256 256     # any size
#
# Requires:
#   - g++ (Mac default works fine)
#   - rsvg-convert (`brew install librsvg`)
#
# Writes:
#   tools/preview_logo.svg   the raw drawing as emitted by the C++
#   tools/preview_logo.png   rasterised version for visual review

set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"

WIDTH="${1:-128}"
HEIGHT="${2:-128}"
SVG="tools/preview_logo.svg"
PNG="tools/preview_logo.png"
BIN="tools/preview_logo"

if ! command -v rsvg-convert >/dev/null 2>&1; then
    echo "rsvg-convert not found. Install with: brew install librsvg" >&2
    exit 1
fi

# Compile the host tool. -I. so includes of "src/..." resolve.
# Only two sources: the tool itself + logo.cpp (the shared drawing).
#
# Apple clang on CommandLineTools-only Macs doesn't auto-discover the
# C++ stdlib include path from the SDK — without -isystem pointing
# at the right libc++ tree, every <cstdint>/<cstdio> include fails.
# Resolving the SDK + libc++ path each time the script runs avoids
# hardcoding a version number that goes stale on macOS upgrades.
CXX="${CXX:-xcrun clang++}"
SDK_PATH="$(xcrun --sdk macosx --show-sdk-path)"
LIBCXX_INC="${SDK_PATH}/usr/include/c++/v1"
$CXX -std=c++17 -O0 -Wall -Wextra \
    -isysroot "$SDK_PATH" -isystem "$LIBCXX_INC" \
    -I. \
    -o "$BIN" \
    tools/preview_logo.cpp src/ui/logo.cpp

"./$BIN" "$WIDTH" "$HEIGHT" "$SVG"

# SVG → PNG at the requested size for visual review.
rsvg-convert -w "$WIDTH" -h "$HEIGHT" -o "$PNG" "$SVG"

echo "Saved $PNG"

# Auto-open on macOS for the fast iteration loop. No-op on other
# platforms — user can still open the file manually.
if command -v open >/dev/null 2>&1; then
    open "$PNG"
fi
