#include "src/net/carbon.h"
#include "src/net/net_resource.h"
#include "src/net/https_worker.h"
#include "src/util/json_scan.h"
#include "src/hw/event_log.h"
#include "src/analysis/baseline.h"
#include <WiFi.h>
#include <time.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

namespace {

constexpr const char *CARBON_HOST = "api.carbonintensity.org.uk";
constexpr const char *POSTCODES_HOST = "api.postcodes.io";
constexpr uint32_t POLL_PERIOD_MS = 30UL * 60UL * 1000UL;     // 30 min
constexpr uint32_t RETRY_FAIL_MS  = 5UL * 60UL * 1000UL;      // 5 min

CarbonCache cache;
HvacConfig *cfgPtr = nullptr;
bool refreshRequested = false;
bool firstCheckScheduled = false;

// ── Async worker ─────────────────────────────────────────────────────────
// The carbon HTTPS calls block for up to 18 s per attempt (TLS handshake
// + GET). We can't run them from the main loop or the WebServer wedges
// for the duration. The execution context is now the shared HTTPS
// worker task (src/net/https_worker.cpp) — it dequeues a CarbonFetch
// job and calls carbonHandleFetchJob() on its own 12 KB stack.
//
// Cache access is protected by a mutex: the worker writes during
// performFetch(); the main loop reads via carbonGet() / the scheduler
// helpers. carbonTick() just enqueues — itself non-blocking.
SemaphoreHandle_t cacheMutex       = nullptr;

// RAII-ish guard so we can't forget to release the mutex on an early
// return inside performFetch / parseRegionalResponse. Locks for the
// scope; releases on scope-exit. Short-timeout take (50 ms) so the
// main loop's reads can't be starved indefinitely if the task ever
// holds the lock badly long — at worst they see slightly-stale data.
struct CacheLock {
    bool held;
    CacheLock() : held(false) {
        if (cacheMutex) held = (xSemaphoreTake(cacheMutex, pdMS_TO_TICKS(50)) == pdTRUE);
    }
    ~CacheLock() { if (held && cacheMutex) xSemaphoreGive(cacheMutex); }
};

void setError(const char *fmt, ...) {
    va_list ap; va_start(ap, fmt);
    CacheLock _lock;
    vsnprintf(cache.lastError, sizeof(cache.lastError), fmt, ap);
    va_end(ap);
}

// ─── Stream-parsing the carbon-intensity regional response ───────────────
//
// The carbon-intensity 24-hour regional forecast is a 30-50 KB JSON
// document. Holding the whole body in RAM (the historical
// `https.getString()` pattern) costs ~50 KB on top of the TLS handshake's
// ~35 KB allocation — ~85 KB combined, which is more than the heap
// budget under BLE pressure on the Atom S3 Lite (see ADR-001 status
// update 2026-05-29). The stream parser below drops the body cost to
// ~1 KB by reading chunks via `https.getStream()` and scanning a small
// rolling buffer for the keys we care about.
//
// What we extract (everything else is discarded as it streams past):
//   "shortname"     → cache.regionShortname (once near the top)
//   "from"          → first slot's epoch only (most recent seen wins)
//   "forecast":N    → cache.forecastG[0..47], in document order
//
// Why a rolling buffer + scan rather than a streaming JSON parser
// (e.g. ArduinoJson's Stream variant): ArduinoJson allocates nodes
// for parsed values, which is the cost we're trying to avoid. A
// hand-rolled keyword scan is ~80 lines and uses fixed-size buffers.
//
// The order invariant — `"from"` always appears before its sibling
// `"forecast"` within each slot's object — is what makes this safe to
// stream. We remember the most recent `"from"` seen and pair it with
// the next `"forecast"` we hit.
namespace {

constexpr size_t SCAN_CHUNK_BYTES = 512;
constexpr size_t SCAN_OVERLAP     = 64;   // > max key+value length we extract

bool parseRegionalStream(Stream &stream, uint32_t deadlineMs) {
    CacheLock _lock;

    // Reset accumulators in case a prior parse left state behind.
    cache.regionShortname[0] = '\0';
    uint8_t n = 0;
    uint32_t firstEpoch = 0;
    bool gotShortname = false;
    char pendingFrom[24] = {0};

    // Rolling buffer: stream reads land at the tail; the scanner
    // processes everything before the OVERLAP suffix, then memmoves
    // the tail (which may contain a partial keyword) back to the
    // front. Net effect: at most SCAN_CHUNK_BYTES + SCAN_OVERLAP bytes
    // resident at any time, regardless of total body size.
    char buf[SCAN_CHUNK_BYTES + SCAN_OVERLAP + 1] = {0};
    size_t buflen = 0;

    while (millis() < deadlineMs) {
        // Top up the buffer.
        size_t cap = SCAN_CHUNK_BYTES + SCAN_OVERLAP - buflen;
        if (cap > 0) {
            int got = stream.readBytes(buf + buflen, cap);
            if (got > 0) {
                buflen += got;
            } else if (!stream.available()) {
                // No more bytes to read AND none queued — stream done.
                if (buflen == 0) break;
            } else {
                delay(5);   // yield while server is mid-send
            }
        }

        // Scan everything except the OVERLAP suffix (which may hold a
        // partial keyword that needs more buffer behind it before we
        // can extract its value safely).
        size_t scanLimit = (buflen > SCAN_OVERLAP) ? buflen - SCAN_OVERLAP : buflen;
        size_t scanPos   = 0;

        while (scanPos < scanLimit) {
            if (buf[scanPos] != '"') { scanPos++; continue; }

            // "shortname":"..."  — once near the top of the document.
            if (!gotShortname && scanPos + 11 <= buflen &&
                memcmp(buf + scanPos, "\"shortname\"", 11) == 0) {
                size_t p = scanPos + 11;
                while (p < buflen && (buf[p] == ' ' || buf[p] == ':' ||
                                      buf[p] == '\t')) p++;
                if (p < buflen && buf[p] == '"') {
                    p++;
                    size_t valStart = p;
                    while (p < buflen && buf[p] != '"') p++;
                    if (p < buflen) {
                        size_t len = p - valStart;
                        if (len > sizeof(cache.regionShortname) - 1)
                            len = sizeof(cache.regionShortname) - 1;
                        memcpy(cache.regionShortname, buf + valStart, len);
                        cache.regionShortname[len] = '\0';
                        gotShortname = true;
                        scanPos = p + 1;
                        continue;
                    }
                }
                scanPos++; continue;
            }

            // "from":"ISO timestamp" — overwrites pendingFrom each time;
            // the most recent one wins (we pair it with the next
            // "forecast" we hit, which is the same slot).
            if (scanPos + 6 <= buflen &&
                memcmp(buf + scanPos, "\"from\"", 6) == 0) {
                size_t p = scanPos + 6;
                while (p < buflen && (buf[p] == ' ' || buf[p] == ':' ||
                                      buf[p] == '\t')) p++;
                if (p < buflen && buf[p] == '"') {
                    p++;
                    size_t valStart = p;
                    while (p < buflen && buf[p] != '"') p++;
                    if (p < buflen) {
                        size_t len = p - valStart;
                        if (len > sizeof(pendingFrom) - 1)
                            len = sizeof(pendingFrom) - 1;
                        memcpy(pendingFrom, buf + valStart, len);
                        pendingFrom[len] = '\0';
                        scanPos = p + 1;
                        continue;
                    }
                }
                scanPos++; continue;
            }

            // "forecast":N — the slot's forecast value. On slot 0,
            // parse pendingFrom into firstEpoch.
            if (n < CARBON_HOURLY_SLOTS && scanPos + 10 <= buflen &&
                memcmp(buf + scanPos, "\"forecast\"", 10) == 0) {
                size_t p = scanPos + 10;
                while (p < buflen && (buf[p] == ' ' || buf[p] == ':' ||
                                      buf[p] == '\t')) p++;
                bool neg = false;
                if (p < buflen && buf[p] == '-') { neg = true; p++; }
                int v = 0;
                bool any = false;
                while (p < buflen && buf[p] >= '0' && buf[p] <= '9') {
                    v = v * 10 + (buf[p] - '0');
                    p++; any = true;
                }
                if (any && v >= 0 && v <= 1500) {
                    cache.forecastG[n] = (uint16_t)(neg ? -v : v);
                    if (n == 0 && pendingFrom[0]) {
                        int y, mo, d, h, mi;
                        if (sscanf(pendingFrom, "%d-%d-%dT%d:%d",
                                   &y, &mo, &d, &h, &mi) == 5) {
                            struct tm tmv = {};
                            tmv.tm_year = y - 1900;
                            tmv.tm_mon  = mo - 1;
                            tmv.tm_mday = d;
                            tmv.tm_hour = h;
                            tmv.tm_min  = mi;
                            firstEpoch  = (uint32_t)mktime(&tmv);
                        }
                    }
                    n++;
                }
                scanPos = p;
                continue;
            }

            scanPos++;
        }

        // Discard everything we've scanned, keep the OVERLAP tail.
        size_t keep = buflen - scanPos;
        if (scanPos > 0 && keep > 0) {
            memmove(buf, buf + scanPos, keep);
        }
        buflen = keep;

        if (n >= CARBON_HOURLY_SLOTS) break;
        if (!stream.available() && buflen <= SCAN_OVERLAP) {
            // Stream finished + tail has nothing parseable left.
            break;
        }
    }

    if (n == 0) return false;
    cache.forecastCount  = n;
    cache.firstSlotEpoch = firstEpoch;
    cache.currentG       = cache.forecastG[0];
    cache.valid          = true;
    cache.lastFetchEpoch = (uint32_t)time(nullptr);
    cache.lastError[0]   = '\0';
    EVT_I("carbon · %s %u gCO2/kWh now, %d slots (streamed, heap free=%u largest=%u)",
          cache.regionShortname, cache.currentG, (int)n,
          (unsigned)ESP.getFreeHeap(), (unsigned)ESP.getMaxAllocHeap());
    return true;
}

}   // namespace

// Carbon-intensity fetch: delegates to net_resource::fetchStream so
// the gates / mutex / BleScanPause / retry / logging are shared with
// the other HTTPS modules. parseRegionalStream is the workhorse —
// see above for the rolling-buffer scan that keeps peak heap at
// ~1 KB instead of the 30-50 KB the body would otherwise cost.
bool fetchAndStreamParseCarbon(const String &path) {
    net_resource::FetchOpts opts{};
    opts.moduleName      = "carbon";
    opts.host            = CARBON_HOST;
    opts.userAgent       = "HeatSync/1.0 (carbon-intensity)";
    // Streaming parse means the gate only has to protect TLS itself
    // (~35 KB record buffers) plus the ~1 KB scan buffer. 40 KB gives
    // a small margin. See ADR-001 under-load section.
    opts.minLargestBlock = 40 * 1024;
    opts.bodyTimeoutMs   = 15000;  // ~30-50 KB body @ ~80 kbit/s ≈ 3-5 s
    return net_resource::resultIsOk(
        net_resource::fetchStream(opts, path, parseRegionalStream));
}

// Note on the carbon-intensity response shape, for reference:
//   {"data":{"regionid":12,"shortname":"South England","data":[
//      {"from":"2026-05-21T12:30Z","to":"2026-05-21T13:00Z",
//       "intensity":{"forecast":150,"actual":145,"index":"low"},
//       "generationmix":[...]},
//      ... 47 more half-hour slots ...
//   ]}}
//
// The 30-50 KB total body is dominated by the 48 generationmix
// arrays. parseRegionalStream() above scans the wire for the three
// keys we actually need ("shortname", "from", "forecast") and
// discards everything else as it flows past — peak heap during a
// fetch is the rolling buffer (~1 KB) instead of the whole body.

void performFetch() {
    {
        CacheLock _lock;
        cache.lastAttemptMs = millis();
        // Refresh cached postcode from config — it may have been
        // resolved since boot.
        strncpy(cache.postcode, cfgPtr->carbonPostcode, sizeof(cache.postcode) - 1);
        cache.postcode[sizeof(cache.postcode) - 1] = '\0';
    }

    if (!cfgPtr->carbonEnabled) return;
    if (cfgPtr->carbonPostcode[0] == '\0') {
        setError("no postcode resolved — set weather location first");
        return;
    }

    // Format current UTC time as ISO 8601 (no seconds — the API
    // accepts minute precision). Use a half-hour-aligned `from` so the
    // returned slots line up cleanly with the grid's settlement
    // periods.
    time_t now = time(nullptr);
    if (now < 24 * 3600) { setError("clock not synced (NTP)"); return; }
    struct tm tmv; gmtime_r(&now, &tmv);
    tmv.tm_min = (tmv.tm_min / 30) * 30;   // floor to :00 or :30
    tmv.tm_sec = 0;
    char fromStr[24];
    snprintf(fromStr, sizeof(fromStr), "%04d-%02d-%02dT%02d:%02dZ",
             tmv.tm_year + 1900, tmv.tm_mon + 1, tmv.tm_mday,
             tmv.tm_hour, tmv.tm_min);

    // The plain /regional/postcode/{pc} endpoint returns only the
    // current half-hour. For a 24h forecast we need the explicit
    // fw24h variant with a `from` timestamp.
    String path = String("/regional/intensity/") + fromStr +
                  "/fw24h/postcode/" + cfgPtr->carbonPostcode;
    if (!fetchAndStreamParseCarbon(path)) {
        setError("fetch/parse failed");
    }
}

}   // namespace

