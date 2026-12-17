"""A house, a heat pump and its wired controller, simulated side by side
twice: once with HeatSync's room reference driving the unit target, once
with the target simply set to what you want. Same weather, same unit.

What the model has, and where its numbers come from:

- **House**: room air and fabric as two thermal masses (2R2C). The totals
  (heat loss ~170 W/K, background gains ~0.8 kW, ~48 h overall) were fitted
  to six days of 1-minute room temperature and metered heat from the house
  this was built for (sim/calibration.md). How that splits between air and
  fabric could not be identified from mild weather, so the split is a
  physically sensible assumption.
- **Radiators**: Q = K (mean water − room)^1.3, K fitted to the same data.
- **Water circuit**: one thermal mass at the flow rate measured (23 L/min).
  The unit modulates its output to hold a weather-curve flow target and
  stops when it can't turn down far enough and the flow overshoots. This is
  what makes an oversized unit cycle.
- **Hot water**: a cylinder with morning and evening draws. Reheats take
  priority over heating and warm the cupboard the controller sits in.
- **Defrost, capacity loss in the cold, sun**.
- **The unit's own control**: either a room thermostat on the wired
  controller's sensor (what room reference acts on) or weather compensation
  only (where the room target does nothing). Hysteresis and timers are
  plausible guesses; a real unit's come from its FSV settings.
"""

from __future__ import annotations

import math
import random
from dataclasses import asdict, dataclass, field
from typing import Any

from harness import Harness

WEATHER_CSV = __import__('pathlib').Path(__file__).resolve().parent / "data" / "outside-2026-11-05.csv"


def recorded_weather() -> list[float]:
    """Hourly outside temperatures from the calibration week."""
    rows = [line.split(",") for line in WEATHER_CSV.read_text().splitlines()
            if line and not line.startswith(("#", "hour"))]
    return [float(r[1]) for r in rows]

STEP_S = 10                 # simulation step
SENSOR_EVERY_S = 60         # the reference sensor reports this often
HISTORY_EVERY_S = 60        # one chart point per simulated minute
HISTORY_POINTS = 14 * 24 * 60
REFERENCE_TOPIC = "samsung/virtual_setpoint/reference"
CP = 4186.0                 # J/(kg K), water

# capacityKw / minKw at 7 °C outside. The 8 kW row's minimum is the one
# that best reproduces the metered unit's cycling (validate.py); the others
# are rough figures for units of that size, not any model's datasheet.
UNIT_PRESETS = {
    "5kw":  {"label": "5 kW",                 "capacityKw": 5.0,  "minKw": 1.5},
    "8kw":  {"label": "8 kW (metered unit)",  "capacityKw": 8.0,  "minKw": 2.2},
    "12kw": {"label": "12 kW",                "capacityKw": 12.0, "minKw": 3.8},
    "16kw": {"label": "16 kW",                "capacityKw": 16.0, "minKw": 5.0},
}


