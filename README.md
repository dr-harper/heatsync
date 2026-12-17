<p align="center">
  <img src="site/public/favicon.svg" width="72" height="72" alt="">
</p>

<h1 align="center">HeatSync</h1>

<p align="center">
  <strong>Your Samsung heat pump, talking to everything else.</strong><br>
  A £25 ESP32 board taps the NASA bus your wired remote already uses and turns it into a dashboard, ~50 Home Assistant entities, and an HTTP API — no cloud, no subscription, no account.
</p>

<p align="center">
  <a href="#what-it-does">What it does</a> ·
  <a href="#hardware">Hardware</a> ·
  <a href="#build-and-flash">Build</a> ·
  <a href="#links">Links</a> ·
  <a href="#licence-and-credits">Licence</a>
</p>

<p align="center">
  <a href="https://github.com/dr-harper/heatsync/actions/workflows/ci.yml"><img src="https://github.com/dr-harper/heatsync/actions/workflows/ci.yml/badge.svg" alt="CI"></a>
  <a href="https://github.com/dr-harper/heatsync/actions/workflows/host-tests.yml"><img src="https://github.com/dr-harper/heatsync/actions/workflows/host-tests.yml/badge.svg" alt="Host tests"></a>
  <a href="https://heatsync.dev"><img src="https://img.shields.io/badge/docs-heatsync.dev-0b5" alt="Docs site"></a>
  <a href="LICENSE"><img src="https://img.shields.io/badge/licence-MIT-blue" alt="Licence: MIT"></a>
</p>

---

**HeatSync** reads the proprietary **NASA** protocol Samsung heat pumps speak over their **F1/F2** wires — the same bus the wired remote uses — and turns it into a phone-friendly dashboard, Home Assistant entities, and a bearer-token HTTP API. Smart hot water picks the cheapest, cleanest or warmest hour to heat the tank on its own, no automation needed. Reads are always on; writes (mode, setpoint, schedule) are opt-in — start read-only, enable control when you're comfortable.

