#!/usr/bin/env bash
# Build the Preact web UI bundle + embed it into src/build/web_bundle.{h,cpp}
# for the on-device HTTP handler at /app/*.
#
# Called unconditionally from build.sh — same pattern as
# gen-wifi-secret.sh / gen-api-token-secret.sh.
# If cloud/web-preact/ node_modules is missing, npm install runs
# once; subsequent builds reuse the cache.
#
# ADR-013 chunk 4. See the ADR for the pipeline-inversion rationale.

set -euo pipefail

REPO=$(dirname "$(dirname "$(realpath "$0")")")
WEB_DIR=$REPO/cloud/web-preact
BUILD_DIR=$REPO/src/build

if [ ! -d "$WEB_DIR" ]; then
    echo "  gen-web-bundle: $WEB_DIR missing — writing empty bundle"
    mkdir -p "$BUILD_DIR"
    cat > "$BUILD_DIR/web_bundle.h" <<'EOF'
// Placeholder — cloud/web-preact/ not present at build time.
#pragma once
#include <stddef.h>
#include <stdint.h>
struct HsWebAsset { const char *path; const char *mime; const uint8_t *gzipped; size_t gzipped_len; size_t raw_len; };
constexpr size_t HS_WEB_BUNDLE_COUNT = 0;
extern const HsWebAsset HS_WEB_BUNDLE[1];
EOF
    cat > "$BUILD_DIR/web_bundle.cpp" <<'EOF'
#include "web_bundle.h"
const HsWebAsset HS_WEB_BUNDLE[1] = {{nullptr, nullptr, nullptr, 0, 0}};
EOF
    exit 0
fi

cd "$WEB_DIR"

# Install once if node_modules is missing. Idempotent + cached.
if [ ! -d "node_modules" ]; then
    echo "  gen-web-bundle: installing web deps (one-time)"
    npm install --silent
fi

# Build the DEVICE variant — same source, Firebase aliased to a
# throw-only stub so Vite tree-shakes ~147 KB of Firebase SDK out
# of the bundle. LAN mode never touches Firebase
# (DeviceHttpDataSource is picked by the factory), so the stub is
# unreachable at runtime. See vite.config.device.ts + firebase-stub.ts.
# Cloud build (npm run build → dist/) is unchanged.
npm run build:device --silent >/dev/null

# Embed the device-variant output.
cd "$REPO"
python3 scripts/embed-web-bundle.py \
    "$WEB_DIR/dist-device" \
    "$BUILD_DIR/web_bundle"
