---
title: How HeatSync compares
description: Honest feature comparison of HeatSync against other heat-pump monitoring and control options for Samsung heat pumps — SmartThings MIM-H04EN, Homely, Havenwise, Planet Devices, the esphome_samsung_hvac_bus project, and OpenEnergyMonitor.
---

This page compares HeatSync to the other options in the same problem
space. The goal is honest framing — these products serve different
shapes of user, and the right answer for you depends on what you
actually want.

We didn't build this page to argue HeatSync wins on every axis. It
doesn't. Specifically: **Homely** and **Havenwise** offer cloud-side
predictive optimisation that HeatSync doesn't (yet) match. And
**OpenEnergyMonitor** delivers genuine metrology-grade CoP measurement
that no software-only project running off the bus could substitute
for — if you need a real number for an MCS report or a tariff
dispute, that's the tool. These are complementary in many setups, not
competitors.

Facts current as of May 2026. Spotted something out-of-date? Open an
[issue on GitHub](https://github.com/dr-harper/heatsync/issues).

## At a glance

| | Cloud required? | Control | Samsung interface | Home Assistant | Up-front | Sub | Open source | Tariff / carbon |
|---|---|---|---|---|---|---|---|---|
| **HeatSync** | No | R+W (incl. FSV via F3/F4 experiment) | **F1/F2** native; **F3/F4** WIP | **Native MQTT** auto-discovery, ~25 entities | **~£25** | £0 | **Yes (MIT)** | **Built-in** — tariff windows + UK grid-carbon-aware DHW + schedule heatmap |
| esphome_samsung_hvac_bus | No | R+W (partial; FSV partial) | F1/F2 | Native ESPHome | ~£15–£30 (DIY) | £0 | Yes (GPL) | None (HA automations) |
| 70p4z/samsung-nasa-mqtt | No | R+W via wired-remote impersonation | **F3/F4** (Python on Pi + THVD8000) | Via MQTT | ~£40–£60 | £0 | Yes | None |
| OpenEnergyMonitor (emonHP) | Optional | Read-only monitoring | Neither — CT clamps + MID-class flow meter | Via emoncms HTTP / MQTT | £462+VAT (≤10 kW), £539+VAT (≤17 kW) | £0 self-host; ~£1–3/mo emoncms.org | Yes (HW + FW) | None (it's a meter) |
| Samsung MIM-H04EN | **Yes** — SmartThings | R+W: on/off, mode, target, DHW boost, schedules | F1/F2 | None natively; via SmartThings' API, now ~$5/mo | ~£150–£220 + fit | £0 | Proprietary | None |
| Homely | **Yes** | R+W via Samsung MIM-B19N Modbus board | Indirect (Modbus, not NASA) | None | ~£399–£549 | £0 first 2 yr, then ~£2/mo | Proprietary | **Strong** — weather-forecast predictive, Agile/Cosy/Go-aware |
| Havenwise | **Yes** | R+W via vendor cloud APIs | Indirect (Samsung cloud, not bus) | None | £0 — app-only | **£7/mo** (1-mo trial) | Proprietary | Tariff-aware load-shift, multi-brand |
| Planet Devices "Atmo" | **Yes** | R+W via Samsung MIM-B19N | Indirect | None public | Installer-priced | Yes, opaque | Proprietary | Not a headline feature |

Footnotes:

- **MIM-H03 is discontinued** — current Samsung NASA Wi-Fi adapter is the
  MIM-H04EN.
- The **Samsung MIM-B19N** is Samsung's own Modbus-to-NASA bridge board
  (~£200). Homely, Havenwise's Samsung path, and Planet Devices all
  attach via this board rather than directly tapping the NASA bus.
- We've left out Tado, Hive and MELCloud — they're generic thermostats
  or vendor cloud apps, not heat-pump-native enough to compare like-for-like.
- **Samsung began charging for SmartThings API access from October 2026**
  — a ~$5/month "personal plan" for non-commercial developers, after a
  free run through Q3. That's the API any third-party bridge (Home
  Assistant included) would use to surface the MIM-H04EN; the official
  SmartThings app itself stays free. Samsung's own statements on who
  exactly pays have been inconsistent — see Sources below — so treat
  the figure as directionally right rather than exact.

## Where each fits

### HeatSync

**Best for**: someone who wants local-first control, has (or doesn't mind
acquiring) a small soldering / Wi-Fi config skillset, runs Home
Assistant or plans to, and is comfortable with software that's still
on a v0.8 trajectory.

**Honest caveat**: HeatSync doesn't have cloud-side predictive
optimisation. Today the `/insights` heat-loss analyser surfaces the
building's U-value + time constant; tomorrow that should feed into
auto-tuned flow temperatures, but it doesn't yet. If you want
set-it-and-forget-it weather-forecast preheat, look at Homely or
Havenwise.

### esphome_samsung_hvac_bus

**Best for**: existing ESPHome users who already trust the ecosystem
and want the lightest-touch local NASA bridge. Active maintenance,
big install base. Our own NASA parser was vendored from this project
with attribution preserved.

### 70p4z/samsung-nasa-mqtt

**Best for**: someone who wants F3/F4 wired-remote bus access today
on a Raspberry Pi rather than ESP32. We're a kindred project here —
our F3/F4 experiment is converging on the same architectural pattern
(impersonating a wired remote to write FSV registers that don't
broadcast on F1/F2).

### OpenEnergyMonitor

A genuinely brilliant project run by a small team in Wales — open-source
hardware, open-source firmware, and a UK heat-pump community dataset at
[heatpumpmonitor.org](https://heatpumpmonitor.org) that has done more
for honest CoP reporting than any vendor. The emonHP bundle gives you
MID-class flow metering, dedicated CT clamps, properly calibrated
temperature probes — *metrology*, not estimation.

HeatSync computes a calorimetric COP from the bus's own flow + ΔT
readings, which is good enough to watch trends and spot regressions
but isn't a substitute for proper instrumentation. If you care about
the absolute number — for an MCS report, a tariff dispute, or
publishing your numbers — emonHP is the right tool.

The bundle price reflects what's in the box (the MID flow meter alone
isn't cheap, and that's just physics). For most enthusiasts that's
significant up-front money, which is the main reason it doesn't end
up in every install. If you do invest, **it pairs beautifully with
HeatSync** — emonHP for measurement, HeatSync for control, both local,
both exporting to Home Assistant.

### Samsung MIM-H04EN

**Best for**: someone who wants Samsung's officially supported path,
doesn't mind a Samsung account + Wi-Fi-required setup, and is happy
with the basic on/off / target / DHW boost control surface.

**Honest caveat**: cloud-locked, no FSV access, breaks if Samsung's
cloud ever shuts down. The MIM-H03 (its predecessor) being
discontinued in 2024 should give pause about long-term commitment.
Bridging it into Home Assistant now likely means paying Samsung's new
SmartThings API fee too, on top of the adapter itself and its fitting.

### Homely

**Best for**: someone who wants the smartest possible thermostat with
zero maintenance and no DIY. Genuinely strong predictive logic —
they ingest Met Office forecasts and Agile/Cosy/Go tariff schedules
and write setpoints with no homeowner intervention.

**Honest caveat**: cloud-locked, attaches to Samsung via the third-
party MIM-B19N Modbus board (not the NASA bus directly), £2/mo
subscription after year 2.

### Havenwise

**Best for**: app-only setup with no hardware to install — works
entirely via the manufacturer's existing cloud APIs (Samsung,
Vaillant, Mitsubishi, Daikin early access). The cheapest entry into
predictive optimisation if you already have a SmartThings-connected
Samsung.

