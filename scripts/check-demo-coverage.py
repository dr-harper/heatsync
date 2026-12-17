#!/usr/bin/env python3
"""Audit: every GET fetch() call in the web UI must have a matching
synthetic-data stub in ui_demo.cpp, so the docs-site /demo/ doesn't
end up with empty cards or broken pages.

Exits non-zero (with a clear list) if anything is missing. Run locally
before pushing, and in CI as a fast-fail step before the build.

Heuristic: POST/PUT/DELETE calls are handled by the catch-all
`if (path.startsWith('/api/'))` shim in ui_demo.cpp that returns
{ok:true,saved:1}. Reads need a real payload.

Suppress a false positive by adding the path to ALLOW_MISSING below
with a short reason — e.g. an endpoint that intentionally has no
demo equivalent (like a hardware self-test that can't be faked).
"""

import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
WEB_PATH = ROOT / 'src' / 'web' / 'web_server.cpp'
DEMO_PATH = ROOT / 'src' / 'web' / 'ui_demo.cpp'
# ADR-013: also scan the Preact UI for fetch() calls. Most go through
# lib/data-source/device-http.ts's LOCAL_ENDPOINTS table.
PREACT_DIR = ROOT / 'cloud' / 'web-preact' / 'src'

# Endpoints that legitimately have no demo stub. Add with a short
# justification — reviewers should be sceptical of every entry here.
ALLOW_MISSING: dict[str, str] = {
    # Binary download of the post-panic ELF backtrace from the coredump
    # partition. Response is application/octet-stream; no meaningful
    # JSON shape. The companion /api/coredump/info IS demoed for the
    # dashboard "is there a dump?" indicator.
    '/api/coredump': 'binary ELF download, not demoable as JSON',
}


def scan_source(text: str, read_calls: set, write_calls: set) -> None:
    """Extract fetch('/api/...') calls from a source blob, dropping the
    path into `read_calls` or `write_calls` based on whether a POST-
    class method appears nearby.

    Also picks up the Preact LOCAL_ENDPOINTS entries in
    lib/data-source/device-http.ts — both raw-string endpoints and
    the function-builder ones (matched by their template-literal
    pattern `/api/...?...`).
    """
    pattern = re.compile(
        r"""fetch\(\s*['"`](/api/[A-Za-z0-9_\-/]+)([^)]{0,300})""",
        re.DOTALL,
    )
    for m in pattern.finditer(text):
        path = m.group(1)
        ctx = m.group(2)
        if re.search(r"""method\s*:\s*['"](POST|PUT|DELETE|PATCH)['"]""", ctx):
            write_calls.add(path)
        else:
            read_calls.add(path)

    # Preact LOCAL_ENDPOINTS: entries like
    #   dhw_boost: "/api/control/dhw-boost",
    # or
    #   set_dhw_target: (p) => `/api/control/dhw-target?value=...`,
    # Both are POST-side (commands), so they land in write_calls
    # regardless of whether a `method: 'POST'` appears in context.
    endpoint_pat = re.compile(
        r"""["'`](/api/[A-Za-z0-9_\-/]+)(?:\?[^"'`]*)?["'`]""",
        re.DOTALL,
    )
    # Only apply this fallback within TypeScript/JavaScript-looking
    # files — writers already tag POST via fetch's method: option in
    # web_server.cpp so we don't want to double-count reads there.
    if 'LOCAL_ENDPOINTS' in text:
        # crude scope: whichever LOCAL_ENDPOINTS block is present
        block_start = text.find('LOCAL_ENDPOINTS')
        if block_start >= 0:
            for m in endpoint_pat.finditer(text[block_start:]):
                write_calls.add(m.group(1))


def main() -> int:
    web = WEB_PATH.read_text()
    demo = DEMO_PATH.read_text()

    read_calls: set[str] = set()
    write_calls: set[str] = set()

    # Scan the legacy PROGMEM UI first (still the majority of the surface).
    scan_source(web, read_calls, write_calls)

    # Then any Preact source that talks to /api/*. Non-existent
    # directory is fine — it means the ADR-013 migration hasn't
    # started on this checkout.
    if PREACT_DIR.is_dir():
        for f in PREACT_DIR.rglob('*'):
            if f.suffix not in {'.ts', '.tsx', '.js', '.jsx'}:
                continue
            scan_source(f.read_text(), read_calls, write_calls)

    demo_routes: set[str] = set()
    for m in re.finditer(r"""['"`](/api/[A-Za-z0-9_\-/]+)['"`]\s*:""", demo):
        demo_routes.add(m.group(1))

    missing = sorted((read_calls - demo_routes) - set(ALLOW_MISSING))

    if missing:
        print("ERROR: demo-coverage gap.", file=sys.stderr)
        print(file=sys.stderr)
        print("These read endpoints have no synthetic-data stub in", file=sys.stderr)
        print(f"{DEMO_PATH.relative_to(ROOT)}, so the /demo/ site will render", file=sys.stderr)
        print("empty cards or broken pages for the features that depend on them:", file=sys.stderr)
        print(file=sys.stderr)
        for ep in missing:
            print(f"  ❌  {ep}", file=sys.stderr)
        print(file=sys.stderr)
        print("Fix: add a `'/api/...': () => ({ ... })` entry to the `fake`", file=sys.stderr)
        print("table in ui_demo.cpp. Shape it like the real response so", file=sys.stderr)
        print("the rendering code is happy. Or — if there's a genuine", file=sys.stderr)
        print("reason it can't be demoed — list it in ALLOW_MISSING in", file=sys.stderr)
        print("scripts/check-demo-coverage.py with a justification.", file=sys.stderr)
        return 1

    print(f"OK: {len(read_calls)} read endpoints all stubbed", end='')
    if ALLOW_MISSING:
        print(f" ({len(ALLOW_MISSING)} explicitly allowed)")
    else:
        print()
    print(f"  ({len(write_calls)} write endpoints — catch-all handles those)")
    return 0


if __name__ == '__main__':
    sys.exit(main())
