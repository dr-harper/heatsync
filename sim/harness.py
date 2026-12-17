"""Build and drive sim/harness/harness.cpp: the firmware's real virtual
setpoint compiled for the laptop. One command per line in, one JSON object
per line out; see the comment at the top of harness.cpp."""

from __future__ import annotations

import json
import math
import shutil
import subprocess
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
SIM = ROOT / "sim"
BINARY = SIM / ".build" / "harness"
SOURCES = [
    SIM / "harness" / "harness.cpp",
    ROOT / "src" / "heat" / "virtual_setpoint.cpp",
    ROOT / "src" / "heat" / "virtual_setpoint.h",
    ROOT / "src" / "heat" / "virtual_setpoint_math.h",
    *sorted((SIM / "harness" / "fakes").rglob("*.h")),
]


def build() -> Path:
    """Compile the harness if any source is newer than the binary."""
    if BINARY.exists():
        built = BINARY.stat().st_mtime
        if all(s.stat().st_mtime <= built for s in SOURCES):
            return BINARY
    cxx = shutil.which("c++") or shutil.which("clang++") or shutil.which("g++")
    if not cxx:
        raise SystemExit("No C++ compiler found (c++, clang++ or g++).")
    BINARY.parent.mkdir(parents=True, exist_ok=True)
    cmd = [
        cxx, "-std=c++17", "-O1", "-Wall", "-Wextra",
        "-I", str(SIM / "harness" / "fakes"), "-I", str(ROOT),
        str(SIM / "harness" / "harness.cpp"),
        str(ROOT / "src" / "heat" / "virtual_setpoint.cpp"),
        "-o", str(BINARY),
    ]
    result = subprocess.run(cmd, capture_output=True, text=True)
    if result.returncode != 0:
        raise SystemExit(f"Harness build failed:\n{result.stderr}")
    return BINARY


def fmt(v: float | None) -> str:
    if v is None or (isinstance(v, float) and math.isnan(v)):
        return "nan"
    return f"{v:.3f}"


class Harness:
    """One running HeatSync. restart() is a reboot: the process (and every
    static in the module) goes, and the next one boots from the saved config."""

    def __init__(self) -> None:
        self.binary = build()
        self.proc: subprocess.Popen | None = None
        self.last: dict = {}

    def boot(self, enabled: bool, desired: float | None, max_offset: float, source: int) -> dict:
        self.stop()
        self.proc = subprocess.Popen(
            [str(self.binary)], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
            stderr=subprocess.DEVNULL, text=True, bufsize=1,
        )
        return self.send(f"boot {int(enabled)} {fmt(desired)} {fmt(max_offset)} {source} -")

    def stop(self) -> None:
        if self.proc:
            if self.proc.poll() is None:
                self.proc.kill()
                self.proc.wait()
            for pipe in (self.proc.stdin, self.proc.stdout):
                try:
                    pipe and pipe.close()
                except OSError:
                    pass                             # already broken
        self.proc = None

    def send(self, line: str) -> dict:
        if not (self.proc and self.proc.stdin and self.proc.stdout):
            raise RuntimeError("harness not running")
        try:
            self.proc.stdin.write(line + "\n")
            self.proc.stdin.flush()
            out = self.proc.stdout.readline()
        except OSError as e:                         # broken pipe: it died
            raise RuntimeError(f"harness exited ({e})") from e
        if not out:
            raise RuntimeError("harness exited")
        self.last = json.loads(out)
        return self.last

    def step(self, ms: int, target: float | None, room: float | None, comp: float,
             writes: bool, fsv_min: float | None, fsv_max: float | None,
             ble_c: float | None, ble_age_ms: int) -> dict:
        return self.send(
            f"step {ms} 1 {fmt(target)} {fmt(room)} {fmt(comp)} {int(writes)} "
            f"{fmt(fsv_min)} {fmt(fsv_max)} {fmt(ble_c)} {ble_age_ms}"
        )

    def desired(self, c: float) -> dict:
        return self.send(f"desired {fmt(c)}")

    def enable(self, on: bool) -> dict:
        return self.send(f"enable {int(on)}")

    def mqtt(self, topic: str, payload: str) -> dict:
        return self.send(f"mqtt {topic} {payload}")
