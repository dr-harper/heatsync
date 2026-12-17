#!/usr/bin/env python3
"""
Tiny preview server for the HeatSync UI.

Routes inbound URLs (`/`, `/login`, `/wizard`, …) to the static files
produced by extract.py. Listens on http://localhost:8080.

Run via `./build.sh preview` from the project root.
"""

import http.server
import socketserver
import sys
import webbrowser
from pathlib import Path

DIST = Path(__file__).resolve().parent / "dist"
PORT = int(sys.argv[1]) if len(sys.argv) > 1 else 8080

ROUTES = {
    "/":                    "index.html",
    "/heating":             "heating.html",
    "/hot-water":           "hot-water.html",
    "/schedule":            "schedule.html",
    "/login":               "login.html",
    "/wizard":              "wizard.html",
    # /config = Settings hub landing. v0.9.0 split the legacy /config/
    # general into three focused subpages (device / energy / integrations).
    # /config/general keeps a route here so the device's 301 redirect
    # can be exercised in the docs demo.
    "/config":                "config.html",
    "/config/device":         "config-device.html",
    "/config/energy":         "config-energy.html",
    "/config/home-assistant": "config-home-assistant.html",
    "/config/data-sources":   "config-data-sources.html",
    "/config/api":            "config-api.html",
    "/config/troubleshooting": "config-troubleshooting.html",
    "/config/general":        "config-device.html",  # legacy → device
    "/config/firmware":       "update.html",
    "/config/sensors":        "ble.html",
    "/config/device-info":    "system.html",
    "/ble":                 "ble.html",
    "/sniffer":             "sniffer.html",
    "/diagnostics":         "diagnostics.html",
    "/fsv":                 "fsv.html",
    "/faults":              "faults.html",
    "/insights":            "insights.html",
    "/system":              "system.html",
    "/update":              "update.html",
    "/portal":              "portal.html",
    "/style.css":           "style.css",
    "/demo.js":             "demo.js",
    "/heatsync.js":         "heatsync.js",
    "/icons.svg":           "icons.svg",
    # Per-page JS, extracted into their own .js files during the C.1
    # route-group refactor. The HTML pages reference `<script src='/X.js'>`
    # so the preview server must serve them or the page renders blank.
    "/dashboard.js":              "dashboard.js",
    "/heating.js":                "heating.js",
    "/hot-water.js":              "hot-water.js",
    "/schedule.js":               "schedule.js",
    "/diagnostics.js":            "diagnostics.js",
    "/system.js":                 "system.js",
    "/wizard.js":                 "wizard.js",
    "/config.js":                 "config.js",
    "/config-device.js":          "config-device.js",
    "/config-energy.js":          "config-energy.js",
    "/config-home-assistant.js":  "config-home-assistant.js",
    "/config-data-sources.js":    "config-data-sources.js",
    "/system-check.js":           "system-check.js",
    "/sniffer.js":                "sniffer.js",
    "/ble.js":                    "ble.js",
    "/update.js":                 "update.js",
    "/faults.js":                 "faults.js",
    "/insights.js":               "insights.js",
}

MIMES = {".html": "text/html; charset=utf-8",
         ".css":  "text/css; charset=utf-8",
         ".js":   "application/javascript; charset=utf-8",
         ".svg":  "image/svg+xml; charset=utf-8"}


class Handler(http.server.BaseHTTPRequestHandler):
    def log_message(self, format: str, *args) -> None:  # noqa: ARG002
        sys.stderr.write(f"  {self.command} {self.path}\n")

    def do_GET(self):
        path = self.path.split("?", 1)[0]
        fname = ROUTES.get(path)
        if not fname:
            self.send_error(404, "Not found in route table")
            return
        fpath = DIST / fname
        if not fpath.exists():
            self.send_error(500, "Run preview/extract.py first")
            return
        body = fpath.read_bytes()
        self.send_response(200)
        self.send_header("Content-Type", MIMES.get(fpath.suffix, "text/plain"))
        self.send_header("Cache-Control", "no-store")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)


def main():
    if not DIST.exists():
        sys.stderr.write(f"[serve] {DIST} not found — run extract.py first.\n")
        sys.exit(1)

    url = f"http://localhost:{PORT}/login"
    print(f"\nHeatSync UI preview at {url}")
    print("Try /?demo=1 to start in demo mode\n")
    try:
        webbrowser.open(url)
    except Exception:
        pass

    with socketserver.TCPServer(("", PORT), Handler) as srv:
        try:
            srv.serve_forever()
        except KeyboardInterrupt:
            print("\nStopped.")


if __name__ == "__main__":
    main()
