# HeatSync simulator

The firmware's room reference (`src/heat/virtual_setpoint.cpp`) running
on the laptop against a simulated house and heat pump, with a page to
watch and poke it. No device or heat pump needed.

```bash
python3 sim/server.py          # http://localhost:8090
```

Standard library Python and a C++ compiler. The harness rebuilds itself
when the firmware source changes.

## What is real and what isn't

- **Real:** `virtual_setpoint.cpp` and its maths, compiled unchanged.
  Rebooting from the page restarts that process, so it boots from the
  saved config exactly as the device does from NVS.
- **Stand-ins** (`harness/fakes/`): the bus, BLE, MQTT, storage and the
  heat pump model. They carry only what the module calls. A renamed field
  in the firmware breaks the harness build on purpose.
- **Simulated** (`engine.py`): one house twice, with and without room
  reference, same weather and unit. Room air and fabric, a water circuit
  the unit modulates to a weather-curve flow target, a hot-water cylinder,
  defrost and sun. The wired controller sits in a cupboard warmed by
  pipework and the cylinder. The house, radiators and water circuit are
  fitted to a real house; see [calibration.md](calibration.md), and
  `python3 sim/validate.py` for how close it gets.

The bus protocol is not exercised here. That is the next step: the same
simulated house speaking NASA frames to a real board over a USB-to-RS-485
adapter.

## Things to try

- **Reboot HeatSync** mid-heat: the offset should be recovered, not lost.
- **Lose the next 3 writes**: they should be resent, not taken for the
  wired remote.
- **Turn the wired remote**: the change becomes the new lounge target.
- **Sensor offline** for over 15 minutes: the offset eases back to 0.
- **Sends "unavailable"**: ignored, never read as 0 °C.
- **Bus writes off, then room reference off**: the plain target is
  written once writes come back on.
- **Size: 12 kW** on this house: it can't turn down far enough and cycles.
- **Run a bath**: the reheat stops heating and warms the controller's cupboard.
- **Room thermostat off**: weather compensation only, where room reference does nothing.
- **Weather of 5-10 Nov**: replay the calibration week.
