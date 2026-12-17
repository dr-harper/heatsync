#!/usr/bin/env python3
"""Replay 5-10 November 2026's weather through the simulated house and the
8 kW unit, and compare with what was metered there (sim/calibration.md).

    python3 sim/validate.py

Uses the house *without* room reference, which is the plain unit.
"""

from __future__ import annotations

from engine import STEP_S, Params, Simulation, UNIT_PRESETS, recorded_weather

# Measured from the 10-second feeds, 5-10 Nov 2026 (sim/calibration.md).
MEASURED = {
    "starts per day": 5.1,
    "run, median min": 139,
    "rest, median min": 23,
    "rests of 10 min or more": 0.57,
    "flow while heating, median °C": 32.7,
    "output while heating, median kW": 1.93,
    "heat per day, kWh": 50.1,
    "room, daily range °C": 1.4,
    "hot-water reheats per day": 0.55,
}


def run(room_control: bool, target: float) -> dict:
    p = Params(roomControl=room_control)
    preset = UNIT_PRESETS["8kw"]
    p.unit, p.capacityKw, p.minKw = "8kw", preset["capacityKw"], preset["minKw"]
    w = recorded_weather()
    # Boots with the target already saved: setting it afterwards would be
    # refused, as on the device, until HeatSync has seen the unit.
    sim = Simulation(p, weather=w, desired=target)
    days = len(w) / 24
    flows, outs = [], []
    warm = 24 * 3600                       # first day settles the model
    heat_at_warm = None
    while sim.t < len(w) * 3600 - STEP_S:
        sim.step()
        b = sim.without
        if heat_at_warm is None and sim.t > warm:
            heat_at_warm = b.heatKwh
        if sim.t > warm and b.mode == "heat":
            flows.append(b.flowC)
            outs.append(b.outputW / 1000)
    b = sim.without
    span = days - 1
    runs = sorted(m for at, m in b.runs if at > warm)
    rests = sorted(m for at, m in b.offs if at > warm)
    by_day: dict[int, list[float]] = {}
    for x in sim.history:
        if x["t"] > warm:
            by_day.setdefault(int(x["t"] // 86400), []).append(x["loungeB"])
    full = [v for v in by_day.values() if len(v) > 1300]
    med = lambda v: v[len(v) // 2] if v else float("nan")
    return {
        "starts per day": sum(1 for s in b.starts if s > warm) / span,
        "run, median min": med(runs),
        "rest, median min": med(rests),
        "rests of 10 min or more": sum(1 for m in rests if m >= 10) / len(rests) if rests else float("nan"),
        "flow while heating, median °C": med(sorted(flows)),
        "output while heating, median kW": med(sorted(outs)),
        "heat per day, kWh": (b.heatKwh - heat_at_warm) / span,
        "room, daily range °C": sum(max(v) - min(v) for v in full) / len(full) if full else float("nan"),
        "hot-water reheats per day": sum(1 for at in b.reheats if at > warm) / span,
    }


def main() -> None:
    a = run(room_control=False, target=23.0)
    b = run(room_control=True, target=23.0)
    print(f"{'':34} {'metered':>9} {'weather comp':>13} {'room stat':>10}")
    for k, v in MEASURED.items():
        print(f"{k:34} {v:9.2f} {a[k]:13.2f} {b[k]:10.2f}")


if __name__ == "__main__":
    main()
