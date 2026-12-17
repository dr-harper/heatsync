#include "src/web/routes/cop.h"
#include <cmath>
#include <esp_heap_caps.h>
#include "src/web/web_helpers.h"
#include "src/diag/telemetry.h"
#include "src/ha/live_state.h"

namespace routes::cop {

// GET /api/cop — instantaneous + rolling-window mean COP.
// Returns:
//   {
//     "now":      3.42 | null,    // last valid sample, or null if standby
//     "hour":     3.51 | null,    // mean over last 1 h
//     "day":      3.38 | null,    // mean over last 24 h
//     "week":     null,           // null until we've accumulated a week
//     "samples":  {"hour": 1832, "day": 43200, "week": 168},
//     "thermalW_now":   4250 | null,
//     "electricalW_now": 1242 | null,
//     "windowSec_max":   86400    // largest window with any valid sample
//   }
//
// Built on the PSRAM telemetry ring: COP is sampled at 1Hz when both
// thermalW > 0 and powerW > 50 W (so the ring contains only "running"
// frames; standby/defrost periods don't contribute to the means).
static void handleCop() {
    if (!requireAuth()) return;

    auto meanOver = [](telemetry::Resolution res, uint32_t windowSec)
                        -> std::pair<size_t, float> {
        // Allocate snapshot buffer in PSRAM (sequential read fits well).
        constexpr size_t MAX_SAMPLES = 4096;
        telemetry::Sample *buf = (telemetry::Sample *)heap_caps_malloc(
            MAX_SAMPLES * sizeof(telemetry::Sample),
            MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!buf) return {0, NAN};
        const uint32_t nowSec = millis() / 1000;
        const uint32_t sinceSec = (windowSec >= nowSec) ? 0 : (nowSec - windowSec);
        const size_t got = telemetry::snapshot(telemetry::METRIC_COP, res,
                                               sinceSec, buf, MAX_SAMPLES);
        if (got == 0) { heap_caps_free(buf); return {0, NAN}; }
        // Mean over scaled values, then divide by 100.
        double sum = 0;
        for (size_t i = 0; i < got; i++) sum += buf[i].valueScaled;
        const float mean = (float)(sum / got / 100.0);
        heap_caps_free(buf);
        return {got, mean};
    };

    // Use minute-resolution for hour window (60 samples max), hour-res
    // for day window (24 samples) and hour-res for week window (168).
    auto [hourN, hourMean] = meanOver(telemetry::RES_MINUTE, 3600);
    auto [dayN,  dayMean]  = meanOver(telemetry::RES_MINUTE, 86400);
    auto [weekN, weekMean] = meanOver(telemetry::RES_HOUR,   7 * 86400);

    // "now" + raw thermalW/electricalW from current live state, not
    // from the ring, so the user sees the very latest tick (telemetry
    // samples at 1 Hz so could be up to 1 s stale).
    //
    // Whole-system electric = outdoor (0x8414) + indoor (0x4284). The
    // outdoor reading dominates by ~10× under load (compressor + fan)
    // but the indoor draw (controller + circulation pump + aux) is
    // 30-80 W in every operating regime and rises to ~150 W with the
    // primary pump at PWM 100. Ignoring it inflates COP by 2-8% on
    // high-COP days. Falls back to outdoor-only when the indoor
    // register is silent (documented no-broadcast on E-series
    // firmware — see ha_bridge.cpp:0x4284 case).
    float thermalNow = NAN, electricNow = NAN, indoorAuxNow = NAN;
    for (const auto &a : liveAddresses()) {
        const LiveDeviceState *st = liveStateGet(a);
        if (!st) continue;
        if (a.size() >= 2 && a[0] == '2' && !std::isnan(st->thermalW))
            thermalNow = st->thermalW;
        if (a.size() >= 2 && a[0] == '1' && !std::isnan(st->powerW))
            electricNow = st->powerW;
        if (a.size() >= 2 && a[0] == '1' && !std::isnan(st->indoorPowerW))
            indoorAuxNow = st->indoorPowerW;
    }
    float electricTotalNow = electricNow;
    if (!std::isnan(electricNow) && !std::isnan(indoorAuxNow))
        electricTotalNow = electricNow + indoorAuxNow;
    float copNow = NAN;
    if (!std::isnan(thermalNow) && !std::isnan(electricTotalNow) &&
        electricTotalNow > 50.0f && thermalNow > 0) {
        copNow = thermalNow / electricTotalNow;
        if (copNow < 0.5f || copNow > 15.0f) copNow = NAN;
    }

    // Compose JSON. ChunkBuffer-style direct concat for simplicity —
    // total response < 256 bytes.
    char body[400];
    auto valOrNull = [](char *dst, size_t cap, float v, int dec) {
        if (std::isnan(v)) return snprintf(dst, cap, "null");
        return snprintf(dst, cap, "%.*f", dec, (double)v);
    };
    char copNowS[16], hourS[16], dayS[16], weekS[16];
    char thermS[16], elecOduS[16], elecIduS[16], elecTotS[16];
    valOrNull(copNowS,  sizeof(copNowS),  copNow,   2);
    valOrNull(hourS,    sizeof(hourS),    hourMean, 2);
    valOrNull(dayS,     sizeof(dayS),     dayMean,  2);
    valOrNull(weekS,    sizeof(weekS),    weekMean, 2);
    valOrNull(thermS,   sizeof(thermS),   thermalNow,       0);
    valOrNull(elecOduS, sizeof(elecOduS), electricNow,      0);
    valOrNull(elecIduS, sizeof(elecIduS), indoorAuxNow,     0);
    valOrNull(elecTotS, sizeof(elecTotS), electricTotalNow, 0);
    int n = snprintf(body, sizeof(body),
        "{\"now\":%s,\"hour\":%s,\"day\":%s,\"week\":%s,"
        "\"samples\":{\"hour\":%u,\"day\":%u,\"week\":%u},"
        "\"thermalW_now\":%s,"
        "\"electricalW_now\":%s,"      // kept for back-compat = odu only
        "\"electricalW_odu\":%s,"
        "\"electricalW_idu\":%s,"
        "\"electricalW_total\":%s}",
        copNowS, hourS, dayS, weekS,
        (unsigned)hourN, (unsigned)dayN, (unsigned)weekN,
        thermS, elecOduS, elecOduS, elecIduS, elecTotS);
    if (n < 0 || n >= (int)sizeof(body)) {
        server.send(500, "text/plain", "encode");
        return;
    }
    server.send(200, "application/json", body);
}

void registerRoutes(WebServer &server) {
    server.on("/api/cop", HTTP_GET, handleCop);
}

}   // namespace routes::cop