@dataclass
class Params:
    # The unit
    unit: str = "12kw"
    capacityKw: float = 12.0
    minKw: float = 3.8
    roomControl: bool = True      # room thermostat on the wired controller's sensor
    hystC: float = 0.5            # thermostat: off above target + this, on below target − this
    curveAtMinus3C: float = 39.0  # weather curve (fitted: 37.4 − 0.5 × outside)
    curveAt15C: float = 30.0
    overshootStopC: float = 2.0   # compressor stops when flow exceeds its target by this
    restartBelowC: float = 2.0    # ...and may restart once it falls this far below
    minRunMin: float = 6.0
    minOffMin: float = 8.0       # these three fitted to the metered unit's cycling
    defrost: bool = True
    # Water circuit
    flowLpm: float = 23.0
    waterKjK: float = 600.0       # water, pipework and radiator metal
    radiatorK: float = 104.0     # W/K^1.3, fitted
    # House (totals fitted, split assumed)
    airMjK: float = 10.0
    fabricMjK: float = 20.0
    airToFabricWK: float = 800.0
    ventWK: float = 100.0         # air straight to outside
    fabricOutWK: float = 77.0     # fabric to outside
    gainsW: float = 800.0
    sunW: float = 900.0           # peak solar gain at midday
    # Hot water
    dhw: bool = True
    cylinderL: float = 200.0
    dhwTargetC: float = 52.0
    dhwRestartDropC: float = 12.0
    dhwDrawKwhDay: float = 1.2
    cylinderLossW: float = 30.0
    # Where the wired controller hangs
    sensorBaseC: float = 1.0      # warmer than the lounge, always
    sensorPipeFrac: float = 0.12  # of (water − lounge): pipework in the cupboard
    sensorCylFrac: float = 0.06   # of (cylinder − lounge): the cylinder next to it
    sensorTauMin: float = 15.0
    # Weather (unless a recorded series is replayed)
    outsideMeanC: float = 6.0
    outsideSwingC: float = 4.0
    # The unit's target limits (FSV) and whether HeatSync has seen them
    fsvMinC: float = 16.0
    fsvMaxC: float = 30.0
    fsvKnown: bool = True


