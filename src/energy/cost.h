#ifndef HEATSYNC_ENERGY_COST_H
#define HEATSYNC_ENERGY_COST_H

#include "config.h"
#include "src/ha/ha_bridge.h"
#include "src/core/tariff.h"
#include <ctime>

// Tariff cost accounting. Samples current outdoor power once per
// minute, buckets each minute's energy into one of 8 cells —
// (heating / dhw / defrost / standby) × (peak / off-peak) — so per-
// mode cost can be priced at the actual tariff at time of use rather
// than a blended day-average. Day boundary resets the buckets.
//
// Persisted to NVS every 10 minutes so the buckets survive reboots
// without unbounded flash wear (~144 writes/day).
//
// Extracted from web_server.cpp as part of the Phase A architecture
// pass (2026-05-29). The /api/cost/status HTTP handler stays in
// web_server.cpp as a thin wrapper that reads the Snapshot below.

namespace energy_cost {

// One-time setup: bind to the running HvacConfig + HaBridge, and
// restore today's buckets from NVS (so reboots don't lose the day's
// accumulation). Includes the v0.8.2 → v0.8.3 migration that splits
// the old per-mode totals across peak/off-peak using the day's
// proportions when the per-tariff keys are missing.
void setup(HvacConfig &cfg, HaBridge &ha);

// Decide-and-accumulate tick. Internally rate-limited to once per
// minute. Safe to call from the main loop every iteration.
void tick();

struct Snapshot {
    // Day totals — overall and per-mode-per-tariff cells.
    double peakKwh;
    double offPeakKwh;
    double heatingPeak;
    double heatingOffPeak;
    double dhwPeak;
    double dhwOffPeak;
    double defrostPeak;
    double defrostOffPeak;
    double standbyPeak;
    double standbyOffPeak;
    // Live state for the cost-now / bucket-now strip.
    const char *bucket;        // "peak" / "off-peak" / "—" (pre-NTP)
    float       todayPence;    // peakKwh × peakRate + offPeakKwh × offPeakRate
    float       rateNowPence;  // tariff in force this minute (pence/kWh)
};

// One read of the accumulators + tariff state. Convenient for the
// /api/cost/status handler — single accessor instead of 13 globals.
Snapshot snapshot();

// Pure: total day cost in pence given today's per-bucket kWh totals
// and the configured per-bucket rates. Extracted from snapshot() so the
// arithmetic can be unit-tested independently of NVS / time state.
inline float dailyPence(double peakKwh, double offPeakKwh,
                        float peakPence, float offPeakPence) {
    return (float)(peakKwh * peakPence + offPeakKwh * offPeakPence);
}

// Pure: tariff rate in force at `epoch` (unix seconds, local time used
// to pick the hour). Safety rule on pre-NTP boots: until the clock has
// been synced (epoch < 24 h) we return the PEAK rate so the cost-now
// strip can't underreport. Extracted so the safety rule can be pinned.
inline float rateAtEpoch(time_t epoch, const HvacConfig &cfg) {
    if (epoch < 24 * 3600) return cfg.tariffPeakPence;
    struct tm tmv;
    localtime_r(&epoch, &tmv);
    return tariff::isOffPeakHour(tmv.tm_hour, cfg)
               ? cfg.tariffOffPeakPence
               : cfg.tariffPeakPence;
}

}   // namespace energy_cost

#endif   // HEATSYNC_ENERGY_COST_H
