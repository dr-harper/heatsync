# ADR-002: On-die temp sensor is unreliable — baseline-capture for delta
Status: accepted
Date: 2026-05-25

## Context

The ESP32-PICO-D4 has an on-die temperature sensor exposed via
`temperatureRead()`. It is famously inaccurate:

- **±20 °C random offset between individual chips**, documented by
  Espressif and corroborated by community testing.
- The sensor sits on the digital die, so it reads the *junction
  temperature of the digital cores*, biased by their own dissipation.
- Within a single chip, sample-to-sample jitter is ~±3 °C.

On the specific Atom Lite unit running HeatSync, the sensor reports
**~90–92 °C** with the full firmware running, and **~80–82 °C** with
a bare-metal sketch (CPU @ 80 MHz, WiFi off, nothing else doing any
work). Empty-sketch idle is supposed to read close to ambient (~25
°C) — the +55–60 °C delta from ambient on this die is sensor bias,
not silicon temperature.

We spent ~3 hours of an interactive debugging session trying to
reduce the reading by:

- Capping CPU at 80 MHz (no measurable effect)
- Adding `vTaskDelay(2)` yield to the main loop (dropped Core 1 from
  100 % spin to ~0 % CPU; reading moved ~1 °C)
- BLE scan duty cycle from 50 % to 2.5 %
- WiFi modem-sleep

None of these moved the reading more than 1–2 °C. The bare-metal
sketch test settled it: the absolute number is meaningless on this
die.

## Decision

**Treat the absolute chip-temp reading as uncalibrated.** Use it
*only* as a delta from a captured baseline.

### Baseline-capture pattern

`/config/device-info` has a "Capture baseline (10 min)" button that
triggers a controlled measurement:

1. **8 minutes settling** — pauses BLE scan, MQTT publishes, and all
   HTTPS background fetches (carbon, weather, updater). Web UI and
   bus RX stay up. Chip reaches a thermal equilibrium representative
   of "this firmware, idle, this room".
2. **2 minutes sampling** — reads `temperatureRead()` once per
   second; computes the mean and stddev of 120 samples.
3. **Persist** — mean + stddev + capture timestamp written to NVS
   under the `baseline` namespace. Surfaced in the Device-info card
   on subsequent loads.
4. **Display delta** — the live "Chip temp" row shows the absolute
   reading, plus a `Δ vs baseline` row that's the meaningful number.

The baseline must be re-captured if the ambient changes significantly
(season transition, moved location).

### What we ruled out

- **Calibration constant in NVS, hand-tuned**: requires every user
  to do something with a reference thermometer. Defeats the
  point of an unattended IoT device.
- **eFuse calibration value** (some ESP32 variants store one):
  ESP32-PICO-D4 doesn't expose a per-chip calibration in eFuse for
  the temp sensor.
- **External I²C temp sensor** (BME280, SHT4x): would give us
  ambient temperature but doesn't tell us silicon temperature, and
  needs hardware mods. Maybe interesting for a future v1.0 with
  the AtomS3R that has a built-in TVOC/temp sensor module.

## Consequences

- The reading is now correctly framed in the UI as "Δ from baseline"
  rather than an absolute danger signal. Users no longer panic at
  "92 °C" when their device is actually fine.
- **Anything reading `temperatureRead()` in firmware** should also
  express results as deltas — don't compare against a hard-coded
  threshold like `> 80 °C` unless you've calibrated for *this* chip.
  A future "thermal throttle" feature, if we add one, should
  reference `baseline + offset` rather than a fixed °C value.
- **Per-device calibration is non-portable.** When firmware is
  flashed to a different physical device, the NVS baseline is
  meaningless. Re-capture is required. We don't have a way to detect
  this automatically; relying on user judgement.
- The AtomS3 (per ADR-001's migration plan) has a better-documented
  temp sensor. When we port, re-validate this decision — it might
  become reasonable to trust the absolute reading there.

## Status update (2026-05-29) — Atom S3 Lite first readings

Hardware migrated; first chip-temp observations:

| | PICO-D4 idle (full fw) | S3 Lite idle (full fw) |
|---|---|---|
| `temperatureRead()` | ~90-92 °C | **53.7-54.7 °C** |
| Above ~22 °C ambient | +68 °C | **+32 °C** |
| Stability across 7 min | ±3 °C jitter | **+1.0 °C drift, no jitter** |

The S3 reading looks *plausible enough to potentially trust*, but I'm
not retiring the baseline-capture pattern yet — three things still need
data before changing the policy:

1. **Sample size is N=1** (one S3 die). The PICO-D4 spec sheet's ±20 °C
   chip-to-chip variance applies to S3 too. Need readings from at least
   one more unit before claiming "trust absolute".
2. **No under-load data.** All current readings are at idle. The bus
   isn't pushing many packets per second, no HTTPS in flight, no MQTT
   traffic. The interesting question is what the reading does during
   a carbon fetch + BLE scan + active bus RX.
3. **No ambient cross-check.** The +32 °C above-ambient delta is
   suggestive but I haven't put a calibrated reference thermometer
   on the case.

**Provisional stance:** on the S3, the absolute number is *probably*
within 5 °C of silicon temperature instead of 60 °C off. Still treat
deltas as the meaningful signal in user-facing UI; tighten this if N=2
on the second device + load-test data agree.