// ─── Public API ───────────────────────────────────────────────────────────

bool carbonResolvePostcode(float lat, float lon, char *outPostcode, size_t outSize) {
    if (WiFi.status() != WL_CONNECTED) return false;
    if (lat < -90 || lat > 90 || lon < -180 || lon > 180) return false;

    char path[80];
    snprintf(path, sizeof(path),
             "/postcodes?lon=%.4f&lat=%.4f&limit=1", lon, lat);
    net_resource::FetchOpts opts{};
    opts.moduleName      = "postcodes";
    opts.host            = POSTCODES_HOST;
    opts.userAgent       = "HeatSync/1.0 (postcodes.io)";
    // Postcodes response is <2 KB JSON, TLS dominates the heap.
    opts.minLargestBlock = 35 * 1024;
    String body;
    if (!net_resource::resultIsOk(net_resource::fetchString(opts, path, body))) {
        return false;
    }

    // Response: {"status":200,"result":[{"postcode":"SO51 5AB",...}]}
    String full = json_scan::stringField(body, "postcode");
    if (full.length() == 0) return false;
    // Extract outward code (everything before the space, or full if no space).
    int sp = full.indexOf(' ');
    String outward = sp > 0 ? full.substring(0, sp) : full;
    if (outward.length() == 0 || outward.length() >= (int)outSize) return false;
    strncpy(outPostcode, outward.c_str(), outSize - 1);
    outPostcode[outSize - 1] = '\0';
    EVT_I("carbon · postcode resolved %.4f,%.4f → %s", lat, lon, outPostcode);
    return true;
}

