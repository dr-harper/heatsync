# Where the simulator's numbers come from

Calibrated against 5-10 November 2026 in one real house: an 8 kW air-to-water
unit with radiators and a hot-water cylinder, metered every 10 s by the
public emoncms feeds behind the blog's heat pump page (heat, flow, return,
flow rate, cylinder; room every minute; outside hourly). It is a different
unit from the Samsung HeatSync talks to. What carries over is the house,
the radiators and the water circuit, not Samsung's control logic.

## Fitted

| | Value | How |
|---|---|---|
| Heat loss | ~170 W/K (~4 kW at −3 °C, 21 °C inside) | least squares, room temperature against metered heat |
| Background gains | ~0.8 kW | same fit (people, appliances, cylinder losses) |
| Overall time constant | ~48 h | same fit; room tracked within 0.3 °C rms |
| Radiators | Q = 104 (mean water − room)^1.3 W | median while heating |
| Weather curve | flow ≈ 37.4 − 0.5 × outside | regression while heating |
| Flow rate | 23 L/min | median while running |

## Assumed

- **Air and fabric split.** Six mild days cannot separate them; the fit
  collapses to one mass. The split (10 + 20 MJ/K) keeps the fitted totals.
- **The unit's control.** Overshoot stop 2 °C, restart 2 °C below target, 8
  minutes minimum off and a 2.2 kW floor reproduce the metered cycling
  best (`validate.py`). Real values live in the unit's FSV settings.
- **Other unit sizes.** Floors for 5, 12 and 16 kW are rough figures, not
  any datasheet.
- **The controller's cupboard.** How much it warms from pipework and the
  cylinder is a guess; it is the knob that sets the size of the offset.
- **Hot water, defrost, sun.** Plausible shapes, sized so reheats happen
  about as often as metered.

## How close it gets

`python3 sim/validate.py` replays that week's weather through the plain
house with the 8 kW unit on weather compensation:

| | Metered | Simulated |
|---|---|---|
| Starts per day | 5.1 | 7.1 |
| Run, median | 139 min | 53 min |
| Rest, median | 23 min | 21 min |
| Flow while heating, median | 32.7 °C | 35.2 °C |
| Output while heating, median | 1.9 kW | 2.2 kW |
| Heat per day | 50.1 kWh | 49.4 kWh |
| Hot-water reheats per day | 0.55 | 0.65 |
| Room, daily range | 1.4 °C | 0.9 °C |

Energy and flow temperatures are close. Cycling is right in kind, short by
about half on run length. The room swings less than the real one, which
has people and cooking in it.
