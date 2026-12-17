#pragma once
// On-device time-series telemetry — 1Hz → 1min → 1hr tiered rings
// in PSRAM. Total footprint ~1 MB for 20 metrics. Charts on the
// dashboard pull from /api/history?metric=...&since=...
//
// Volatile by design: PSRAM only, no NVS checkpoint. On reboot the
// rings start empty. Per project decision 2026-06-16 — NVS is reserved
// for crash-survival (boot log, persisted event-log), not telemetry.
//
// Sizing per metric:
//   second ring : 3600 × 10 B = 36 KB → 1 hour at 1 Hz
//   minute ring : 1440 × 10 B = 14 KB → 24 hours at 1 min
//   hour ring   : 168  × 10 B = 1.7 KB → 7 days at 1 hr
//   per metric  : ~52 KB
//   20 metrics  : ~1 MB total

#include <stdint.h>
#include <stddef.h>

namespace telemetry {

// Metric IDs — append-only enum, never reorder (clients store IDs).
// Values map to fields read from LiveDeviceState on each 1Hz sample.
enum MetricId : uint16_t {
    METRIC_OUTDOOR_TEMP    = 1,
    METRIC_ROOM_TEMP       = 2,
    METRIC_FLOW_ACTUAL     = 3,
    METRIC_FLOW_TARGET     = 4,
    METRIC_WATER_INLET     = 5,
    METRIC_TANK_TEMP       = 6,
    METRIC_TARGET_TEMP     = 7,
    METRIC_DHW_TARGET      = 8,
    METRIC_COMP_FREQ       = 9,
    METRIC_CURRENT_A       = 10,
    METRIC_POWER_W         = 11,
    METRIC_EVA_IN          = 12,
    METRIC_EVA_OUT         = 13,
    METRIC_HEAP_FREE       = 14,
    METRIC_RSSI            = 15,
    METRIC_CHIP_TEMP       = 16,
    METRIC_BUS_PKTS_PER_S  = 17,
    METRIC_FAN_RPM         = 18,
    METRIC_ODU_MODE        = 19,
    METRIC_HEAT_COOL       = 20,
    // 2026-06-16: COP feature additions. Stored as scaled fixed-point
    // ×100 in the existing Sample shape; valueScaled max ±214748.36 is
    // comfortable for COP (typically 1-6) and thermal/flow magnitudes.
    METRIC_THERMAL_W       = 21,
    METRIC_FLOW_RATE       = 22,   // L/min
    METRIC_COP             = 23,   // dimensionless ratio (thermal/electric)
    METRIC__COUNT          = 24,
};

// 10-byte sample record. Aligned to 16 in PSRAM via the ring's
// aligned_alloc to keep memcpy paths fast.
struct __attribute__((packed)) Sample {
    uint32_t timestampSec;     // seconds since boot (monotonic millis()/1000)
    uint16_t metricId;          // MetricId enum
    int32_t  valueScaled;       // value × 100, fixed-point (±21M range, ±214748.36 max physical)
};
static_assert(sizeof(Sample) == 10, "Sample must be 10 bytes for sizing maths");

// Resolution selector for queries.
enum Resolution : uint8_t {
    RES_SECOND = 0,    // last hour at 1 Hz
    RES_MINUTE = 1,    // last 24 hours at 1 min
    RES_HOUR   = 2,    // last 7 days at 1 hr
    RES_AUTO   = 255,  // pick best fit for the time range
};

// Init all rings in PSRAM. Returns false if PSRAM alloc failed for
// any tier; partial init is rolled back automatically.
bool setup();

// Tick from main loop. Internally rate-limited to 1 Hz; safe to call
// every iteration. Reads the latest LiveDeviceState values + system
// stats and pushes one Sample per active metric to the second ring;
// promotes minute / hour averages on boundary crossings.
void tick(uint32_t now_ms);

// Snapshot helpers. `samples` filled with up to `maxN` Sample records
// matching the (metric, resolution, sinceSec) filter, oldest first.
// `sinceSec` is the lower-bound timestamp in seconds since boot
// (0 = oldest available). Returns the number actually written.
size_t snapshot(uint16_t metricId,
                Resolution res,
                uint32_t sinceSec,
                Sample *samples,
                size_t maxN);

// Convert a friendly query window in seconds to the appropriate
// resolution: <1h → SECOND, <24h → MINUTE, else HOUR.
Resolution pickResolution(uint32_t windowSec);

// Return string name for a MetricId (used by /api/history endpoint).
// nullptr if id unknown.
const char *metricName(uint16_t id);

// Lookup MetricId by name (case-sensitive). 0 if unknown.
uint16_t metricByName(const char *name);

// Diagnostic — bytes allocated across all rings.
size_t bytesAllocated();
size_t recordCount(Resolution res);

}  // namespace telemetry
