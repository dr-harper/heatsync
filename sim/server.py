#!/usr/bin/env python3
"""HeatSync simulator: the firmware's room reference running against a
simulated house and heat pump, with a page to watch and poke it.

    python3 sim/server.py            # http://localhost:8090
    python3 sim/server.py --port 9000

Standard library only. Needs a C++ compiler for the harness.
"""

from __future__ import annotations

import argparse
import json
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from urllib.parse import parse_qs, urlparse

from engine import STEP_S, Simulation

PAGE = Path(__file__).resolve().parent / "ui.html"
SPEEDS = [1, 60, 300, 900, 3600]


class Runner:
    """Steps the simulation in the background at `speed` simulated seconds
    per real second. Every access to the simulation holds the lock."""

    def __init__(self) -> None:
        self.sim = Simulation()
        self.lock = threading.Lock()
        self.speed = 300
        self.paused = False
        self.error: str | None = None   # why stepping stopped; Reset clears it
        threading.Thread(target=self._loop, daemon=True).start()

    def _loop(self) -> None:
        owed = 0.0
        last = time.monotonic()
        while True:
            time.sleep(0.02)
            now = time.monotonic()
            if not self.paused:
                owed += (now - last) * self.speed / STEP_S
            last = now
            steps = min(int(owed), 400)
            owed = min(owed - steps, 400)
            if steps and self.error is None:
                with self.lock:
                    try:
                        for _ in range(steps):
                            self.sim.step()
                    except Exception as e:  # noqa: BLE001 - shown on the page, not lost in a thread
                        self.error = f"{type(e).__name__}: {e}"
                        self.paused = True
                        print(f"simulation stopped: {self.error}", flush=True)


runner = Runner()


class Handler(BaseHTTPRequestHandler):
    def log_message(self, format: str, *args) -> None:  # noqa: A002 - quiet
        return

    def _json(self, body: dict, status: int = 200) -> None:
        data = json.dumps(body).encode()
        self.send_response(status)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(data)))
        self.send_header("Cache-Control", "no-store")
        self.end_headers()
        self.wfile.write(data)

    def do_GET(self) -> None:
        url = urlparse(self.path)
        if url.path in ("/", "/index.html"):
            data = PAGE.read_bytes()
            self.send_response(200)
            self.send_header("Content-Type", "text/html; charset=utf-8")
            self.send_header("Content-Length", str(len(data)))
            self.end_headers()
            self.wfile.write(data)
        elif url.path == "/api/state":
            since = int(parse_qs(url.query).get("since", ["0"])[0])
            with runner.lock:
                snap = runner.sim.snapshot(since)
            snap.update({"speed": runner.speed, "paused": runner.paused, "speeds": SPEEDS,
                         "error": runner.error})
            self._json(snap)
        else:
            self._json({"error": "not found"}, 404)

    def do_POST(self) -> None:
        length = int(self.headers.get("Content-Length") or 0)
        try:
            body = json.loads(self.rfile.read(length) or b"{}")
        except json.JSONDecodeError:
            return self._json({"error": "bad json"}, 400)
        path = urlparse(self.path).path
        try:
            with runner.lock:
                if path == "/api/action":
                    action = body.get("action", "")
                    runner.sim.act(action, body.get("value"))
                    if action == "reset":           # a fresh HeatSync process
                        runner.error, runner.paused = None, False
                elif path == "/api/params":
                    runner.sim.set_params(body)
                elif path == "/api/speed":
                    if "speed" in body:
                        runner.speed = int(body["speed"])
                    if "paused" in body:
                        runner.paused = bool(body["paused"])
                else:
                    return self._json({"error": "not found"}, 404)
        except (ValueError, TypeError) as e:
            return self._json({"error": str(e)}, 400)
        except RuntimeError as e:                    # the HeatSync process died
            runner.error, runner.paused = f"RuntimeError: {e}", True
            return self._json({"error": runner.error}, 500)
        self._json({"ok": True})


def main() -> None:
    ap = argparse.ArgumentParser(description="HeatSync simulator")
    ap.add_argument("--port", type=int, default=8090)
    args = ap.parse_args()
    server = ThreadingHTTPServer(("127.0.0.1", args.port), Handler)
    print(f"HeatSync simulator on http://localhost:{args.port}")
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        pass
    finally:
        runner.sim.harness.stop()


if __name__ == "__main__":
    main()
