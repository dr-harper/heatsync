#include "src/web/routes/timeline.h"
#include <esp_heap_caps.h>
#include "src/web/web_helpers.h"
#include "src/diag/state_timeline.h"

namespace routes::timeline {

// GET /api/defrost/stats — defrost cycle summary computed from the
// state-event timeline. Used by the dashboard "Today's defrosts" card.
//
// {
//   "in_defrost_now":   false,
//   "today_count":      3,
//   "today_total_sec":  640,
//   "today_total_min":  10.7,
//   "longest_today_sec": 247,
//   "week_count":       21,
//   "last_defrost_at":  87324,     // seconds-since-boot, or null
//   "uptime_sec":       100000
// }
static void handleDefrostStats() {
    if (!requireAuth()) return;
    const uint32_t nowSec = (uint32_t)(millis() / 1000);
    const stateTimeline::DefrostStats s = stateTimeline::computeDefrostStats(nowSec);

    char body[320];
    int n = snprintf(body, sizeof(body),
        "{\"in_defrost_now\":%s,"
        "\"today_count\":%u,"
        "\"today_total_sec\":%u,"
        "\"today_total_min\":%.1f,"
        "\"longest_today_sec\":%u,"
        "\"week_count\":%u,"
        "\"last_defrost_at\":%s,"
        "\"uptime_sec\":%u}",
        s.in_defrost_now ? "true" : "false",
        (unsigned)s.today_count,
        (unsigned)s.today_total_sec,
        s.today_total_sec / 60.0,
        (unsigned)s.longest_today_sec,
        (unsigned)s.week_count,
        s.last_defrost_at ? String(s.last_defrost_at).c_str() : "null",
        (unsigned)nowSec);
    if (n < 0 || n >= (int)sizeof(body)) {
        server.send(500, "text/plain", "encode");
        return;
    }
    server.send(200, "application/json", body);
}

// GET /api/timeline?since=Nsec&limit=N — JSONL stream of structured
// HVAC state-events from the PSRAM timeline ring. One JSON object per
// line. Used by the dashboard timeline visualisation.
//
//   {"t":12345,"e":"comp_on","v":280}    // payload v = compFreq×10 = 28.0Hz
//   {"t":12388,"e":"defrost_start"}
//   {"t":12635,"e":"defrost_end","v":247}  // payload = duration in sec
//   {"t":13002,"e":"comp_off"}
//
// Query:
//   since=N  filter events with timestampSec >= N (default 0)
//   limit=N  cap rows returned (default 500, max 2048)
static void handleTimeline() {
    if (!requireAuth()) return;
    const uint32_t sinceSec = (uint32_t)server.arg("since").toInt();
    size_t maxN  = (size_t)server.arg("limit").toInt();
    if (maxN == 0)    maxN = 500;
    if (maxN > 2048)  maxN = 2048;

    server.setContentLength(CONTENT_LENGTH_UNKNOWN);
    server.send(200, "application/x-ndjson", "");

    stateTimeline::StateEvent *buf = (stateTimeline::StateEvent *)heap_caps_malloc(
        maxN * sizeof(stateTimeline::StateEvent),
        MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!buf) {
        server.sendContent("{\"error\":\"alloc\"}\n");
        return;
    }
    const size_t got = stateTimeline::snapshot(buf, maxN, sinceSec);
    char line[128];
    for (size_t i = 0; i < got; i++) {
        const stateTimeline::StateEvent &e = buf[i];
        int n;
        if (e.payload != 0) {
            n = snprintf(line, sizeof(line),
                         "{\"t\":%lu,\"e\":\"%s\",\"v\":%ld}\n",
                         (unsigned long)e.timestampSec,
                         stateTimeline::eventTypeName(e.type),
                         (long)e.payload);
        } else {
            n = snprintf(line, sizeof(line),
                         "{\"t\":%lu,\"e\":\"%s\"}\n",
                         (unsigned long)e.timestampSec,
                         stateTimeline::eventTypeName(e.type));
        }
        if (n > 0) server.sendContent(line, n);
    }
    heap_caps_free(buf);
}

void registerRoutes(WebServer &server) {
    server.on("/api/defrost/stats", HTTP_GET, handleDefrostStats);
    server.on("/api/timeline",      HTTP_GET, handleTimeline);
}

}   // namespace routes::timeline