@dataclass
class House:
    """One house and its unit."""
    airC: float
    fabricC: float
    waterC: float
    cylinderC: float
    sensorC: float
    targetC: float
    mode: str = "off"             # off | heat | dhw | defrost
    demand: bool = True           # room thermostat calling
    changedAt: float = -1e9
    defrostDue: float = 3600.0
    defrostUntil: float = 0.0
    outputW: float = 0.0          # into the heating water (negative in defrost)
    elecW: float = 0.0
    compHz: float = 0.0
    flowC: float = 0.0
    flowTargetC: float = 0.0
    emitW: float = 0.0
    heatKwh: float = 0.0
    elecKwh: float = 0.0
    starts: list = field(default_factory=list)
    offs: list = field(default_factory=list)   # (time, minutes) of each rest
    runs: list = field(default_factory=list)   # (time, minutes) of each run
    reheats: list = field(default_factory=list)  # time each hot-water reheat began

    @property
    def running(self) -> bool:
        return self.mode != "off"

    def _set(self, mode: str, t: float) -> None:
        if mode == "dhw" and self.mode != "dhw":
            self.reheats.append(t)
        if (mode == "off") != (self.mode == "off"):
            if mode == "off":
                self.runs.append((t, (t - self.changedAt) / 60))
                self.changedAt = t
            else:
                self.starts.append(t)
                if self.changedAt > -1e8:
                    self.offs.append((t, (t - self.changedAt) / 60))
                self.changedAt = t
        self.mode = mode

    def step(self, t: float, dt: float, tout: float, p: Params, rng: random.Random) -> None:
        mdot = p.flowLpm / 60.0                     # kg/s
        cw = p.waterKjK * 1000
        ccyl = p.cylinderL * CP
        derate = min(1.15, max(0.6, 1 + 0.025 * (tout - 7)))
        cap, qmin = p.capacityKw * 1000 * derate, p.minKw * 1000 * derate
        frac = min(1.0, max(0.0, (tout + 3) / 18))
        self.flowTargetC = p.curveAtMinus3C + (p.curveAt15C - p.curveAtMinus3C) * frac
        held = t - self.changedAt

        # Hot water draws: morning and evening, spread over 20 minutes.
        hour = (t / 3600) % 24
        if 7.0 <= hour < 7 + 1 / 3 or 19.0 <= hour < 19 + 1 / 3:
            self.cylinderC -= (p.dhwDrawKwhDay * 3.6e6 / 2) / (20 * 60) * dt / ccyl
        self.cylinderC -= p.cylinderLossW * dt / ccyl            # standing loss, into the cupboard

        # Room thermostat on the controller's own sensor.
        if self.sensorC >= self.targetC + p.hystC:
            self.demand = False
        elif self.sensorC <= self.targetC - p.hystC:
            self.demand = True
        want_heat = self.demand or not p.roomControl

        # ── the unit's decisions ─────────────────────────────────────────
        if self.mode == "defrost" and t >= self.defrostUntil:
            self.mode = "heat"
        if self.mode != "defrost":
            dhw_due = p.dhw and self.cylinderC < p.dhwTargetC - p.dhwRestartDropC
            if self.mode == "dhw":
                if self.cylinderC >= p.dhwTargetC:
                    self._set("off", t)
            elif dhw_due and (self.mode == "heat" or held >= p.minOffMin * 60):
                self._set("dhw", t)
            elif self.mode == "heat":
                overshoot = self.flowC > self.flowTargetC + p.overshootStopC
                if held >= p.minRunMin * 60 and (overshoot or not want_heat):
                    self._set("off", t)
                elif p.defrost and tout < 5 and t >= self.defrostDue:
                    self.mode = "defrost"
                    self.defrostUntil = t + 300
                    self.defrostDue = t + 3600 * (0.75 + 0.5 * rng.random())
            elif want_heat and held >= p.minOffMin * 60 and \
                    self.flowC < self.flowTargetC - p.restartBelowC:
                self._set("heat", t)
                self.outputW = qmin

        # ── output ───────────────────────────────────────────────────────
        cyl_in = 0.0
        if self.mode == "heat":
            # Hold the flow target: replace what the radiators take, plus
            # enough to close the gap in about five minutes.
            want = self.emitW + (self.flowTargetC - self.flowC) * cw / 300
            ramped = min(want, self.outputW + 600 * dt / 60)
            self.outputW = min(cap, max(qmin, ramped))
            sink = self.flowC
        elif self.mode == "dhw":
            cyl_in = 0.8 * cap
            self.outputW = 0.0
            sink = self.cylinderC + 5
        elif self.mode == "defrost":
            self.outputW = -3000.0
            sink = self.flowC
        else:
            self.outputW = 0.0
            sink = self.flowC
        delivered = self.outputW if self.mode != "dhw" else cyl_in
        if self.mode == "off":
            self.elecW = self.compHz = 0.0
        else:
            cop = min(7.0, max(1.5, 0.5 * (sink + 273.15) / max(5.0, sink - tout + 5)))
            self.elecW = (abs(delivered) / cop) if self.mode != "defrost" else 1500.0
            self.compHz = 80.0 if self.mode in ("dhw", "defrost") else 15 + 75 * self.outputW / cap

        # ── physics ──────────────────────────────────────────────────────
        flowing = self.mode != "dhw"                # the diverter sends flow to the cylinder
        self.emitW = p.radiatorK * max(0.0, self.waterC - self.airC) ** 1.3 if flowing else 0.0
        self.waterC += (self.outputW - self.emitW) * dt / cw
        self.cylinderC += cyl_in * dt / ccyl
        self.flowC = self.waterC + (self.outputW / (2 * mdot * CP) if mdot > 0 else 0.0)

        sun = p.sunW * max(0.0, math.sin(math.pi * (hour - 7) / 10)) if 7 <= hour <= 17 else 0.0
        q_air = self.emitW + p.gainsW + sun - p.ventWK * (self.airC - tout) \
            - p.airToFabricWK * (self.airC - self.fabricC)
        q_fab = p.airToFabricWK * (self.airC - self.fabricC) - p.fabricOutWK * (self.fabricC - tout)
        self.airC += q_air * dt / (p.airMjK * 1e6)
        self.fabricC += q_fab * dt / (p.fabricMjK * 1e6)

        aim = self.airC + p.sensorBaseC + p.sensorPipeFrac * max(0.0, self.waterC - self.airC) \
            + p.sensorCylFrac * max(0.0, self.cylinderC - self.airC)
        self.sensorC += (aim - self.sensorC) * min(1.0, dt / (p.sensorTauMin * 60))

        self.heatKwh += max(0.0, delivered) * dt / 3.6e6
        self.elecKwh += self.elecW * dt / 3.6e6


