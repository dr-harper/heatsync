#ifndef DHW_MODEL_H
#define DHW_MODEL_H

#include <Arduino.h>
#include <cmath>

// DHW (hot-water cylinder) thermal model — learns cylinder volume
// (litres) and standing heat-loss (W/K) from observed cycles.
//
// During a heat-up event the firmware integrates thermal power into
// the tank, observes the tank-temperature rise, and back-solves the
// water mass:
//
//     Q_in = ∫ thermal_W dt
//     m    = Q_in / (Cp_water × ΔT_tank)
//     volume_L ≈ m                  (water density ≈ 1 kg/L)
//
// Between cycles, observed cooling slope under a no-heat condition
// gives the standing loss:
//
//     T(t) = T_amb + (T_0 - T_amb) × exp(-t / τ)
//     UA   = m × Cp / τ              (W/K)
//
// Both are tracked as exponential moving averages so a single
// outlier (defrost, partial cycle, manual short-call) doesn't move
// the estimate much. Persisted to NVS so the model survives reboots.
//
// Mirrors src/analysis/heat_loss.cpp pattern — event-detection
// state machine + finalise + EMA + persist.

namespace dhw_model {

enum class State : uint8_t {
    Idle      = 0,   // no event in progress
    Heating   = 1,   // DHW heat-up underway — accumulating energy in
    Cooling   = 2,   // long idle, observing standing loss
};

struct Status {
    State    state;

    // Latest EMA-smoothed estimates. NaN until first cycle finalised.
    float    volumeL;
    float    standingLossWperK;
    uint32_t cycleCount;        // heat-ups counted toward volumeL
    uint32_t coolEventCount;    // cool-downs counted toward standingLossWperK

    // Live state during a cycle, for UI feedback.
    float    cycleStartTankC;
    float    cycleLastTankC;
    uint32_t cycleStartedMs;
    float    cycleEnergyWh;

    // Last finalised cycle (for "your most recent reheat" UI). NaN if none.
    float    lastCycleVolumeL;
    float    lastCycleDurationMin;
    float    lastCycleDeltaT;
};

// Lifecycle.
void setup();
void tick(uint32_t nowMs);
void loadFromNvs();

// Read-only snapshot for /api/dhw-model.
Status status();

// Best-available volume estimate for the scheduler. Returns:
//   user-set dhwTankVolumeL if non-zero (overrides learning)
//   learned volumeL once cycleCount >= 3 (low-confidence below)
//   NAN if neither — caller should fall back to a default.
float bestVolumeL();

// Pure-math version: predict reheat duration given a known tank volume.
// Production callers go through bestReheatMin() which feeds this from
// bestVolumeL(); exposed as inline so it can be unit-tested without
// linking the stateful side. Returns 0 for NaN volume; otherwise the
// formula is (V × Cp_water × ΔT) / (W_assumed × 60), with ΔT floored at
// 5 °C and the result clamped to [20, 180] minutes.
inline uint16_t reheatMinForVolume(float volumeL,
                                   float fullTargetC, float midTargetC) {
    if (std::isnan(volumeL)) return 0;
    float dT = fullTargetC - midTargetC;
    if (dT < 5.0f) dT = 5.0f;
    constexpr float ASSUMED_W = 8000.0f;
    float minutes = (volumeL * 4186.0f * dT) / (ASSUMED_W * 60.0f);
    if (minutes < 20)  minutes = 20;
    if (minutes > 180) minutes = 180;
    return (uint16_t)minutes;
}

// Best-available reheat duration in minutes, derived from
// bestVolumeL + assumed (Full - Mid) ΔT + assumed 8 kW thermal.
// Returns 0 if no usable volume estimate. Used by the EFFICIENCY
// scheduler to size its preferred window.
uint16_t bestReheatMin(float fullTargetC, float midTargetC);

}  // namespace dhw_model

#endif // DHW_MODEL_H
