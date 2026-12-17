# HeatSync — Project Plan

> *Your Samsung heat pump, talking to everything else.*

A standalone Arduino-based controller for Samsung NASA-protocol heat pumps, communicating over the F1/F2 RS-485 bus, exposing entities to Home Assistant via MQTT, injecting BLE-sourced room temperatures, and running a local load-compensation loop. A friendlier, self-contained alternative to the ESPHome-based upstream.

Hardware-locked target: **M5Stack ATOM Lite + Atomic RS485 Base**.

---

## 1. Goals

1. Replace the ESPHome `samsung_ac` component with a standalone Arduino service that does not depend on the ESPHome runtime, dashboard, or YAML pipeline.
2. Reuse the upstream NASA protocol parser (well-decoupled via a `MessageTarget` virtual interface) but strip it of ESPHome dependencies.
3. Integrate cleanly with Home Assistant via MQTT auto-discovery.
4. Add features that are awkward or impossible in ESPHome: BLE room-temp injection, local load compensation, smarter onboarding, cross-project glue (e.g. carbon-aware operation).
5. Operate autonomously when HA, the broker, or the internet are down.

---

## 2. Hardware

| Component | Detail |
|-----------|--------|
| MCU | M5Stack ATOM Lite (ESP32-PICO-D4, single core 240 MHz, 4 MB flash, ~520 KB RAM) |
| Bus interface | M5Stack Atomic RS485 Base (auto DE/RE, TX/RX on Grove pins — verify GPIO22/19 on first wiring) |
| Radio | WiFi + BLE on a single radio — radio coexistence is the principal hardware risk |
| Local UI | One RGB LED (status indicator), one button (mode/recovery) |
| Wiring to heat pump | F1/F2 terminals on the indoor unit. Half-duplex RS-485. |

**Power:** USB during dev; tap from the indoor unit's 12 V supply for production install if convenient.

### Status LED legend (proposed)

| Colour | Meaning |
|--------|---------|
| Green | Bus traffic healthy + MQTT connected |
| Blue (pulse) | MQTT connecting / reconnecting |
| Purple | BLE room temp fresh (<5 min) and injection active |
| Amber | BLE room temp stale — injection paused, unit using its own sensor |
| Red | Fault (bus silent, MQTT down >60 s, load comp emergency stop) |

### Button behaviour (proposed)

| Action | Effect |
|--------|--------|
| Short press | Cycle status display on the LED |
| Long press (3 s) | Enter WiFi AP mode without wiping config |
| Very long press (10 s) | Factory reset (with LED warning before commit) |

---

## 3. Upstream vendoring strategy

Repo: `https://github.com/omerfaruk-aran/esphome_samsung_hvac_bus`, path `components/samsung_ac/`.

### Vendor as-is (with light de-ESPHome work)

| File | Purpose |
|------|---------|
| `protocol.h` / `.cpp` | `Mode`, `FanMode`, `MessageTarget` interface, `ProtocolRequest`, `DecodeResult` |
| `protocol_nasa.h` / `.cpp` | NASA decoder/encoder, full `MessageNumber` enum (0x4000+ registers) |
| `conversions.h` / `.cpp` | Temperature/unit helpers |
| `util.h` / `.cpp` | Bit/byte helpers |

### Skip entirely

- `protocol_non_nasa.*` — NASA-only by design
- `samsung_ac.cpp` / `.h`, `samsung_ac_device.cpp` / `.h` — ESPHome component glue, replaced by `ha_bridge.*`
- `log.cpp` / `.h` — replaced via `compat.h`
- `debug_mqtt.cpp` / `.h` — replaced by our MQTT debug topic

### Required surgery

- `#include "esphome/core/optional.h"` → `std::optional` (C++17 supported on Arduino-ESP32)
- ESPHome `ESP_LOGD/I/W` macros → small `compat.h` mapping to `log_d/log_i/log_w` from the Arduino-ESP32 core
- Keep `esphome::samsung_ac` namespace; isolate it
- Record upstream commit hash in `nasa/UPSTREAM.md`

