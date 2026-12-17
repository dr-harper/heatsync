#ifndef HEAT_LOSS_H
#define HEAT_LOSS_H

#include <Arduino.h>

// Heat-loss + thermal-mass analyser.
//
// Models the building as a single resistor + capacitor (1R1C):
//
//   C · dT_indoor/dt  =  Q_in  −  U · (T_indoor − T_outdoor)
//
//   U: heat-loss coefficient (W/K) — how leaky the building is
//   C: thermal capacitance (J/K)   — how much it stores
//   τ: time constant = C/U (hours) — how long heat lingers without input
//
// Two independent estimators feed the same numbers:
//
// • U: steady-state regression-through-origin on a ΔT histogram. Built
//   from samples where the building is "settled" (room temp stable,
//   outdoor stable, no DHW/defrost, compressor running on space heat).
//
// • τ: exponential fit to overnight cool-down events. When the unit
//   goes idle for >2 h and room temp drifts toward outdoor, the curve
//   is pure exponential decay → ln-linear regression extracts τ. Three
//   good events give a confident τ.
//
// C is derived as U × τ (in seconds). Display as MJ/K (÷ 1e6).
//
// Storage: ~3 KB NVS — 30 ΔT bins (joint U+C fit accumulators) + 16
// cool-down events ring + cached headline values. Written hourly.

#define HEAT_LOSS_BINS   30      // ΔT bins, 1 K wide, covering 0-30 K
#define HEAT_LOSS_EVENTS 16      // cool-down event ring depth
#define HEAT_LOSS_TICK_S 60      // sample every 60 s

struct HeatLossBin {
    // Steady-state accumulators
    double   sumThermalW;       // sum of thermal power across samples in this bin
    uint32_t sumSeconds;        // total seconds in this bin
    uint32_t count;             // sample count
    // Joint-fit accumulators (transient samples)
    double   sumDtDt;           // sum of dT_indoor/dt (K/s) in this bin
    double   sumQminusUdT;      // sum of (Q − U·ΔT) — only filled once U estimate exists
};

struct CoolDownEvent {
    uint32_t startEpoch;        // unix epoch
    uint16_t durationSec;
    float    startIndoor;
    float    endIndoor;
    float    avgOutdoor;
    float    fittedTauHours;    // result of single-event exp fit (NAN if insufficient)
    uint8_t  samples;           // indoor-temp readings in this event
    uint8_t  flags;             // bit 0 = good fit, bit 1 = used in aggregate
};

struct HeatLossSnapshot {
    float    U_WperK;           // headline heat-loss coefficient (NAN if no estimate)
    float    tau_hours;         // time constant from cool-down events (NAN if <3 events)
    float    C_MJperK;          // derived thermal mass (NAN if either above missing)
    float    confidence_U;      // 0..1 — based on bin coverage + sample count
    float    confidence_tau;    // 0..1 — based on event count + fit R²
    uint32_t firstSampleEpoch;
    uint32_t totalSamples;
    uint16_t eventCount;
    bool     ready;             // true once we have anything to show
};

// Lifecycle.
void setupHeatLoss();
void heatLossTick();             // call from loopWebServer()

// Read-only.
HeatLossSnapshot heatLossGetSnapshot();
const HeatLossBin *heatLossGetBins(int *outCount);            // pointer + count for scatter
const CoolDownEvent *heatLossGetEvents(int *outCount, int *outHead); // ring buffer

// Admin.
void heatLossReset();            // wipe NVS + RAM (start over)

#endif // HEAT_LOSS_H