> [!NOTE]
> **v0.8, a hobby project shared in the hope it's useful.** Tested on Samsung EHS Mono; more models as people install it. The fuller story — a live demo, an honest comparison against Homely/Havenwise/Samsung's own adapter, and the roadmap — lives at **[heatsync.dev](https://heatsync.dev)**.

<p align="center">
  <img src="https://heatsync.dev/screenshots/dashboard.png" width="23%" alt="Dashboard">
  <img src="https://heatsync.dev/screenshots/heating.png" width="23%" alt="Heating controls">
  <img src="https://heatsync.dev/screenshots/hot-water.png" width="23%" alt="Hot water">
  <img src="https://heatsync.dev/screenshots/insights.png" width="23%" alt="Insights">
</p>
<p align="center"><sub>The device's own web UI, in demo mode. Try it live at <a href="https://heatsync.dev/demo/">heatsync.dev/demo</a>.</sub></p>

## What it does

- 📱 **A dashboard** — room/outdoor temperature, hot water and heating controls, today's cost and carbon, a weather forecast and a weekly energy chart. Served by the device itself; nothing to install.
- 🏠 **Home Assistant entities** — ~50 of them, via MQTT auto-discovery (broker required) or the [HACS integration](https://heatsync.dev/home-assistant/) (no broker, polled).
- 🔌 **An HTTP API** — bearer-token JSON for Grafana, scripts, or whatever else you'd rather drive this from.
- 💧 **Smart hot water** — Tariff (Octopus off-peak windows, auto-detected), Carbon (greenest window from the National Grid forecast), Efficiency (warmest hour for the best COP), or Combo (both). See the [scheduling guide](https://heatsync.dev/dhw-schedule/).
- 📉 **A heat-loss analyser** — fits a thermal model to live bus data and reports your building's heat-loss coefficient and time constant, with confidence growing as more data accumulates.
- 🩺 **A faults catalogue** — ~35 Samsung error codes translated into plain English with a suggested next step, surfaced automatically when one's live.

## Why it exists

The hard part — decoding the NASA protocol — was solved by [`omerfaruk-aran/esphome_samsung_hvac_bus`](https://github.com/omerfaruk-aran/esphome_samsung_hvac_bus). That excellent project is built on **ESPHome** and is the right answer if you're already living in that ecosystem. HeatSync vendors its NASA parser (MIT, full credit in [`src/nasa/UPSTREAM.md`](src/nasa/UPSTREAM.md)) and wraps it in a self-contained Arduino service instead — no YAML, no compile cycle to change a setting, a wizard a homeowner can get through rather than just an installer.

The longer, honest version — what HeatSync is and isn't trying to be — is on the [About page](https://heatsync.dev/about/).

## Hardware

| Part | Why | Approx. cost |
|---|---|---|
| **M5Stack Atom S3 Lite** (ESP32-S3, 8 MB flash) | The MCU — WiFi + Bluetooth, status LED, native USB-C, fits in a 24 mm cube | £10 |
| **M5Atomic RS485 Base** | The bus driver — snaps onto the Atom, A/B terminals for F1/F2 signal plus a 12 V input that takes the indoor unit's V1/V2 power rail directly | £5 |
| **4-core cable, ~2 m** | One pair for signal, one for power. CAT5 works fine. | £2 |

No external power supply needed — the Atom runs off the indoor unit's own 12 V rail. Full wiring diagram, polarity notes, and the F1/F2 vs F3/F4 safety warning are on the [Hardware page](https://heatsync.dev/hardware/).

## Build and flash

```bash
git clone https://github.com/dr-harper/heatsync.git
cd heatsync
./build.sh upload          # compile + flash, auto-detects the USB serial port
```

```bash
./build.sh            # compile only
./build.sh preview    # extract the UI from the C++ source, serve it locally — no hardware needed
./build.sh ota-http    # flash over WiFi once it's on the network
```

`build.sh` wraps `arduino-cli` and pulls in the ESP32 core, NimBLE and PubSubClient on first run. The full first-boot walkthrough — captive portal, Home Assistant pairing, enabling bus writes — is the [First boot guide](https://heatsync.dev/install/).

**No hardware yet?** The [live demo](https://heatsync.dev/demo/) is the exact UI the device serves, populated with synthetic data — click through every page, nothing's a screenshot. The same demo mode (`?demo=1`) is what `./build.sh preview` runs locally.

## Links

| What | Where |
|---|---|
| **Docs + live demo** | [heatsync.dev](https://heatsync.dev) |
| **How it compares** | [Homely, Havenwise, Samsung's MIM-H04EN, OpenEnergyMonitor](https://heatsync.dev/reference/comparison/) |
| **Home Assistant setup** | [MQTT or the HACS integration](https://heatsync.dev/home-assistant/) |
| **Smart hot water** | [Tariff / Carbon / Efficiency / Combo modes](https://heatsync.dev/dhw-schedule/) |
| **Hardware + wiring** | [Parts list, polarity, F1/F2 vs F3/F4 safety](https://heatsync.dev/hardware/) |
| **Roadmap** | [Now / Next / Later / Done](https://heatsync.dev/reference/roadmap/) |
| **Privacy & data** | [every external call the device makes](https://heatsync.dev/privacy/) |
| **Bugs, new-model reports** | [GitHub issues](https://github.com/dr-harper/heatsync/issues) |

## Licence and credits

MIT — see [LICENSE](LICENSE). The NASA protocol parser is vendored from [`omerfaruk-aran/esphome_samsung_hvac_bus`](https://github.com/omerfaruk-aran/esphome_samsung_hvac_bus) with attribution preserved in [`src/nasa/UPSTREAM.md`](src/nasa/UPSTREAM.md). Register identification also draws on [70p4z/samsung-nasa-mqtt](https://github.com/70p4z/samsung-nasa-mqtt) and the [betaphi/NASAKit](https://github.com/betaphi/NASAKit) catalogue.
