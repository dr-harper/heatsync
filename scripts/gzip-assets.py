#!/usr/bin/env python3
"""Pre-compress static web assets + every full HTML page into PROGMEM
byte arrays, served by the device with `Content-Encoding: gzip`.

Phase 1 (Phase 1 commit): CSS / JS / icon sprite (single-source PROGMEM
strings).

Phase 2 (this script): every HTML page too. The pages aren't simple
strings — they're built from C++ macro concatenation (UI_HEAD +
R"H(…)H" + UI_BRAND_NAV + R"H(…)H" + UI_SUBTABS + …). We reuse the
macro-aware extractor from preview/extract.py so the gzipped bytes
match exactly what the C++ compiler would otherwise emit verbatim.

Pipeline:
  1. build.sh invokes this script before arduino-cli compile.
  2. It reads each PROGMEM blob via preview/extract.py's extract_const(),
     which expands UI_HEAD / UI_BRAND_NAV / UI_SUBTABS / UI_FONT_LINKS
     and concatenates the R"H(…)H" fragments.
  3. Output: src/build/web_assets_gz.{h,cpp} with `const uint8_t
     NAME_GZ[] PROGMEM` and a matching `const size_t NAME_GZ_LEN`.

Reruns are deterministic — gzip with mtime=0 produces identical bytes
for unchanged sources, so arduino-cli's incremental build skips the
recompile.
"""

import gzip
import re
import sys
from pathlib import Path


def minify_css(text: str) -> str:
    """Conservative CSS shrink: strip /* … */ comments and indentation.

    Why minify before gzipping? gzip already encodes repeats efficiently,
    but its dictionary window benefits from any prior reduction. On our
    52 KB UI_BASE_CSS this typically saves another 1-3 KB *after gzip*,
    which can be the difference between the device's lwIP+WiFi TX queue
    keeping up with /style.css and starving mid-transfer on weaker WiFi
    links (notably phones).

    Safety: this strips C-style block comments only — CSS has no line
    comments and `//` inside CSS would be invalid — then trims per-line
    whitespace and drops blank lines. It does NOT touch the inside of
    selectors, `url(…)`, `calc(…)`, attribute matchers with spaces, or
    string literals. The transformation is reversible-by-eye: every
    declaration / selector keeps its own line, just without indent or
    surrounding comments.
    """
    # Strip /* ... */ block comments (non-greedy, multi-line).
    no_comments = re.sub(r'/\*.*?\*/', '', text, flags=re.DOTALL)
    # Trim per-line whitespace + drop blank lines.
    lines = [ln.strip() for ln in no_comments.splitlines()]
    lines = [ln for ln in lines if ln]
    return '\n'.join(lines)


ROOT = Path(__file__).resolve().parent.parent
OUT_DIR = ROOT / "src" / "build"
OUT_DIR.mkdir(parents=True, exist_ok=True)

# Reuse preview/extract.py's macro-aware extractor so we get exactly what
# the C++ compiler would assemble — no second copy of the macro bodies
# to keep in sync.
sys.path.insert(0, str(ROOT / "preview"))
from extract import extract_const, PAGES  # noqa: E402


# ─── Static text assets (Phase 1 — single-source PROGMEM strings) ─────
SIMPLE_ASSETS: list[tuple[str, Path]] = [
    ('UI_BASE_CSS',       ROOT / 'src/web/ui_styles.cpp'),
    ('ICON_SPRITE_SVG',   ROOT / 'src/web/ui_styles.cpp'),
    ('UI_DEMO_JS',        ROOT / 'src/web/ui_demo.cpp'),
    ('UI_HELPERS_JS',     ROOT / 'src/web/ui_styles.cpp'),
    # Per-page JS extracted from the corresponding *_HTML PROGMEM blob
    # so the JS lives in a `.js` file that the agent + IDE can lint.
    # Pilot extraction 2026-05-29; more pages to follow.
    ('HOT_WATER_PAGE_JS', ROOT / 'src/web/routes/hot_water.cpp'),
    ('DASHBOARD_PAGE_JS',             ROOT / 'src/web/routes/dashboard.cpp'),
    ('SCHEDULE_PAGE_JS',              ROOT / 'src/web/routes/schedule.cpp'),
    ('DIAGNOSTICS_PAGE_JS',           ROOT / 'src/web/routes/diagnostics.cpp'),
    ('SYSTEM_PAGE_JS',                ROOT / 'src/web/routes/system.cpp'),
    ('WIZARD_PAGE_JS',                ROOT / 'src/web/routes/wizard.cpp'),
    ('CONFIG_LANDING_PAGE_JS',        ROOT / 'src/web/routes/config_landing.cpp'),
    ('CONFIG_DEVICE_PAGE_JS',         ROOT / 'src/web/routes/config_device.cpp'),
    ('CONFIG_ENERGY_PAGE_JS',         ROOT / 'src/web/routes/config_energy.cpp'),
    ('CONFIG_HOME_ASSISTANT_PAGE_JS', ROOT / 'src/web/routes/config_home_assistant.cpp'),
    ('CONFIG_DATA_SOURCES_PAGE_JS',   ROOT / 'src/web/routes/config_data_sources.cpp'),
    ('SYSTEM_CHECK_PAGE_JS',          ROOT / 'src/web/routes/system_check.cpp'),
    ('SNIFFER_PAGE_JS',               ROOT / 'src/web/routes/sniffer.cpp'),
    ('BLE_PAGE_JS',                   ROOT / 'src/web/routes/ble.cpp'),
    ('UPDATE_PAGE_JS',                ROOT / 'src/web/routes/update.cpp'),
    ('FAULTS_PAGE_JS',                ROOT / 'src/web/routes/faults.cpp'),
    ('INSIGHTS_PAGE_JS',              ROOT / 'src/web/routes/insights.cpp'),
    ('HEATING_PAGE_JS',   ROOT / 'src/web/routes/heating.cpp'),
    ('TRENDS_PAGE_JS',    ROOT / 'src/web/routes/trends.cpp'),
]

