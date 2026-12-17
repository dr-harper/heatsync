#include "src/backup/archive_writer.h"

#include <cmath>
#include <ctime>
#include <string.h>
#include <esp_heap_caps.h>
#include <Arduino.h>

#include "src/build/version.h"
#include "src/security/device_identity.h"
#include "src/diag/telemetry.h"
#include "src/diag/state_timeline.h"

namespace backup {

// Metric name lookup — 1:1 with telemetry::MetricId in
// src/diag/telemetry.h and the enum in
// shared/schemas/sample-v1.json.
static const char *metricName(uint16_t id) {
    using namespace telemetry;
    switch (id) {
        case METRIC_OUTDOOR_TEMP:   return "outdoor_temp";
        case METRIC_ROOM_TEMP:      return "room_temp";
        case METRIC_FLOW_ACTUAL:    return "flow_actual";
        case METRIC_FLOW_TARGET:    return "flow_target";
        case METRIC_WATER_INLET:    return "water_inlet";
        case METRIC_TANK_TEMP:      return "tank_temp";
        case METRIC_TARGET_TEMP:    return "target_temp";
        case METRIC_DHW_TARGET:     return "dhw_target";
        case METRIC_COMP_FREQ:      return "comp_freq_hz";
        case METRIC_CURRENT_A:      return "current_a";
        case METRIC_POWER_W:        return "power_w";
        case METRIC_EVA_IN:         return "eva_in";
        case METRIC_EVA_OUT:        return "eva_out";
        case METRIC_HEAP_FREE:      return "heap_free_bytes";
        case METRIC_RSSI:           return "wifi_rssi_dbm";
        case METRIC_CHIP_TEMP:      return "chip_temp_c";
        case METRIC_BUS_PKTS_PER_S: return "bus_pps";
        case METRIC_FAN_RPM:        return "fan_rpm";
        case METRIC_ODU_MODE:       return "odu_mode";
        case METRIC_HEAT_COOL:      return "heat_cool";
        case METRIC_THERMAL_W:      return "thermal_w";
        case METRIC_FLOW_RATE:      return "flow_rate";
        case METRIC_COP:            return "live_cop";
        default:                    return nullptr;
    }
}

static const char *eventName(uint8_t t) {
    using namespace stateTimeline;
    switch (t) {
        case EVT_BOOT:             return "boot";
        case EVT_DHW_ON:           return "dhw_on";
        case EVT_DHW_OFF:          return "dhw_off";
        case EVT_COMP_ON:          return "compressor_on";
        case EVT_COMP_OFF:         return "compressor_off";
        case EVT_DEFROST_START:    return "defrost_start";
        case EVT_DEFROST_END:      return "defrost_end";
        case EVT_FAULT:            return "fault_raised";
        case EVT_FAULT_CLEAR:      return "fault_cleared";
        case EVT_MODE_CHANGE:      return "mode_change";
        case EVT_ODU_MODE_CHANGE:  return "odu_mode_change";
        case EVT_HEAT_COOL_CHANGE: return "heat_cool_change";
        default:                   return nullptr;
    }
}

ArchiveResult buildArchive(ArchiveBuf *out) {
    memset(out, 0, sizeof(*out));

    // Layout in one PSRAM allocation:
    //   [ 0 .. ENV_MAX )       envelope line (fixed max 512 bytes)
    //   [ ENV_MAX .. TOTAL )   records body (up to ~4 MB)
    // Kept as one alloc so consumers only free once.
    constexpr size_t ENV_MAX  = 512;
    constexpr size_t BODY_MAX = 4 * 1024 * 1024;
    constexpr size_t TOTAL    = ENV_MAX + BODY_MAX;

    char *buf = (char *)heap_caps_malloc(TOTAL,
                                         MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!buf) return ARCHIVE_NO_PSRAM;
    char *bodyPtr = buf + ENV_MAX;
    size_t bodyLen = 0;
    size_t recordCount = 0;

    // Refuse if NTP hasn't synced — the schema requires valid Unix
    // seconds and confidently-wrong timestamps would corrupt any
    // downstream aggregation. Consumers can safely retry later.
    time_t nowSec = time(nullptr);
    if (nowSec < 24 * 3600) {
        heap_caps_free(buf);
        return ARCHIVE_CLOCK_NOT_SYNCED;
    }
    const uint32_t upSec = (uint32_t)(millis() / 1000);
    const uint32_t bootEpoch = (uint32_t)nowSec - upSec;

    uint32_t winStart = UINT32_MAX, winEnd = 0;
    auto observe = [&](uint32_t ts) {
        if (ts < winStart) winStart = ts;
        if (ts > winEnd)   winEnd   = ts;
    };

    char line[192];
    auto emit = [&](int n) {
        if (n <= 0 || n >= (int)sizeof(line)) return;
        if (bodyLen + (size_t)n + 1 > BODY_MAX) return;
        memcpy(bodyPtr + bodyLen, line, (size_t)n);
        bodyLen += (size_t)n;
        // The HMAC contract joins record lines with '\n' (no
        // trailing newline overall). Emitting '\n' between records
        // produces exactly N-1 newlines for N records, plus the
        // trailing one at the end that we strip before signing.
        bodyPtr[bodyLen++] = '\n';
        recordCount++;
    };

    // Samples.
    constexpr size_t SNAP_MAX = 4096;
    telemetry::Sample *snap = (telemetry::Sample *)heap_caps_malloc(
        SNAP_MAX * sizeof(telemetry::Sample),
        MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!snap) {
        heap_caps_free(buf);
        return ARCHIVE_NO_PSRAM;
    }
    static const telemetry::Resolution ALL_RES[] = {
        telemetry::RES_SECOND, telemetry::RES_MINUTE, telemetry::RES_HOUR
    };
    static const char *RES_TAG[] = { "sec", "min", "hr" };
    for (uint16_t mid = 1; mid < telemetry::METRIC__COUNT; mid++) {
        const char *name = metricName(mid);
        if (!name) continue;
        for (size_t r = 0; r < sizeof(ALL_RES)/sizeof(ALL_RES[0]); r++) {
            size_t got = telemetry::snapshot(mid, ALL_RES[r], 0, snap, SNAP_MAX);
            for (size_t i = 0; i < got; i++) {
                uint32_t ts = bootEpoch + snap[i].timestampSec;
                observe(ts);
                float v = (float)snap[i].valueScaled / 100.0f;
                int n = snprintf(line, sizeof(line),
                    "{\"kind\":\"sample\",\"t\":%u,\"m\":\"%s\",\"v\":%.3f,\"r\":\"%s\"}",
                    (unsigned)ts, name, (double)v, RES_TAG[r]);
                emit(n);
            }
        }
    }
    heap_caps_free(snap);

    // Events.
    constexpr size_t EVT_MAX = 2048;
    stateTimeline::StateEvent *evbuf = (stateTimeline::StateEvent *)heap_caps_malloc(
        EVT_MAX * sizeof(stateTimeline::StateEvent),
        MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (evbuf) {
        size_t got = stateTimeline::snapshot(evbuf, EVT_MAX, 0);
        for (size_t i = 0; i < got; i++) {
            const stateTimeline::StateEvent &e = evbuf[i];
            const char *y = eventName(e.type);
            if (!y) continue;
            uint32_t ts = bootEpoch + e.timestampSec;
            observe(ts);
            int n;
            if (e.payload != 0) {
                n = snprintf(line, sizeof(line),
                    "{\"kind\":\"event\",\"t\":%u,\"y\":\"%s\",\"p\":{\"value\":%ld}}",
                    (unsigned)ts, y, (long)e.payload);
            } else {
                n = snprintf(line, sizeof(line),
                    "{\"kind\":\"event\",\"t\":%u,\"y\":\"%s\"}",
                    (unsigned)ts, y);
            }
            emit(n);
        }
        heap_caps_free(evbuf);
    }

    // Empty body → set the window to just "now" so aggregates
    // downstream don't see nonsensical bounds.
    if (winStart == UINT32_MAX) { winStart = (uint32_t)nowSec; winEnd = (uint32_t)nowSec; }

    // Sign the body — HMAC-SHA256 over everything up to (not
    // including) the final \n. See shared/README HMAC contract.
    char hmacHex[security::HMAC_HEX_LEN + 1];
    if (!security::signHex((const uint8_t *)bodyPtr,
                            bodyLen > 0 ? bodyLen - 1 : 0,
                            hmacHex)) {
        heap_caps_free(buf);
        return ARCHIVE_HMAC_FAILED;
    }

    // Compose envelope. Fits in ENV_MAX (512 bytes) with room.
    char devId[13];
    security::deviceIdHex(devId);
    int envLen = snprintf(buf, ENV_MAX,
        "{\"kind\":\"envelope\","
        "\"schema_version\":1,"
        "\"device_id\":\"%s\","
        "\"firmware\":{\"version\":\"%s\"},"
        "\"generated_at\":%u,"
        "\"window_start\":%u,"
        "\"window_end\":%u,"
        "\"record_count\":%u,"
        "\"hardware\":{\"board\":\"atoms3r\",\"outdoor_model_code\":null},"
        "\"compression\":\"none\","
        "\"hmac\":\"%s\"}",
        devId, FW_VERSION,
        (unsigned)nowSec,
        (unsigned)winStart, (unsigned)winEnd,
        (unsigned)recordCount, hmacHex);
    if (envLen <= 0 || (size_t)envLen >= ENV_MAX) {
        heap_caps_free(buf);
        return ARCHIVE_ENCODE_FAILED;
    }

    // Assemble: envelope + '\n' + records into a contiguous JSONL
    // string. envelope is at [buf..buf+envLen); we memmove records
    // to sit right after (with a separating '\n').
    // Records currently at [buf+ENV_MAX..buf+ENV_MAX+bodyLen).
    // Target: envelope + '\n' + records.
    buf[envLen++] = '\n';
    // memmove because src (bodyPtr) is inside dst (buf+envLen)? No —
    // envLen < ENV_MAX and bodyPtr = buf + ENV_MAX; no overlap.
    memmove(buf + envLen, bodyPtr, bodyLen);

    out->jsonl        = buf;
    out->len          = envLen + bodyLen;
    out->raw_alloc    = buf;
    out->record_count = recordCount;
    out->window_start = winStart;
    out->window_end   = winEnd;
    return ARCHIVE_OK;
}

void freeArchive(ArchiveBuf *buf) {
    if (!buf || !buf->raw_alloc) return;
    heap_caps_free(buf->raw_alloc);
    memset(buf, 0, sizeof(*buf));
}

}   // namespace backup
