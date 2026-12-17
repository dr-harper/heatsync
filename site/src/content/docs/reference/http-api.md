---
title: HTTP API
description: Every HTTP endpoint HeatSync exposes — read, control, integration. Reference for scripts and the HACS integration.
---

Two auth mechanisms — pick whichever fits the caller:

- **Session cookie** — `POST /login` with `password=<web-password>`
  returns a `Set-Cookie` you reuse. Browsers do this automatically.
- **Bearer token** — `Authorization: Bearer <token>` header on
  every request. Generate the token on **Settings → Home Assistant →
  API token**; only the hash is kept on the device.

Responses are JSON unless noted. Errors use a consistent shape:

```json
{ "ok": false, "error": "human-readable reason" }
```

The on-device page **/config/api** is the live, hand-maintained
inventory — open it on your own HeatSync for the same list (54+
endpoints currently). This page mirrors it grouped by purpose.

## Auth

| Method | Path | Notes |
|---|---|---|
| `POST` | `/login` | Form-encoded `password=…`. Returns 302 + cookie. |
| `GET` | `/logout` | Clears the session cookie. |
| `GET` | `/api/auth/token` | Status of the long-lived bearer token (created? when?). |
| `POST` | `/api/auth/token` | Generate a new bearer token; returns the plaintext (shown once, stored hashed). |
| `DELETE` | `/api/auth/token` | Revoke the current token. |

## Read

| Method | Path | Description |
|---|---|---|
| `GET` | `/api/status` | Top-level health — WiFi, MQTT, bus stats, writes counter, BLE inject status. |
| `GET` | `/api/live` | Per-device snapshot — every value HeatSync has decoded. Drives the dashboard and the HACS integration's main poll. |
| `GET` | `/api/system` | Chip info, uptime, reset reason, heap stats. |
| `GET` | `/api/diagnose` | Bundle of `/api/system` + `/api/status` + sniffer head + events. Used by the "Copy snapshot" button and HA's "Download diagnostics". |
| `GET` | `/api/events` | Last ~80 events from the in-RAM ring (boot, OTAs, faults, warnings). |
| `GET` | `/api/events/persisted` | Persistent events that survive reboots (boot count, last error, etc.). |
| `GET` | `/api/bus` | List of NASA addresses seen on the bus. |
| `GET` | `/api/sniffer/recent` | All unique `(source, msgNo)` tuples with last/previous value + change count. Cap 256, chunked-streamed. |
| `POST` | `/api/sniffer/reset` | Zero the sniffer's change counters. |
| `GET` | `/api/ble/sensors` | BLE thermometers seen + paired (empty when BLE compile-disabled). |
| `POST` | `/api/ble/pair` | Pair a sensor by MAC (form `mac=…&name=…`). |
| `POST` | `/api/ble/unpair` | Unpair (form `mac=…`). |

## Energy + cost + carbon

These power the home page widgets and the HACS integration's daily
totals.

| Method | Path | Description |
|---|---|---|
| `GET` | `/api/cost/status` | Today's running totals — `todayPence`, `peakKwh`, `offPeakKwh`, per-mode kWh split, current `rateNowPence` + `bucket` (peak/offPeak). Reset at midnight. |
| `GET` | `/api/energy/daily` | Per-day historical totals (`kwhElec`, `kwhThermal`, `cycles`, `outdoorAvg`). One entry per past day; rolls forward at midnight. |
| `GET` | `/api/carbon/status` | Current gCO₂/kWh from carbonintensity.org.uk for the configured region, plus the 48-slot half-hour forecast. |
| `POST` | `/api/carbon/config` | Form: `enabled`, `postcode`, or `resolve=1` to derive postcode from saved weather lat/lon. |
| `GET` | `/api/weather` | Current weather state + 48 h hourly forecast (Open-Meteo). |
| `POST` | `/api/weather/config` | Save lat/lon (and optional `place` label). |
| `GET` | `/api/weather/geocode?q=<postcode-or-city>` | Resolve a place name to lat/lon. |
| `GET` | `/api/octopus/status` | Stored Octopus credentials state + last lookup result (API key masked). |
| `POST` | `/api/octopus/lookup` | Fire the Octopus account + tariff lookup. Form: `apiKey`, `account` (both optional — falls back to persisted). |
| `POST` | `/api/octopus/apply` | Apply the most recent successful lookup's windows to `tariffWindows[]`. |

