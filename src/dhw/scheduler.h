#ifndef HEATSYNC_DHW_SCHEDULER_H
#define HEATSYNC_DHW_SCHEDULER_H

#include "config.h"
#include "src/ha/ha_bridge.h"
#include <stdint.h>

// Tariff-aware hot-water scheduler.
//
// Two-tier behaviour: during a "preferred" window the tank charges to
// the user's Full target; outside it, only heats to Mid if the tank
// drops below the Hard limit, otherwise actively powers the heater off.
// What counts as "preferred" depends on `cfg.dhwSchedMode`:
//
//   0 (TARIFF)     — off-peak hours from cfg.tariffWindows[]
//   1 (CARBON)     — daily greenest 3-h window (carbon-intensity forecast)
//   2 (EFFICIENCY) — warmest forecast hour ± reheat/2 (Open-Meteo)
//   3 (COMBO)      — warmest *off-peak* hour (cheap × warm joint optimisation)
//   4 (AGILE)      — cheapest contiguous N×30-min block (Octopus half-hourly)
//
// Internal cadence is once per minute. Hysteresis ±0.5 °C plus a
// last-state compare keep the bus quiet — one write per actual change.
//
// History: this lived in web_server.cpp through v0.9.1 because of
// convenient access to cfgPtr / haPtr / liveStateGet. Extracted to
// src/dhw/ as part of the Phase A architecture pass (2026-05-29) so
// the domain logic has a proper home. The HTTP handler
// /api/dhw-schedule/status stays in web_server.cpp as a thin wrapper
// that reads the accessors below.

namespace dhw_scheduler {

struct EffWindow {
    uint32_t startEpoch;     // 0 = no window picked
    uint32_t endEpoch;
    float    forecastPeak;   // °C for modes 2/3; avg pence/kWh for mode 4
};

// One-time setup: bind to the running HvacConfig + HaBridge. Call
// from samsung_controller.ino setup() before tick() can do useful
// work. After this, the rest of the API is safe to call.
void setup(HvacConfig &cfg, HaBridge &ha);

// Decide-and-act tick. Internally rate-limited to once per minute,
// so it's safe to call from the main loop every iteration.
void tick();

// Publish current schedule state to MQTT (via HaBridge). Same once-
// per-minute cadence. Call after tick() so the published state
// reflects the latest decision.
void publish();

// Accessors for the /api/dhw-schedule/status HTTP handler.
const char *statusText();         // short human-readable phrase
uint16_t    reheatMinutes();      // predicted reheat duration (model or default)
const char *tankVolumeSource();   // "user" / "learned" / "default-60min"
EffWindow   effWindow();          // current efficiency/agile window (start=0 if none)

// Force a fresh recompute of the efficiency/combo window. The /status
// handler calls this so ad-hoc reads return current data rather than
// data from up to 60 s ago. No-op for modes outside 2/3.
void recomputeEfficiencyWindow(uint8_t mode);

}   // namespace dhw_scheduler

#endif   // HEATSYNC_DHW_SCHEDULER_H
