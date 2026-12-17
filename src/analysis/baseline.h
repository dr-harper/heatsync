#ifndef BASELINE_H
#define BASELINE_H

#include <Arduino.h>

// Baseline chip-temperature capture.
//
// The ESP32 on-die temperature sensor has ±20 °C chip-to-chip bias, so
// the absolute number is meaningless. A baseline captures *this chip's*
// idle steady-state reading, so the live temp can be expressed as a
// delta — which IS meaningful and comparable across runs.
//
// Trigger: POST /api/baseline/start (user button on Device info page).
// During capture (~10 min) we pause BLE scanning, MQTT publishing,
// carbon/weather/updater/FSV pollers. WiFi + web server stay up so
// the user can monitor progress and cancel. Final result (mean +
// stddev across the sampling window) is persisted to NVS.
//
// Other modules check `baseline::isActive()` to decide whether to
// suppress work during the capture window. No new threads — the
// state machine runs from the main-loop tick.

namespace baseline {

enum class State : uint8_t {
    Idle      = 0,   // no capture in progress
    Settling  = 1,   // chip thermally settling, services paused
    Sampling  = 2,   // collecting samples for the mean
    Persisted = 3,   // brief "just finished" state — UI shows result then we drop back to Idle
};

// True when capture is running (settling OR sampling). Callers gate
// their work on this — see references in carbon.cpp, weather.cpp,
// updater.cpp, fsv poller, mqtt publishField.
bool isActive();

// Start a capture. Returns false if one is already running.
bool start();

// Abort the in-progress capture. No baseline is persisted; previous
// stored baseline is unchanged. Safe to call when idle.
void cancel();

// Tick from the main loop. Drives the state machine.
void tick(uint32_t nowMs);

// Snapshot for /api/baseline GET. All in-RAM, no NVS read.
struct Status {
    State    state;
    uint32_t remainingSec;   // 0 unless active
    uint32_t elapsedSec;     // 0 unless active
    uint32_t samplesCollected; // during Sampling phase
    // Last-finished result (live, not yet persisted) — only valid in Persisted state
    float    lastResultC;
    float    lastResultStddev;
    // Stored baseline (loaded from NVS at boot)
    bool     storedValid;
    float    storedTempC;
    float    storedStddev;
    uint32_t storedEpoch;
    uint32_t storedUptimeSec;
};
Status status();

// Load persisted baseline from NVS into the in-RAM cache. Called once
// at boot from setup() in samsung_controller.ino.
void loadFromNvs();

}  // namespace baseline

#endif // BASELINE_H