## Schedules + scheduling state

| Method | Path | Description |
|---|---|---|
| `GET` | `/api/dhw-schedule/status` | Current DHW schedule decision — mode (0–3), enabled, off-peak flag, status string, reheat-minutes estimate, computed Efficiency/Combo window epochs. |
| `GET` | `/api/schedule/heating` | Weekly heating schedule blocks. |
| `POST` | `/api/schedule/heating` | Replace the weekly heating schedule. |
| `GET` | `/api/dhw-model` | Cylinder-learning state — volume estimate, standing loss, last-reheat duration, cycle count. |
| `GET` | `/api/load-comp/status` | Load-compensation state — current offset, computed error and slope terms. |
| `GET` | `/api/virtual-setpoint/status` | [Room reference](/room-reference/) state: desired target, offset, unit target, reference reading and source, controller reading, compressor idle time. |
| `POST` | `/api/virtual-setpoint/reference` | `value=<0..40>`: a reference room reading, fresh for 15 minutes. |

## Config

| Method | Path | Description |
|---|---|---|
| `GET` | `/api/config` | All persisted settings (passwords, API keys never returned). |
| `POST` | `/api/config` | Form-encoded; only the keys present are updated. Triggers MQTT re-setup when touched. |

Notable fields: `deviceName`, `zoneLabel`, `mqttHost`, `mqttPort`,
`mqttUser`, `mqttPass`, `mqttTopicPrefix`, `haDiscoveryPrefix`,
`haEnabled`, `writesEnabled`, `roomTempInject`, `glycolPercent`,
`dhwSchedEnabled`, `dhwSchedMode` (0=Tariff, 1=Carbon, 2=Efficiency,
3=Combo), `dhwSchedFullTarget`, `dhwSchedMidTarget`,
`dhwSchedHardLimit`, `dhwTankVolumeL`, `tariffWindows[]`,
`tariffPeakPence`, `tariffOffPeakPence`, `loadComp*`, `heatNightOffset`,
`awayActive`, `awaySetbackC`, `boost*`, `vsEnabled`, `vsSource`
(0=freshest, 1=Bluetooth, 2=MQTT/HTTP), `vsMaxOffsetC`, `vsMqttTopic`,
`preferredBssid`.

## Control — writes (require bus writes enabled)

All return `{ "ok": true }` on success, or `400 { ok: false, error: ... }`.

| Method | Path | Body / query | Description |
|---|---|---|---|
| `POST` | `/api/control/dhw-target` | `value=<30..65>` | Set DHW setpoint °C. |
| `POST` | `/api/control/dhw-power` | `on=1|0` | Toggle DHW power. |
| `POST` | `/api/control/dhw-mode` | `mode=eco|standard|power|force` | DHW mode. |
| `POST` | `/api/control/dhw-boost` | (none) | One-shot +5 °C for 1 h. |
| `POST` | `/api/control/heating-mode` | `mode=off|heat|cool|auto` | Heating mode (auto-sets `power=true` for non-off modes). |
| `POST` | `/api/control/heating-target` | `value=<float>` | Set room/zone target. With [Room reference](/room-reference/) on, the reference room's target. |
| `POST` | `/api/control/heating-boost` | (none) | One-shot +1 °C for 1 h. |
| `POST` | `/api/control/water-law-offset` | `value=<-5..+5>` | ±5 °C heating-curve dial. |
| `POST` | `/api/control/heating-curve` | Form: `curveType`, `wl1FlowMax`, `wl1FlowMin`, `wl2FlowMax`, `wl2FlowMin`, `ambMax`, `ambMin` | Write the heating curve shape. |
| `POST` | `/api/control/flow-target` | `value=<15..65>` | Direct flow-temp override (fixed-flow installs). |
| `POST` | `/api/control/fan-mode` | `mode=auto|low|med|high|turbo` | Fan mode (where supported). |
| `POST` | `/api/control/quiet-mode` | `on=1|0` | Quiet (silence) mode toggle. |
| `POST` | `/api/control/legionella` | Form: `enabled`, `day`, `hour`, `targetC`, `durationMin` | Anti-legionella schedule. |
| `POST` | `/api/control/away` | `on=1|0` | Toggle Away setback. |