# ─── Vendored raw assets ──────────────────────────────────────────────
# Files read directly off disk (no PROGMEM extraction). Used for third-
# party libraries we bundle into flash so the device serves them itself
# instead of users needing internet during dashboard loads.
RAW_ASSETS: list[tuple[str, Path]] = [
    ('UPLOT_JS',  ROOT / 'src/web/vendor/uplot.js'),
    ('UPLOT_CSS', ROOT / 'src/web/vendor/uplot.css'),
]

# ─── HTML pages (Phase 2) ──────────────────────────────────────────────
# Reuse preview/extract.py's PAGES table — its (filename, src, const)
# rows give us both the source file to read and the C++ identifier
# we'll emit a *_GZ alongside.
HTML_PAGES = list(PAGES)


header_lines: list[str] = [
    "// Auto-generated by scripts/gzip-assets.py — DO NOT EDIT.",
    "// Static web assets + HTML pages pre-compressed with gzip -9.",
    "// Served by the device with `Content-Encoding: gzip`; browsers",
    "// decompress transparently. Regenerated on every build.",
    "",
    "#ifndef WEB_ASSETS_GZ_H",
    "#define WEB_ASSETS_GZ_H",
    "",
    "#include <Arduino.h>",
    "",
]

cpp_lines: list[str] = [
    "// Auto-generated by scripts/gzip-assets.py — DO NOT EDIT.",
    "",
    '#include "web_assets_gz.h"',
    "",
]


def emit(name: str, raw: bytes) -> tuple[int, int]:
    """gzip `raw` and append `name_GZ` byte array + length to the
    in-progress header / cpp output buffers."""
    gz = gzip.compress(raw, compresslevel=9, mtime=0)
    header_lines.append(f"extern const uint8_t {name}_GZ[] PROGMEM;")
    header_lines.append(f"extern const size_t  {name}_GZ_LEN;")
    cpp_lines.append(f"const uint8_t {name}_GZ[] PROGMEM = {{")
    for i in range(0, len(gz), 16):
        chunk = gz[i:i + 16]
        cpp_lines.append("  " + ", ".join(f"0x{b:02x}" for b in chunk) + ",")
    cpp_lines.append("};")
    cpp_lines.append(f"const size_t {name}_GZ_LEN = sizeof({name}_GZ);")
    cpp_lines.append("")
    return len(raw), len(gz)


print("[gzip-assets] compressing static assets:")
total_raw = total_gz = 0
for name, path in SIMPLE_ASSETS:
    src = path.read_text()
    extracted = extract_const(src, name)
    # CSS gets minified before gzip. The shrink is small post-gzip
    # (~10-20%) but every byte counts on the device's TCP TX path —
    # see commentary in minify_css.
    if name == 'UI_BASE_CSS':
        before = len(extracted)
        extracted = minify_css(extracted)
        print(f"  {name:<20} (pre-min: {before:>6} → post-min: {len(extracted):>6})")
    raw = extracted.encode('utf-8')
    rb, gb = emit(name, raw)
    total_raw += rb
    total_gz += gb
    print(f"  {name:<20} {rb:>6} → {gb:>5} bytes ({100 * gb / rb:.0f}%)")

print("[gzip-assets] compressing vendored raw assets:")
for name, path in RAW_ASSETS:
    raw = path.read_bytes()
    rb, gb = emit(name, raw)
    total_raw += rb
    total_gz += gb
    print(f"  {name:<20} {rb:>6} → {gb:>5} bytes ({100 * gb / rb:.0f}%)")

print("[gzip-assets] compressing HTML pages:")
header_lines.append("")  # visual break
for filename, src_text, const_name in HTML_PAGES:
    raw = extract_const(src_text, const_name).encode('utf-8')
    rb, gb = emit(const_name, raw)
    total_raw += rb
    total_gz += gb
    print(f"  {const_name:<24} {rb:>6} → {gb:>5} bytes ({100 * gb / rb:.0f}%)")

header_lines += ["", "#endif // WEB_ASSETS_GZ_H", ""]

(OUT_DIR / "web_assets_gz.h").write_text("\n".join(header_lines))
(OUT_DIR / "web_assets_gz.cpp").write_text("\n".join(cpp_lines))

saved = total_raw - total_gz
print(f"  total                  {total_raw:>6} → {total_gz:>5} bytes "
      f"({100 * total_gz / total_raw:.0f}%, saved {saved} bytes)")
print(f"  → {(OUT_DIR / 'web_assets_gz.h').relative_to(ROOT)}")
print(f"  → {(OUT_DIR / 'web_assets_gz.cpp').relative_to(ROOT)}")