// Worker handler — invoked by the shared HTTPS worker task when a
// CarbonFetch job is dequeued. The enqueue path coalesces duplicates,
// so a burst of carbonForceRefresh() calls still results in a single
// fetch (matching the old xTaskNotifyGive clear-on-exit semantic).
void carbonHandleFetchJob() {
    if (cfgPtr && cfgPtr->carbonEnabled) {
        performFetch();
    }
}

void setupCarbon(HvacConfig &cfg) {
    cfgPtr = &cfg;
    memset(&cache, 0, sizeof(cache));
    strncpy(cache.postcode, cfg.carbonPostcode, sizeof(cache.postcode) - 1);
    cache.enabled = cfg.carbonEnabled;
    firstCheckScheduled = cfg.carbonEnabled;

    cacheMutex = xSemaphoreCreateMutex();
}

void carbonTick() {
    if (!cfgPtr) return;
    if (baseline::isActive()) return;   // pause HTTPS fetches during calibration
    {
        CacheLock _lock;
        cache.enabled = cfgPtr->carbonEnabled;
    }
    if (!cfgPtr->carbonEnabled) return;

    // Read-only check against `cache.lastAttemptMs` and `cache.valid` —
    // these are written only by the worker task under the mutex. A
    // torn read here is harmless: at worst we mis-trigger a fetch by
    // one tick and the next call gets it right.
    uint32_t now = millis();
    bool dueRegular = (now - cache.lastAttemptMs) >= POLL_PERIOD_MS;
    bool dueRetry   = !cache.valid && (now - cache.lastAttemptMs) >= RETRY_FAIL_MS;
    if (firstCheckScheduled || refreshRequested || dueRegular || dueRetry) {
        firstCheckScheduled = false;
        refreshRequested = false;
        httpsWorkerEnqueue(HttpsJobKind::CarbonFetch);
    }
}