### Licence

Upstream is GPL-flavoured. Vendoring inherits the licence — confirm exact terms in phase 1 before publishing.

---

## 4. File layout

```
samsung_controller/
├── samsung_controller.ino       # entry: setup() + loop()
├── config.h                     # pins, defaults, firmware version
├── nasa/                        # vendored upstream, NASA-only, de-ESPHome'd
│   ├── UPSTREAM.md              # source repo + commit hash
│   ├── compat.h                 # esphome → arduino shim
│   ├── protocol.{h,cpp}
│   ├── protocol_nasa.{h,cpp}
│   ├── conversions.{h,cpp}
│   └── util.{h,cpp}
├── bus.{h,cpp}                  # RS-485 UART driver (auto DE/RE on Atomic Base)
├── ha_bridge.{h,cpp}            # implements MessageTarget → MQTT publishes
├── mqtt_client.{h,cpp}          # PubSubClient wrapper + HA auto-discovery
├── ble_sensor.{h,cpp}           # NimBLE scanner, sensor registry
├── room_temp_injector.{h,cpp}   # BLE temp → NASA writes (wired-remote spoof first)
├── load_compensation.{h,cpp}    # PI loop → flow-temp writes, with safety rails
├── status_led.{h,cpp}           # ATOM RGB heartbeat
├── onboarding.{h,cpp}           # wizard logic + diagnostic primitives
├── wifi_setup.{h,cpp}           # lifted from led_panel — WiFiManager captive portal
├── web_server.{h,cpp}           # lifted + slimmed: wizard UI, dashboard, OTA
├── persistence.{h,cpp}          # NVS for broker creds, BLE MACs, gains, schedule
└── README.md
```

**Lift from `led_panel`:** `config.h` shape, `wifi_setup.*`, `web_server.*` session-cookie auth + gzipped pages + OTA at `/update`, `persistence.*` NVS pattern. Drop the games/effects bloat.

---

## 5. Phased build

| Phase | Description | Exit criteria |
|------:|-------------|---------------|
| 1 | Scaffold: `.ino` entry, `config.h`, lifted WiFi + persistence + web skeleton | Boots, joins WiFi, serves hello page |
| 2 | Vendor NASA parser + `compat.h` | Compiles cleanly under Arduino-ESP32 |
| 3 | Read-only bus: UART → decoder → Serial + MQTT debug topic | Real packets visible on `samsung/_debug/packets` |
| 4 | MQTT client + HA auto-discovery for one indoor unit + energy sensors | HA shows climate entity, can read state |
| 5 | Status LED state machine | LED reflects bus + MQTT + BLE state |
| 6 | Bus writes: mode / setpoint / fan from HA, with read-back validation | HA controls indoor unit reliably |
| 7 | **Smart onboarding wizard** (bus health, MQTT test, HA verify) | First-time setup walks end-to-end with green ticks |
| 8 | BLE sensor module (NimBLE, Xiaomi LYWSD03MMC ATC + Govee H5075) + visual pairing UI | Web UI shows live RSSI list, user pairs by tap |
| 9 | Room-temp injection: wired-remote spoof first, direct write fallback. Wired-remote conflict check. | Heat pump uses BLE temp as room temp; failsafe trips when BLE goes stale |
| 10 | Load compensation: PI loop, write-validation gating, watchdog, MQTT emergency stop | Loop runs with safety rails; off by default, opt-in from web UI |
| 11 | Status LED + button + history buffer + packet sniffer page + config export/import | Field-friendly diagnostics |
| 12 | Multi-zone averaging, quiet hours, holiday mode, carbon-aware hook subscribing to `carbon_intensity` | Cross-project glue working |

Read-only first (phase 3) is non-negotiable: confirms wiring and parser before any transmission risk.

---

## 6. BLE room-temp injection