## Network + diagnostics

| Method | Path | Description |
|---|---|---|
| `GET` | `/api/wifi/scan` | Scan visible WiFi APs (BSSID + RSSI + channel). |
| `POST` | `/api/wifi/select` | Pin to a specific BSSID (form `bssid=AA:BB:...`). Empty = auto-pick strongest matching SSID. |
| `POST` | `/api/wifi/roam` | Force-evaluate auto-roam now, bypassing the 5-min cool-down. |
| `GET` | `/api/net/probe` | DNS + TCP + TLS connectivity probe with explicit mbedTLS error codes. Diagnostic. |

## Calibration

| Method | Path | Description |
|---|---|---|
| `GET` | `/api/baseline` | Baseline-capture state — active, progress, computed delta. |
| `POST` | `/api/baseline/start` | Begin a baseline capture (~10 min idle measurement). |
| `POST` | `/api/baseline/cancel` | Abort an in-progress capture. |

## FSV access

| Method | Path | Description |
|---|---|---|
| `POST` | `/api/fsv/poll` | Kick off a polling cycle — sends a NASA Read request for each known FSV register in rotation, one every 250 ms. |
| `GET` | `/api/fsv/status` | `{ active, index, total, elapsedMs }`. |
| `POST` | `/api/fsv/probe` | One-shot Read for a specific register with caller-spoofed source class (diagnostic). Query: `target=<hex>`, `source=<hex>`. |

## Heat-loss analyser

| Method | Path | Description |
|---|---|---|
| `GET` | `/api/heat-loss/state` | Summary of the analyser's current estimate. |
| `GET` | `/api/heat-loss/bins` | Per-outdoor-temperature-bin samples. |
| `GET` | `/api/heat-loss/events` | Recent cool-down events used as samples. |
| `POST` | `/api/heat-loss/reset` | Wipe the accumulated samples. |

## Firmware updates

| Method | Path | Description |
|---|---|---|
| `GET` | `/api/update/status` | Current version, latest release, install-in-progress flag. |
| `POST` | `/api/update/check` | Fetch the manifest from GitHub Pages right now. |
| `POST` | `/api/update/install` | Begin downloading + flashing the latest release. Device reboots when done. |
| `POST` | `/api/update/config` | Form: `autoCheck`, `autoCheckIntervalH`. |
| `GET`  | `/update` | (Legacy upload page — used by `./build.sh ota-http`.) |
| `POST` | `/update` | Multipart upload of `samsung_controller.ino.bin`. Cookie auth. |

## Wizard

The first-boot onboarding wizard at `/wizard`.

| Method | Path | Description |
|---|---|---|
| `POST` | `/api/wizard/mqtt-test` | Try connecting to the entered MQTT broker. |
| `GET` | `/api/wizard/ha-check` | Confirm HA's `homeassistant/status` was seen. |
| `POST` | `/api/wizard/names` | Save device + zone labels. |
| `POST` | `/api/wizard/complete` | Mark onboarding done, redirect to dashboard. |

## Pages (HTML)

All authenticated; redirect to `/login` if no session — except `?demo=1`
which serves the page with the demo JS shim for screenshots / docs.

`/` (dashboard), `/heating`, `/hot-water`, `/schedule`, `/diagnostics`,
`/sniffer`, `/faults`, `/insights`, `/wizard`, `/config`,
`/config/device`, `/config/energy`, `/config/home-assistant`,
`/config/data-sources`, `/config/api`, `/config/sensors`,
`/config/device-info`, `/config/firmware`.

## Public

| Path | Purpose |
|---|---|
| `/login` | Login form. |
| `/style.css` | Shared stylesheet. |
| `/icons.svg` | Lucide icon sprite. |
| `/heatsync.js` | Demo-mode shim used by `?demo=1` for screenshots. |
| `/favicon.svg` / `/favicon.ico` | SVG mark. |