def quantise(v: float) -> float:
    return round(v * 2) / 2


def new_house(p: Params, start: float) -> House:
    sensor = start + p.sensorBaseC + p.sensorPipeFrac * 10
    return House(airC=start, fabricC=start - 0.5, waterC=start + 10, cylinderC=p.dhwTargetC - 2,
                 sensorC=sensor, targetC=21.0)


class Simulation:
    def __init__(self, params: Params | None = None, weather: list[float] | None = None,
                 desired: float = 21.0) -> None:
        self.params = params or Params()
        self.weather = weather          # hourly outside temperatures from t = 0, replayed
        self.first_desired = desired    # what the first boot finds saved
        self.harness = Harness()
        self.reset()

    # ── setup ────────────────────────────────────────────────────────────
    def reset(self) -> None:
        p = self.params
        self.t = 0.0
        # One stream each, so defrosts in one house can't shift the other's.
        self.rng_sensor = random.Random(9)
        self.rng_with = random.Random(10)
        self.rng_without = random.Random(11)
        self.with_hs = new_house(p, 18.5)
        self.without = new_house(p, 18.5)
        self.source = "mqtt"           # or "ble"
        self.sensor_online = True
        self.sensor_garbage = False
        self.bus_writes = True
        self.drop_writes = 0
        self.ble_c: float | None = None
        self.ble_at = 0.0
        self.pending: list[float] = []
        self.history: list[dict] = []
        self.samples: list[float] = []  # times HeatSync measured the offset
        self.seq = 0
        self.events: list[dict] = []
        self.boots = 0
        self.saved = {"enabled": True, "desiredC": self.first_desired, "maxOffsetC": 5.0, "source": 2}
        self._boot("started")

    def _boot(self, why: str) -> None:
        s = self.saved
        src = 1 if self.source == "ble" else 2
        reply = self.harness.boot(s["enabled"], s["desiredC"], s["maxOffsetC"], src)
        self.boots += 1
        self._absorb(reply)
        self.log("sim", f"HeatSync {why}")

    # ── helpers ──────────────────────────────────────────────────────────
    def log(self, who: str, text: str) -> None:
        self.events.append({"t": self.t, "who": who, "text": text})
        del self.events[:-200]

    def _absorb(self, reply: dict) -> None:
        for e in reply.get("events", []):
            self.log("heatsync", e)
        self.saved = reply.get("saved", self.saved)
        for w in reply.get("writes", []):
            if w is None:
                continue
            if self.drop_writes > 0:
                self.drop_writes -= 1
                self.log("sim", f"write of {w:.1f} °C lost on the bus")
            else:
                self.pending.append(w)

    def _unit_clamp(self, v: float) -> float:
        p = self.params
        return quantise(min(max(v, p.fsvMinC), p.fsvMaxC))

    def outside(self) -> float:
        h = self.t / 3600
        if self.weather:
            i = int(h) % len(self.weather)
            a, b = self.weather[i], self.weather[(i + 1) % len(self.weather)]
            return a + (b - a) * (h - int(h))
        p = self.params
        return p.outsideMeanC + p.outsideSwingC * math.sin(2 * math.pi * ((h % 24) - 9) / 24)

    def ms(self) -> int:
        return int(self.t * 1000 + 1000) % (1 << 32)

    # ── one step ─────────────────────────────────────────────────────────
    def step(self) -> None:
        p = self.params
        self.t += STEP_S
        tout = self.outside()

        # Writes queued last step reach the unit now, clamped as the unit would.
        for w in self.pending:
            self.with_hs.targetC = self._unit_clamp(w)
        self.pending = []

        hs = self.with_hs
        if self.sensor_online and int(self.t) % SENSOR_EVERY_S == 0:
            reading = round(hs.airC + self.rng_sensor.gauss(0, 0.05), 1)
            if self.source == "ble":
                self.ble_c, self.ble_at = reading, self.t
            else:
                payload = "unavailable" if self.sensor_garbage else f"{reading:.1f}"
                self._absorb(self.harness.mqtt(REFERENCE_TOPIC, payload))

        ble_age = int((self.t - self.ble_at) * 1000) if self.ble_c is not None else 0
        before = self.harness.last.get("status", {}).get("state")
        reply = self.harness.step(
            self.ms(), hs.targetC, round(hs.sensorC, 1), hs.compHz, self.bus_writes,
            p.fsvMinC if p.fsvKnown else None, p.fsvMaxC if p.fsvKnown else None,
            self.ble_c if self.source == "ble" else None, ble_age,
        )
        self._absorb(reply)
        st = reply.get("status", {})
        # The state stays "offset sampled" until the next tick changes it, and
        # the firmware samples at most every 5 minutes: count a new one on
        # entering the state, or after a full 5 minutes in it.
        if st.get("state") == "offset sampled" and (before != "offset sampled" or
                                                    not self.samples or self.t - self.samples[-1] >= 300):
            self.samples.append(self.t)

        desired = self.saved.get("desiredC") or 21.0
        self.without.targetC = self._unit_clamp(desired)
        hs.step(self.t, STEP_S, tout, p, self.rng_with)
        self.without.step(self.t, STEP_S, tout, p, self.rng_without)

        if int(self.t) % HISTORY_EVERY_S == 0:
            self.seq += 1
            self.history.append({
                "seq": self.seq, "t": self.t, "outC": round(tout, 2),
                "lounge": round(hs.airC, 2), "cupboard": round(hs.sensorC, 2),
                "unitTarget": hs.targetC, "desired": desired,
                "offset": st.get("offsetC"), "reference": st.get("referenceC"),
                "kw": round(max(0.0, hs.outputW) / 1000, 2), "mode": hs.mode,
                "flow": round(hs.flowC, 1), "flowTarget": round(hs.flowTargetC, 1),
                "cylinder": round(hs.cylinderC, 1),
                "loungeB": round(self.without.airC, 2),
                "kwB": round(max(0.0, self.without.outputW) / 1000, 2),
            })
            del self.history[:-HISTORY_POINTS]

    # ── actions from the page ────────────────────────────────────────────
    def act(self, action: str, value: Any = None) -> None:
        h = self.harness
        if action == "desired":
            r = h.desired(float(value))
            self.log("you", f"want {float(value):.1f} °C in the lounge" + ("" if r.get("ok") else " (refused)"))
            self._absorb(r)
        elif action == "remote":
            v = self._unit_clamp(self.with_hs.targetC + float(value))
            self.with_hs.targetC = v
            self.log("you", f"turned the wired remote to {v:.1f} °C")
        elif action == "enabled":
            self.log("you", f"room reference {'on' if value else 'off'}")
            self._absorb(h.enable(bool(value)))
        elif action == "busWrites":
            self.bus_writes = bool(value)
            self.log("you", f"bus writes {'on' if value else 'off'}")
        elif action == "reboot":
            self._boot("rebooted")
        elif action == "dropWrites":
            self.drop_writes = int(value)
            self.log("you", f"the next {int(value)} writes will be lost")
        elif action == "sensorOnline":
            self.sensor_online = bool(value)
            self.log("you", f"reference sensor {'back' if value else 'offline'}")
        elif action == "sensorGarbage":
            self.sensor_garbage = bool(value)
            self.log("you", "sensor now sends 'unavailable'" if value else "sensor sends numbers again")
        elif action == "source":
            self.source = "ble" if value == "ble" else "mqtt"
            self.log("you", f"reference over {self.source.upper()}")
            self._boot("rebooted to change source")
        elif action == "hotWater":
            self.with_hs.cylinderC = self.without.cylinderC = self.params.dhwTargetC - self.params.dhwRestartDropC - 1
            self.log("you", "ran a bath: cylinder needs a reheat")
        elif action == "replay":
            self.weather = recorded_weather() if value else None
            self.log("you", "weather: the calibration week, 5–10 Nov" if value else "weather: steady day–night cycle")
        elif action == "reset":
            self.reset()
        else:
            raise ValueError(f"unknown action {action}")

    def set_params(self, changes: dict) -> None:
        p = self.params
        if "unit" in changes and changes["unit"] in UNIT_PRESETS:
            preset = UNIT_PRESETS[changes["unit"]]
            p.unit, p.capacityKw, p.minKw = changes["unit"], preset["capacityKw"], preset["minKw"]
        for k, v in changes.items():
            if k == "unit" or not hasattr(p, k):
                continue
            cur = getattr(p, k)
            setattr(p, k, bool(v) if isinstance(cur, bool) else float(v))
        self.log("you", "changed " + ", ".join(sorted(changes)))

    # ── what the page shows ──────────────────────────────────────────────
    def stats(self, hours: float = 24) -> dict:
        span = hours * 3600
        since = self.t - span
        pts = [x for x in self.history if x["t"] > since]

        def mean(key: str):
            vals = [x[key] for x in pts if x[key] is not None]
            return round(sum(vals) / len(vals), 2) if vals else None

        def rests(house: House) -> list[float]:
            return sorted(m for (at, m) in house.offs if at > since)

        def median(v: list[float]):
            return round(v[len(v) // 2], 1) if v else None

        def share_long(v: list[float]):
            return round(sum(1 for m in v if m >= 10) / len(v), 2) if v else None

        r, rb = rests(self.with_hs), rests(self.without)
        return {
            "loungeMean24h": mean("lounge"), "loungeMean24hB": mean("loungeB"),
            "desiredMean24h": mean("desired"),
            "starts24h": sum(1 for s in self.with_hs.starts if s > since),
            "starts24hB": sum(1 for s in self.without.starts if s > since),
            "restMedianMin": median(r), "restMedianMinB": median(rb),
            "restsOver10": share_long(r), "restsOver10B": share_long(rb),
            "offsetSamples24h": sum(1 for s in self.samples if s > since),
            "heatKwh": round(self.with_hs.heatKwh, 1), "heatKwhB": round(self.without.heatKwh, 1),
            "elecKwh": round(self.with_hs.elecKwh, 1), "elecKwhB": round(self.without.elecKwh, 1),
        }

    def snapshot(self, since: int) -> dict:
        hs = self.with_hs
        return {
            "t": self.t,
            "seq": self.seq,
            "points": [x for x in self.history if x["seq"] > since],
            "events": self.events[-60:],
            "heatsync": self.harness.last.get("status", {}),
            "saved": self.saved,
            "ha": self.harness.last.get("ha", {}),
            "unit": {
                "mode": hs.mode, "running": hs.running, "targetC": hs.targetC,
                "cupboardC": round(hs.sensorC, 1), "loungeC": round(hs.airC, 2),
                "flowC": round(hs.flowC, 1), "flowTargetC": round(hs.flowTargetC, 1),
                "outputKw": round(hs.outputW / 1000, 2), "compHz": round(hs.compHz, 1),
                "cylinderC": round(hs.cylinderC, 1), "outsideC": round(self.outside(), 1),
                "demand": hs.demand,
            },
            "controls": {
                "source": self.source, "sensorOnline": self.sensor_online,
                "sensorGarbage": self.sensor_garbage, "busWrites": self.bus_writes,
                "dropWrites": self.drop_writes, "boots": self.boots,
                "replay": bool(self.weather),
            },
            "params": asdict(self.params),
            "presets": UNIT_PRESETS,
            "stats": self.stats(),
        }