```
[BLE sensor] ──BLE──▶ [ATOM] ──NASA write──▶ [Indoor unit]
```

Two injection paths, tried in order:

1. **Pose as wired remote** (`AddressClass::WiredRemote = 0x50`). Indoor units treat the wired remote's reported room temp as authoritative. Clean path.
2. **Direct write to `VAR_in_temp_room_f` (0x4204)** on the indoor unit. Works on some firmware, gets overwritten on others.

### Safety rails

- Clamp injected value to 5–35 °C.
- Stop injecting if BLE goes stale (>5 min, configurable) → LED amber → unit falls back to its own sensor.
- Refuse to inject if a real wired remote (0x50) is heard on the bus, unless user explicitly overrides during onboarding.

### Initial sensor support

- Xiaomi LYWSD03MMC with ATC custom firmware (broadcasts temp in advertising packets — no pairing required)
- Govee H5075
- RuuviTag as stretch goal

### Fallback if BLE coexistence is bad

The BLE module is built behind a clean interface. If WiFi+BLE radio coexistence on the single-core ESP32 proves unstable, swap the implementation for an MQTT subscriber that consumes temps from a separate cheap BLE-MQTT bridge. Zero changes elsewhere.

---

## 7. Load compensation

Closed-loop control over flow temperature, written to `VAR_in_temp_water_outlet_target_f` (0x4247) at ~30 s cadence.

```
flow_target = base_curve(outdoor_temp) + Kp · (setpoint − room_temp) + Ki · ∫error dt
```

### Safety rails (non-negotiable)

- **Hard output clamp:** 25–55 °C (user-configurable, sensible defaults).
- **Watchdog:** if no fresh BLE room temp for >5 min, disable load comp, revert to unit's own logic, publish fault to MQTT.
- **Anti-windup** on the integrator.
- **Emergency stop:** `samsung/_cmd/loadcomp/disable` → instant off.
- **Read-back validation:** after writing flow target, read it back on the next cycle. If silently ignored by unit firmware, back off and alert.
- **Off by default.** Onboarding gates the enable toggle behind a successful write-validation test.

### Tuning UX

Web UI exposes Kp, Ki, base-curve points, output bounds. Live chart of room temp / flow temp / setpoint / comp output over the last hour. Conservative defaults: Kp = 2, Ki = 0.05, two-point curve.

### Carbon-aware hook

External MQTT topic (e.g. `samsung/_cmd/loadcomp/boost`) can override the comp output by ±X °C for a duration. Keeps the comp loop ignorant of the carbon source, lets the `carbon_intensity` project drive nudges in <30 lines of glue. Same hook usable by HA scripts for any "if X then nudge" automation.

---

## 8. Smart onboarding wizard

Diagnostic-first: every step has a green tick or a specific error, never "did it work?".

| Step | Purpose | Works offline? |
|-----:|---------|:---------------:|
| 1 | **Bus health** — listen 30 s before WiFi setup, list detected devices + packet rate, warn on wired remote | ✓ |
| 2 | **WiFi** — captive portal | — |
| 3 | **MQTT broker** with **Test** button — pings broker, distinguishes auth vs DNS vs refused | — |
| 4 | **HA discovery verified** — publish configs, subscribe to `homeassistant/status`, green tick on entity ack | — |
| 5 | **BLE pairing** — live scan list with RSSI bars; user waves sensor near ATOM, taps to pair | ✓ |
| 6 | **Wired-remote conflict check** — re-confirms step 1 finding; offers skip / inject anyway / replace remote | ✓ |
| 7 | **Friendly names** — assign zone names to sensors and indoor units | — |
| 8 | **Load comp opt-in** — write-validation diagnostic gates the enable toggle | — |
| 9 | **Done dashboard** — sensor health table, quick-test buttons, LED legend, backup config link | — |

### Bonus

