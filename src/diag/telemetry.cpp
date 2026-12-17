#include "src/diag/telemetry.h"
#include "src/diag/psram_ring.h"
#include "src/diag/state_timeline.h"
#include "src/ha/live_state.h"
#include "src/hw/event_log.h"

#include <Arduino.h>
#include <WiFi.h>
#include <esp_heap_caps.h>
#include <math.h>
#include <string>
#include <vector>

// Arduino-ESP32 exposes the on-chip temperature sensor via this
// extern "C" function in esp32-hal-misc.c. Declared here at global
// scope so the linker can find it from inside our namespace.
extern "C" float temperatureRead();

namespace telemetry {

namespace {

// Ring sizing per metric. Per the comment in telemetry.h:
//   second = 1 hour @ 1 Hz   = 3600 records
//   minute = 24 hr  @ 1 min  = 1440 records
//   hour   = 7 days @ 1 hr   = 168 records
// Multiplied by METRIC__COUNT - 1 = 20 active metrics:
//   second: 3600 × 20 × 10 B  =  720 KB
//   minute: 1440 × 20 × 10 B  =  288 KB
//   hour:   168  × 20 × 10 B  =   34 KB
//   total                      ~ 1.0 MB
constexpr size_t SEC_CAP_PER_METRIC  = 3600;
constexpr size_t MIN_CAP_PER_METRIC  = 1440;
constexpr size_t HR_CAP_PER_METRIC   = 168;

constexpr size_t NUM_METRICS = METRIC__COUNT - 1;

PsramRing<Sample>  s_second[NUM_METRICS];
PsramRing<Sample>  s_minute[NUM_METRICS];
PsramRing<Sample>  s_hour[NUM_METRICS];

// Last-tick state for downsampling. We accumulate sum + count over
// each window, then on boundary push the mean to the lower ring.
struct WindowState {
    double   sumSec = 0;          // accumulator for minute boundary
    uint32_t cntSec = 0;
    double   sumMin = 0;          // accumulator for hour boundary
    uint32_t cntMin = 0;
};
WindowState s_window[NUM_METRICS];

uint32_t s_lastTickSec  = 0;
uint32_t s_lastMinBoundary  = 0;     // sec-of-boot where last minute was published
uint32_t s_lastHrBoundary   = 0;     // sec-of-boot where last hour was published

bool s_initOk = false;

// Map metric ID → readable name. Indexed by (id - 1).
const char *METRIC_NAMES[NUM_METRICS] = {
    "outdoorTemp", "roomTemp", "flowActual", "flowTarget",
    "waterInlet", "tankTemp", "targetTemp", "dhwTarget",
    "compFreq", "currentA", "powerW", "evaIn", "evaOut",
    "heapFree", "rssi", "chipTemp", "busPktsPerS",
    "fanRpm", "oduMode", "heatCool",
    "thermalW", "flowRate", "cop",
};

inline size_t metricIdx(uint16_t id) {
    // id is 1-based MetricId; idx is 0-based array index.
    return (id == 0 || id >= METRIC__COUNT) ? 0 : (size_t)(id - 1);
}

inline int32_t scaleValue(float v) {
    // ±214748.36 max physical, plenty for any temp/Hz/rpm/dBm/W
    if (std::isnan(v)) return INT32_MIN;   // sentinel for "no value"
    return (int32_t)lroundf(v * 100.0f);
}

inline bool isSentinel(int32_t v) {
    return v == INT32_MIN;
}

void pushSample(uint16_t id, uint32_t tsSec, float v) {
    const size_t idx = metricIdx(id);
    if (std::isnan(v)) return;          // skip — keeps ring clean of "no data" rows
    Sample s = { tsSec, id, scaleValue(v) };
    s_second[idx].push(s);
    // Accumulate for minute downsample
    WindowState &w = s_window[idx];
    w.sumSec += v;
    w.cntSec++;
}

// Read the "interesting" snapshot from live state, sample at 1 Hz.
// liveAddresses() + liveStateGet() declared in src/ha/live_state.h
// (already included).
void sample1Hz(uint32_t nowSec) {
    // Pull from first matching indoor/outdoor we see — for telemetry
    // it's fine to coalesce. Two-unit installs are rare and the most
    // useful metrics are on the indoor side anyway.
    const LiveDeviceState *outdoor = nullptr;
    const LiveDeviceState *indoor  = nullptr;
    for (const auto &a : liveAddresses()) {
        const LiveDeviceState *st = liveStateGet(a);
        if (!st) continue;
        // Address class: 0x10 prefix = outdoor, 0x20 = indoor
        if (a.size() >= 2 && a[0] == '1') outdoor = st;
        if (a.size() >= 2 && a[0] == '2') indoor  = st;
    }
    auto pick = [](const LiveDeviceState *a, const LiveDeviceState *b,
                   float LiveDeviceState::*field) -> float {
        if (a && !std::isnan(a->*field)) return a->*field;
        if (b && !std::isnan(b->*field)) return b->*field;
        return NAN;
    };

    pushSample(METRIC_OUTDOOR_TEMP, nowSec, pick(outdoor, indoor, &LiveDeviceState::outdoorTemp));
    pushSample(METRIC_ROOM_TEMP,    nowSec, pick(indoor,  outdoor, &LiveDeviceState::roomTemp));
    pushSample(METRIC_FLOW_ACTUAL,  nowSec, pick(indoor,  outdoor, &LiveDeviceState::flowActual));
    pushSample(METRIC_FLOW_TARGET,  nowSec, pick(indoor,  outdoor, &LiveDeviceState::flowTarget));
    pushSample(METRIC_WATER_INLET,  nowSec, pick(indoor,  outdoor, &LiveDeviceState::waterInlet));
    pushSample(METRIC_TANK_TEMP,    nowSec, pick(indoor,  outdoor, &LiveDeviceState::tankTemp));
    pushSample(METRIC_TARGET_TEMP,  nowSec, pick(indoor,  outdoor, &LiveDeviceState::targetTemp));
    pushSample(METRIC_DHW_TARGET,   nowSec, pick(indoor,  outdoor, &LiveDeviceState::dhwTarget));
    pushSample(METRIC_COMP_FREQ,    nowSec, pick(outdoor, indoor, &LiveDeviceState::compFreq));
    pushSample(METRIC_CURRENT_A,    nowSec, pick(outdoor, indoor, &LiveDeviceState::currentA));
    pushSample(METRIC_POWER_W,      nowSec, pick(outdoor, indoor, &LiveDeviceState::powerW));
    pushSample(METRIC_EVA_IN,       nowSec, pick(indoor,  outdoor, &LiveDeviceState::evaIn));
    pushSample(METRIC_EVA_OUT,      nowSec, pick(indoor,  outdoor, &LiveDeviceState::evaOut));
    // System metrics — always available
    pushSample(METRIC_HEAP_FREE,    nowSec, (float)ESP.getFreeHeap());
    pushSample(METRIC_RSSI,         nowSec, (float)WiFi.RSSI());
    // chipTemp via temperatureRead() returns °C; rate-limited to once
    // per tick anyway. extern "C" declared at top of file.
    pushSample(METRIC_CHIP_TEMP,    nowSec, ::temperatureRead());
    // Integer-typed metrics — cast through float for uniform pushSample.
    if (outdoor && outdoor->fanRpmSet)   pushSample(METRIC_FAN_RPM,  nowSec, (float)outdoor->fanRpm);
    if (outdoor && outdoor->oduModeSet)  pushSample(METRIC_ODU_MODE, nowSec, (float)outdoor->oduMode);
    if (outdoor && outdoor->heatCoolSet) pushSample(METRIC_HEAT_COOL, nowSec, (float)outdoor->heatCool);

    // 2026-06-16: COP + derived thermal/flow metrics.
    // thermalW is already computed in live_state.cpp from
    // flowRate × ΔT × Cp whenever any of (flowRate, flowActual,
    // waterInlet) updates — see live_state.h comment block.
    // We just sample the snapshot here. Flow rate lives on indoor.
    const float thermalW = pick(indoor, outdoor, &LiveDeviceState::thermalW);
    const float flowRate = pick(indoor, outdoor, &LiveDeviceState::flowRate);
    const float powerW   = pick(outdoor, indoor, &LiveDeviceState::powerW);
    pushSample(METRIC_THERMAL_W, nowSec, thermalW);
    pushSample(METRIC_FLOW_RATE, nowSec, flowRate);
    // COP only meaningful when both inputs are physically valid:
    //   - powerW > 50 W (above standby drain so noise doesn't dominate)
    //   - thermalW > 0  (heating, not standby or defrost where ΔT < 0)
    // We push the COP sample only on valid frames so the ring doesn't
    // get filled with zeros during long standby periods.
    if (!std::isnan(thermalW) && !std::isnan(powerW) &&
        powerW > 50.0f && thermalW > 0.0f) {
        const float cop = thermalW / powerW;
        // Defensive cap — runaway readings (sensor glitch) shouldn't
        // poison the rolling means. Heat pumps max out around 6×.
        if (cop > 0.5f && cop < 15.0f) {
            pushSample(METRIC_COP, nowSec, cop);
        }
    }
    // busPktsPerS — we don't expose it directly here yet; deferred to
    // wave 2 once the bus stats struct adds a public accessor.
}

// Push minute-average rollup. Called at every 60-sec boundary
// (nowSec % 60 == 0 or first crossing).
void promoteToMinute(uint32_t boundarySec) {
    for (size_t idx = 0; idx < NUM_METRICS; idx++) {
        WindowState &w = s_window[idx];
        if (w.cntSec == 0) continue;
        const float mean = (float)(w.sumSec / w.cntSec);
        Sample s = { boundarySec, (uint16_t)(idx + 1), scaleValue(mean) };
        s_minute[idx].push(s);
        // Roll into hour accumulator
        w.sumMin += mean;
        w.cntMin++;
        // Reset second accumulator
        w.sumSec = 0;
        w.cntSec = 0;
    }
}

void promoteToHour(uint32_t boundarySec) {
    for (size_t idx = 0; idx < NUM_METRICS; idx++) {
        WindowState &w = s_window[idx];
        if (w.cntMin == 0) continue;
        const float mean = (float)(w.sumMin / w.cntMin);
        Sample s = { boundarySec, (uint16_t)(idx + 1), scaleValue(mean) };
        s_hour[idx].push(s);
        // Reset hour accumulator
        w.sumMin = 0;
        w.cntMin = 0;
    }
}

}  // namespace

bool setup() {
    bool ok = true;
    for (size_t i = 0; i < NUM_METRICS; i++) {
        ok &= s_second[i].init(SEC_CAP_PER_METRIC);
        ok &= s_minute[i].init(MIN_CAP_PER_METRIC);
        ok &= s_hour[i].init(HR_CAP_PER_METRIC);
    }
    s_initOk = ok;
    if (ok) {
        EVT_I("telemetry · rings allocated in PSRAM (%u bytes total)",
              (unsigned)bytesAllocated());
    } else {
        EVT_E("telemetry · PSRAM ring alloc failed (PSRAM disabled / OOM?)");
    }
    return ok;
}

void tick(uint32_t now_ms) {
    if (!s_initOk) return;
    const uint32_t nowSec = now_ms / 1000;
    if (nowSec == s_lastTickSec) return;
    s_lastTickSec = nowSec;

    sample1Hz(nowSec);

    // 2026-06-17: feed the same live snapshot into the state-event
    // detector. Same 1 Hz cadence is plenty for state transitions
    // (which happen on the order of seconds-to-hours), and reusing
    // the telemetry tick keeps total CPU load identical.
    stateTimeline::detectFromLiveState(nowSec);

    // Minute boundary — every 60 sample ticks since boot.
    if (s_lastMinBoundary == 0) s_lastMinBoundary = nowSec;
    if (nowSec - s_lastMinBoundary >= 60) {
        s_lastMinBoundary = nowSec;
        promoteToMinute(nowSec);
        // Hour boundary — every 60 minute boundaries
        if (s_lastHrBoundary == 0) s_lastHrBoundary = nowSec;
        if (nowSec - s_lastHrBoundary >= 3600) {
            s_lastHrBoundary = nowSec;
            promoteToHour(nowSec);
        }
    }
}

Resolution pickResolution(uint32_t windowSec) {
    if (windowSec <= 3600)         return RES_SECOND;
    if (windowSec <= 86400)        return RES_MINUTE;
    return RES_HOUR;
}

size_t snapshot(uint16_t id, Resolution res, uint32_t sinceSec,
                Sample *samples, size_t maxN) {
    if (!s_initOk) return 0;
    const size_t idx = metricIdx(id);
    if (idx >= NUM_METRICS) return 0;

    // First, get the entire ring contents (oldest-first), then filter by sinceSec.
    PsramRing<Sample> *ring = (res == RES_SECOND) ? &s_second[idx] :
                              (res == RES_MINUTE) ? &s_minute[idx] :
                                                    &s_hour[idx];
    const size_t available = ring->count();
    if (available == 0) return 0;

    // Strategy: alloc on stack a small page-sized buffer, snapshot up
    // to maxN raw records, then filter in place. The maxN cap from
    // the caller bounds memory use.
    const size_t toCopy = available < maxN ? available : maxN;
    ring->snapshot(samples, toCopy);
    if (sinceSec == 0) return toCopy;

    // Filter in place: keep records with timestampSec >= sinceSec.
    size_t w = 0;
    for (size_t r = 0; r < toCopy; r++) {
        if (samples[r].timestampSec >= sinceSec) {
            if (w != r) samples[w] = samples[r];
            w++;
        }
    }
    return w;
}

const char *metricName(uint16_t id) {
    const size_t idx = metricIdx(id);
    if (idx >= NUM_METRICS) return nullptr;
    return METRIC_NAMES[idx];
}

uint16_t metricByName(const char *name) {
    if (!name || !*name) return 0;
    for (size_t i = 0; i < NUM_METRICS; i++) {
        if (strcmp(name, METRIC_NAMES[i]) == 0) return (uint16_t)(i + 1);
    }
    return 0;
}

size_t bytesAllocated() {
    size_t total = 0;
    for (size_t i = 0; i < NUM_METRICS; i++) {
        total += s_second[i].bytesAllocated();
        total += s_minute[i].bytesAllocated();
        total += s_hour[i].bytesAllocated();
    }
    return total;
}

size_t recordCount(Resolution res) {
    size_t total = 0;
    PsramRing<Sample> *arr = (res == RES_SECOND) ? s_second :
                              (res == RES_MINUTE) ? s_minute :
                                                    s_hour;
    for (size_t i = 0; i < NUM_METRICS; i++) total += arr[i].count();
    return total;
}

}  // namespace telemetry