void carbonForceRefresh() {
    refreshRequested = true;
    httpsWorkerEnqueue(HttpsJobKind::CarbonFetch);
}

// Returns a pointer to a function-local static snapshot that's safe to
// read concurrent with the worker task's writes. Caller must finish
// using the returned pointer before calling carbonGet() again (the
// snapshot is reused on each call). Main loop is single-threaded so
// this contract is trivially satisfied by existing call sites.
const CarbonCache *carbonGet() {
    static CarbonCache snap;
    if (cacheMutex && xSemaphoreTake(cacheMutex, pdMS_TO_TICKS(50)) == pdTRUE) {
        snap = cache;
        xSemaphoreGive(cacheMutex);
    }
    return &snap;
}

uint16_t carbonGreenestWindow(uint8_t windowSlots, uint32_t *outStart) {
    if (outStart) *outStart = 0;
    // Lock for the whole scan — the forecast array is read 48× and we
    // need a consistent view (no half-updated array slipping in
    // mid-loop while the worker task is rewriting it).
    CacheLock _lock;
    if (!cache.valid || cache.forecastCount < windowSlots) return 0;
    uint16_t bestMeanG = UINT16_MAX;
    int      bestStart = 0;
    for (int i = 0; (i + windowSlots) <= cache.forecastCount; i++) {
        uint32_t sum = 0;
        for (int j = 0; j < windowSlots; j++) sum += cache.forecastG[i + j];
        uint16_t mean = sum / windowSlots;
        if (mean < bestMeanG) { bestMeanG = mean; bestStart = i; }
    }
    if (outStart) *outStart = cache.firstSlotEpoch + (uint32_t)bestStart * 1800;
    return bestMeanG;
}

bool carbonNowInGreenestWindow(uint32_t now, uint8_t windowSlots) {
    uint32_t start = 0;
    if (carbonGreenestWindow(windowSlots, &start) == 0) return false;
    if (start == 0) return false;
    uint32_t end = start + (uint32_t)windowSlots * 1800;
    return now >= start && now < end;
}
