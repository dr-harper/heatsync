#!/usr/bin/env bash
# Build an embeddable demo of the HeatSync UI for the docs site.
#
# Pipeline:
#   1. preview/extract.py rebuilds preview/dist/ from the C++ source
#   2. Copy the HTML/CSS/JS into site/public/demo/
#   3. Rewrite absolute paths (`/style.css`, `/config`) into relative
#      (`style.css`, `config.html`) so the demo works as a static
#      sub-site at /heatsync/demo/ on GitHub Pages
#   4. Force demo mode always-on in the copied demo.js (no `?demo=1`
#      query string required)
#
# Re-run any time the UI changes:
#
#   ./scripts/build-demo.sh
#
# Then commit site/public/demo/ — the Astro build picks it up.

set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
SRC="$ROOT/preview/dist"
DEST="$ROOT/site/public/demo"

echo "[1/3] Extracting HTML/CSS/JS from C++ source"
python3 "$ROOT/preview/extract.py" >/dev/null

echo "[2/3] Copying to ${DEST}"
rm -rf "$DEST"
mkdir -p "$DEST"
cp "$SRC"/*.html "$SRC"/*.js "$SRC/style.css" "$SRC/icons.svg" "$DEST/"

echo "[3/3] Rewriting paths for static hosting"
DEST="$DEST" python3 - <<'PY'
import os, re
from pathlib import Path

DEST = Path(os.environ["DEST"])

# Absolute device routes → relative static-hosted files.
# v0.8.0 introduced /config as a hub landing and renamed /update,
# /ble, /system under /config/*. Old URLs still resolve on the device
# via 301 redirects — for the static demo we just point them at the
# new file directly.
ROUTES = {
    "/login":               "login.html",
    "/config":              "config.html",
    "/config/general":      "config-general.html",
    "/config/firmware":     "update.html",
    "/config/sensors":      "ble.html",
    "/config/device-info":  "system.html",
    # /fsv removed in v0.8.11 — points to docs site directly now.
    "/sniffer":             "sniffer.html",
    "/diagnostics":         "diagnostics.html",
    "/system":              "system.html",          # legacy alias
    "/update":              "update.html",          # legacy alias
    "/ble":                 "ble.html",             # legacy alias
    "/wizard":              "wizard.html",
    "/portal":              "portal.html",
    "/style.css":           "style.css",
    "/demo.js":             "demo.js",
    "/heatsync.js":         "heatsync.js",
    "/hot-water.js":        "hot-water.js",
    "/dashboard.js":       "dashboard.js",
    "/schedule.js":        "schedule.js",
    "/diagnostics.js":     "diagnostics.js",
    "/system.js":          "system.js",
    "/wizard.js":          "wizard.js",
    "/config.js":          "config.js",
    "/config-device.js":   "config-device.js",
    "/config-energy.js":   "config-energy.js",
    "/config-home-assistant.js": "config-home-assistant.js",
    "/config-data-sources.js": "config-data-sources.js",
    "/system-check.js":    "system-check.js",
    "/sniffer.js":         "sniffer.js",
    "/ble.js":             "ble.js",
    "/update.js":          "update.js",
    "/faults.js":          "faults.js",
    "/insights.js":        "insights.js",
    "/heating.js":          "heating.js",
    "/favicon.svg":         "favicon.svg",
    "/favicon.ico":         "favicon.svg",
}

def rewrite(s: str) -> str:
    # href='/' or href="/"  → href='index.html'
    s = re.sub(r"(href|src)=(['\"])/\2", r"\1=\2index.html\2", s)
    # /logout doesn't exist on a static demo; point at index too.
    s = re.sub(r"(href|src)=(['\"])/logout\2", r"\1=\2index.html\2", s)
    # All other absolute paths to the routes / assets above.
    for old, new in ROUTES.items():
        s = s.replace(f"='{old}'", f"='{new}'")
        s = s.replace(f'="{old}"', f'="{new}"')
    # Lucide icon sprite — <use href='/icons.svg#name'> needs to become
    # <use href='icons.svg#name'> for static hosting. Plain replacement
    # is safe; the substring doesn't appear in other contexts.
    s = s.replace("'/icons.svg", "'icons.svg").replace('"/icons.svg', '"icons.svg')
    # The demo-mode shim rewrites in-app links to add ?demo=1, but in
    # this static copy demo mode is always on, so strip that behaviour
    # by simplifying any matching JS-side rewrites isn't strictly
    # necessary — the static file extensions defeat URL rewriting.
    return s

n = 0
for html in DEST.glob("*.html"):
    html.write_text(rewrite(html.read_text()))
    n += 1
print(f"  rewrote {n} HTML files")

# Always-on demo mode + rewrite the "Exit" link to point back to the
# docs landing page (rather than reloading the demo without ?demo=1,
# which on a real device exits demo mode — here the demo IS the page).
demo = DEST / "demo.js"
js = demo.read_text()
js = js.replace(
    "if (!P.get('demo')) return;",
    "/* docs-site: demo always on */ // if (!P.get('demo')) return;"
)
js = js.replace(
    "Demo mode — synthetic data, nothing live behind it.",
    "Live demo — synthetic data, no real device behind it.",
)
js = js.replace(
    "const exit = location.pathname || '/';",
    "const exit = '/heatsync/';",
)
js = js.replace(
    '">Exit</a>',
    '">← Back to docs</a>',
)
demo.write_text(js)
print(f"  forced demo mode always-on + rewrote exit link to /heatsync/")
PY

# Copy the favicon over so the demo's UI_HEAD link resolves.
cp "$ROOT/site/public/favicon.svg" "$DEST/favicon.svg"

# ADR-013 transition: also embed the Preact bundle at demo/app/ so
# the new unified-UI preview is visible on the docs site alongside
# the legacy PROGMEM pages. Missing cloud/web-preact/dist/ is soft-
# fatal (docs build continues without the /app/ preview) so a fresh
# clone without node_modules doesn't block the docs deploy.
PREACT_DIST="$ROOT/cloud/web-preact/dist"
if [ -d "$PREACT_DIST" ]; then
    echo "[3.5/4] Copying Preact bundle to ${DEST}/app/"
    mkdir -p "$DEST/app"
    cp -R "$PREACT_DIST"/* "$DEST/app/"
    # Copy index.html to /app/index.html so the SPA router serves
    # /app/ correctly under Astro's directory-with-index-html
    # resolution.
    echo "  new-UI preview at /heatsync/demo/app/"
else
    echo "[3.5/4] cloud/web-preact/dist/ missing — skipping new-UI preview"
fi

echo
echo "Done. $(ls "$DEST" | wc -l | tr -d ' ') files in site/public/demo/"