**Honest caveat**: requires your heat pump to already be cloud-paired
via its OEM app, £7/mo (highest sub in this list), and you're stacking
two clouds (Samsung + Havenwise) which is more failure points than a
local-only stack.

### Planet Devices "Atmo"

**Best for**: installers managing a fleet of heat pumps across brands
who want a single dashboard for diagnostics and remote troubleshooting.
Not really aimed at homeowners.

**Honest caveat**: opaque retail pricing, no public Home Assistant
story, sub model not publicly listed.

## So which should you actually pick?

Roughly:

- **I want local control, hackable, free, willing to DIY**: HeatSync or
  esphome_samsung_hvac_bus. Pick HeatSync if you want the carbon /
  tariff scheduling built-in; pick the ESPHome project if you already
  use ESPHome and prefer its entity model.
- **I want set-it-and-forget-it cloud optimisation, don't mind paying**:
  Homely (best predictive, hub + node) or Havenwise (app-only, cheaper
  to start, more brands).
- **I want metrology-grade CoP numbers**: OpenEnergyMonitor's emonHP. Run
  alongside any of the above.
- **I want Samsung's official path and nothing else**: MIM-H04EN.

Nothing in this list strictly dominates the others on every axis.
HeatSync is the closest thing to "free, local, open, with built-in
tariff awareness" — but if you want learned weather-comp without
ever touching a config screen, the cloud-based predictive products
are genuinely good at that.

## Sources

- [Samsung MIM-H03UN — discontinued](https://www.samsunghvac.com/Controls-NASA-Wi-Fi-2/mim-h03un)
- [Samsung MIM-H04EN](https://www.samsung.com/uk/business/climate/controls/ac-acc-mim-h04en/)
- [SmartThings API access will soon require a $5 monthly payment — SamMobile](https://www.sammobile.com/news/smartthings-api-access-will-soon-require-a-5-monthly-payment/)
- [Samsung puts a $5 paywall on the Home Assistant integration — MatterAlpha](https://www.matteralpha.com/industry-news/samsung-puts-a-5-paywall-on-home-assistant-integration-monthly)
- [Homely](https://www.homelyenergy.com/)
- [Homely + Samsung bundle (Midsummer)](https://midsummerwholesale.co.uk/buy/homely/homely-smart-controller-V3-samsung)
- [Havenwise](https://www.havenwise.co.uk/)
- [Planet Devices](https://planetdevices.com/)
- [Planet Devices community write-up](https://renewableheatinghub.co.uk/no-code-plug-and-play-monitoring-for-your-heat-pump/)
- [esphome_samsung_hvac_bus](https://github.com/omerfaruk-aran/esphome_samsung_hvac_bus)
- [70p4z/samsung-nasa-mqtt (F3/F4)](https://github.com/70p4z/samsung-nasa-mqtt)
- [OpenEnergyMonitor heat-pump bundle](https://shop.openenergymonitor.com/level-3-heat-pump-monitoring-bundle-emonhp/)
- [heatpumpmonitor.org](https://heatpumpmonitor.org)