- **Reverse onboarding:** `samsung/_cmd/diagnose` MQTT topic re-runs steps 1, 4, 5, 8 on demand and publishes a structured report. Great for remote support.
- **First-boot bus health** runs *before* WiFi setup — installers know wiring is good in 30 s, not after MQTT debugging.

---

## 9. Advantages over the ESPHome version

1. **Local autonomy** — schedule, load comp, anti-frost, room-temp injection all keep working with HA / broker / internet down.
2. **Live tuning** — gains, MACs, schedules, mappings editable at runtime; no recompile, no reflash.
3. **Multi-protocol output** — MQTT + REST + Prometheus + Influx + webhooks simultaneously.
4. **Algorithmic freedom** — write whatever C++ we want for control loops; ESPHome YAML lambdas get painful.
5. **Real control UI** — live charts, sensor health page, packet sniffer, schedule editor.
6. **Local history** — rolling 1 h buffer of key signals, rendered as inline SVG. No InfluxDB needed.
7. **Cross-project glue** — carbon-aware operation linked to neighbouring `carbon_intensity` project, presence-aware via `car_detector`, all over MQTT.
8. **Field-friendly recovery** — button-driven AP mode + factory reset, no reflash to recover.
9. **Config import/export** — JSON download/upload for device replacement or cloning.
10. **Better debugging** — built-in sniffer with filter/decode + optional persistent log on LittleFS.

---

## 10. Risks and open questions

| Risk | Mitigation |
|------|------------|
| WiFi + BLE radio coexistence on single-core ESP32 | NimBLE (lighter than Bluedroid), scan in short bursts (5 s every 30 s). Fallback: external BLE-MQTT bridge behind clean interface. |
| Wired-remote spoofing collides with a real remote | Detect 0x50 traffic during onboarding; refuse injection by default if present. |
| Flow-temp writes silently ignored on some firmware | Read-back validation gates load comp; onboarding diagnostic surfaces this before enable. |
| ESPHome → Arduino surgery breaks things | Phase 2 isolates the work; vendor exact upstream commit; record in `nasa/UPSTREAM.md` for future rebases. |
| 4 MB flash limit with web UI + history + BLE | Single gzipped HTML page; short rolling history (1 h @ 30 s = ~120 samples × few fields). |
| Single-core CPU pressure | Profile early. Push BLE off-device if needed. |
| GPL inheritance from upstream | Confirm exact licence terms in phase 1 before publishing. |
| Damage from bad load-comp output | Hard output clamps, watchdog, emergency stop, off-by-default, read-back validation. |

### Open decisions

- Confirm Atomic RS485 Base pinout (GPIO22/19 expected) on first wiring.
- ~~Confirm upstream licence~~ — MIT, confirmed in `src/nasa/UPSTREAM.md`.
- Whether to ship the carbon-aware hook in v1 or v1.1 — currently scoped as phase 12.
- Decide if we want a sample HA dashboard YAML shipped alongside the firmware.

### Deferred (post-v1)

- **Remote access / login from outside the LAN.** Today the controller stays on-LAN; remote control is expected to flow through HA (Nabu Casa, VPN, etc.) or a remotely-reachable MQTT broker. A dedicated remote login path (HTTPS + cloud relay or similar) is out of scope for v1 — revisit when there's a concrete need.
- **Pre-WiFi captive portal already shipped** as part of phase 7+; no longer deferred.

---

## 11. Reference

- Upstream repo: <https://github.com/omerfaruk-aran/esphome_samsung_hvac_bus>
- Upstream NASA docs (linked from repo): <https://docs.samsung-hvac.aran.net.tr>
- M5Stack ATOM Lite: <https://docs.m5stack.com/en/core/ATOM%20Lite>
- M5Stack Atomic RS485 Base: <https://docs.m5stack.com/en/base/Atomic%20RS485%20Base>
- Sibling reference project: `../led_panel` (WiFi + web + persistence patterns lifted from here)
- Potential glue targets: `../carbon_intensity`, `../car_detector`
