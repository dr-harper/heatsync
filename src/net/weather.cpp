#include "src/net/weather.h"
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

constexpr const char *OPEN_METEO_HOST    = "api.open-meteo.com";
constexpr const char *OPEN_METEO_GEO_HOST = "geocoding-api.open-meteo.com";
constexpr uint16_t    OPEN_METEO_PORT     = 443;
constexpr uint32_t    REFRESH_MS          = (uint32_t)WEATHER_REFRESH_MIN * 60 * 1000;
constexpr uint32_t    RETRY_AFTER_FAIL_MS = 2 * 60 * 1000;   // 2 min after a failed attempt

WeatherCache cache;
HvacConfig  *cfgPtr = nullptr;
bool         needsRefreshNow = true;        // true on boot / config change

// Cache mutex — guards CacheLock-scoped writes from the HTTPS worker
// against reads from the main loop (weatherGet) and tick. The async
// dispatch itself now lives in src/net/https_worker.cpp; this file
// just defines a handler the worker calls.
SemaphoreHandle_t cacheMutex        = nullptr;

struct CacheLock {
    bool held;
    CacheLock() : held(false) {
        if (cacheMutex) held = (xSemaphoreTake(cacheMutex, pdMS_TO_TICKS(50)) == pdTRUE);
    }
    ~CacheLock() { if (held && cacheMutex) xSemaphoreGive(cacheMutex); }
};

bool configured() {
    return cfgPtr &&
        cfgPtr->weatherLat >= -90.0f && cfgPtr->weatherLat <= 90.0f &&
        cfgPtr->weatherLon >= -180.0f && cfgPtr->weatherLon <= 180.0f;
}

// Cert validation skipped intentionally — Open-Meteo is a no-auth
// public endpoint; pinning a CA cert just adds a moving part for
// zero security gain. fetchString below handles handshake-wait,
// chunked responses, the heap/RSSI/boot-quiet gates, and the BLE
// pause RAII — see src/net/net_resource.h for the centralised
// implementation.
//
// (Pre-flight gates were previously a local tlsPreflight() function
// duplicated across weather / carbon / octopus / updater. Removed
// 2026-05-29 as part of the net_resource consolidation — see also
// ADR-001's under-load section.)
//   3. Largest heap block too small → the body String allocation
//      will fail mid-stream and may panic. 30 KB leaves comfortable
//      margin (16 KB for the TLS record buffer + 14 KB for body +
//      misc small allocations).
//   4. Boot stabilisation — first 60 s after the firmware came up
//      are the noisiest for WiFi association. Defer until later.
//
// 2026-05-25: previous threshold of 18 KB caused a `panic (crash)`
// reset when a fetch landed during a heap dip. Belt-and-braces now.
// Parse a comma-separated float array into cache.hourly. Returns the
// number of values written (capped at WEATHER_HOURS_MAX).
uint8_t parseHourlyArray(const String &arr) {
    uint8_t n = 0;
    int     i = 0;
    while (i < (int)arr.length() && n < WEATHER_HOURS_MAX) {
        int j = arr.indexOf(',', i);
        if (j < 0) j = arr.length();
        String tok = arr.substring(i, j);
        tok.trim();
        if (tok.length() > 0 && tok != "null") {
            cache.hourly[n] = tok.toFloat();
        } else {
            cache.hourly[n] = NAN;
        }
        n++;
        i = j + 1;
    }
    // Fill remaining slots with NAN so consumers don't trip on stale data
    // from a previous (longer) response.
    for (uint8_t k = n; k < WEATHER_HOURS_MAX; k++) cache.hourly[k] = NAN;
    return n;
}

// Helper for setting cache.lastError without holding the lock the full
// duration of fetchForecast. Brief lock, single write.
void setLastErrorLocked(uint8_t err) {
    CacheLock _lock;
    cache.lastError = err;
}

bool fetchForecast() {
    // Do NOT lock during the HTTPS GET — it can block for seconds and
    // would starve readers. We lock only when actually mutating cache
    // fields (the early-return error cases below, plus the final
    // parse+write block at the bottom of this function).
    if (!configured())               { setLastErrorLocked(1); return false; }
    if (WiFi.status() != WL_CONNECTED) { setLastErrorLocked(2); return false; }

    char path[160];
    snprintf(path, sizeof(path),
        "/v1/forecast?latitude=%.4f&longitude=%.4f&hourly=temperature_2m"
        "&forecast_days=2&timezone=auto",
        cfgPtr->weatherLat, cfgPtr->weatherLon);

    net_resource::FetchOpts opts{};
    opts.moduleName      = "weather";
    opts.host            = OPEN_METEO_HOST;
    opts.userAgent       = "HeatSync/1.0 (https://heatsync.local)";
    // Open-Meteo's heap profile is dominated by TLS, not the body
    // (~1.5 KB JSON). Single attempt: every failed retry on this
    // hardware fragments heap further — see ADR-001. The outer
    // schedule (30-min regular, 5-min after-fail) handles transients.
    opts.maxAttempts     = 1;
    String body;
    if (!net_resource::resultIsOk(net_resource::fetchString(opts, path, body))) {
        setLastErrorLocked(3);
        return false;
    }

    // Open-Meteo's response includes "temperature_2m":"°C" inside
    // hourly_units BEFORE the real "temperature_2m":[...] under hourly,
    // so a naive search by key alone grabs the wrong array. Locate the
    // hourly block first, then the array inside it.
    int hourlyKey = body.indexOf("\"hourly\":{");
    if (hourlyKey < 0) {
        setLastErrorLocked(5);
        EVT_W("weather · parse failed (no hourly block)");
        return false;
    }
    String hourArr = json_scan::arrayBody(body, "temperature_2m",
                                          2048, hourlyKey);
    if (hourArr.length() == 0) {
        setLastErrorLocked(5);
        EVT_W("weather · parse failed (no temperature_2m array)");
        return false;
    }
    // All remaining cache writes happen under one lock so readers see a
    // consistent snapshot (the hours array + timezone + firstHourEpoch
    // + valid flag must all reflect the same fetch).
    CacheLock _lock;
    cache.hours = parseHourlyArray(hourArr);

    // Pull the timezone string + the first time entry's epoch. Open-Meteo
    // returns times as ISO8601 in the local timezone — parse the first
    // one as a struct tm and convert to epoch.
    String tz = json_scan::stringField(body, "timezone");
    strncpy(cache.timezone, tz.c_str(), sizeof(cache.timezone) - 1);
    cache.timezone[sizeof(cache.timezone) - 1] = '\0';

    // Same hourly-block scoping for the time array — "time":"iso8601"
    // sits in hourly_units ahead of the real "time":[...] under hourly.
    String timeArr = json_scan::arrayBody(body, "time", 2048, hourlyKey);
    int q1 = timeArr.indexOf('"');
    int q2 = timeArr.indexOf('"', q1 + 1);
    if (q1 >= 0 && q2 > q1) {
        String first = timeArr.substring(q1 + 1, q2);  // "2026-05-20T13:00"
        struct tm tm = {};
        // ISO8601 without seconds — parse manually to avoid relying on
        // strptime (not always available in newage-cores).
        int y, mo, d, h, mi;
        if (sscanf(first.c_str(), "%d-%d-%dT%d:%d", &y, &mo, &d, &h, &mi) == 5) {
            tm.tm_year = y - 1900;
            tm.tm_mon  = mo - 1;
            tm.tm_mday = d;
            tm.tm_hour = h;
            tm.tm_min  = mi;
            tm.tm_sec  = 0;
            // Open-Meteo returns local times in the requested timezone.
            // Convert to UTC epoch using utc_offset_seconds.
            float utcOffset = json_scan::floatField(body, "utc_offset_seconds", 0.0f);
            time_t localEpoch = mktime(&tm);
            // mktime treats tm as local; on the device local == UTC unless
            // configureTime() was called, so apply the offset manually.
            cache.firstHourEpoch = (uint32_t)(localEpoch - (long)utcOffset);
        }
    }

    cache.valid          = true;
    cache.lastError      = 0;
    cache.fetchedAtEpoch = (uint32_t)time(nullptr);
    EVT_I("weather · fetched %d hours, tz=%s", cache.hours, cache.timezone);
    return true;
}

}   // namespace

// Worker handler — invoked by the shared HTTPS worker task (see
// src/net/https_worker.cpp) when a WeatherFetch job is dequeued.
// Runs on the worker's 12 KB stack; we used to spawn a 6 KB stack
// just for this. Defensive gates intentionally re-checked here in
// case state changed between enqueue and dispatch.
void weatherHandleFetchJob() {
    if (cfgPtr && configured()) {
        fetchForecast();
    }
}

void setupWeather(HvacConfig &cfg) {
    cfgPtr = &cfg;
    memset(&cache, 0, sizeof(cache));
    for (int i = 0; i < WEATHER_HOURS_MAX; i++) cache.hourly[i] = NAN;
    needsRefreshNow = configured();   // queue first fetch if config is ready

    cacheMutex = xSemaphoreCreateMutex();
}

void weatherTick() {
    if (!cfgPtr || !configured()) return;
    if (baseline::isActive()) return;   // pause HTTPS fetches during calibration
    uint32_t now = millis();
    uint32_t since = now - cache.lastAttemptMs;
    bool dueRegular = since >= REFRESH_MS;
    bool dueRetry   = !cache.valid && since >= RETRY_AFTER_FAIL_MS;
    if (!needsRefreshNow && !dueRegular && !dueRetry) return;
    {
        CacheLock _lock;
        cache.lastAttemptMs = now;
    }
    needsRefreshNow = false;
    httpsWorkerEnqueue(HttpsJobKind::WeatherFetch);
}

void weatherForceRefresh() {
    needsRefreshNow = true;
    httpsWorkerEnqueue(HttpsJobKind::WeatherFetch);
}

// Same snapshot pattern as carbonGet — function-local static populated
// under the mutex. Caller (main loop / WebServer task) must finish
// using the returned pointer before calling weatherGet() again. Single-
// threaded callers satisfy this trivially.
const WeatherCache *weatherGet() {
    static WeatherCache snap;
    if (cacheMutex && xSemaphoreTake(cacheMutex, pdMS_TO_TICKS(50)) == pdTRUE) {
        snap = cache;
        xSemaphoreGive(cacheMutex);
    }
    return &snap;
}

bool weatherGeocode(const String &query, float &lat, float &lon,
                    char *placeOut, size_t placeOutSize) {
    if (query.length() == 0) return false;
    if (WiFi.status() != WL_CONNECTED) return false;

    // URL-encode the query — basic, just space → %20 + the common
    // gotchas (& ?). Postcodes / city names rarely contain anything else.
    String enc;
    enc.reserve(query.length() * 2);
    for (size_t i = 0; i < query.length(); i++) {
        char c = query[i];
        if (c == ' ')      enc += "%20";
        else if (c == '&') enc += "%26";
        else if (c == '?') enc += "%3F";
        else if (c == '#') enc += "%23";
        else               enc += c;
    }

    String path = "/v1/search?count=1&name=" + enc;
    net_resource::FetchOpts opts{};
    opts.moduleName = "weather-geo";
    opts.host       = OPEN_METEO_GEO_HOST;
    opts.maxAttempts = 1;
    String body;
    if (!net_resource::resultIsOk(net_resource::fetchString(opts, path, body))) {
        return false;
    }

    // Geocoding response shape:
    //   {"results":[{"id":...,"name":"London","latitude":51.51,"longitude":-0.13,"country":"United Kingdom",...}]}
    // If no match, "results" is absent. We search for the first lat/lon
    // pair after the "results" key.
    int r = body.indexOf("\"results\"");
    if (r < 0) return false;
    int lk = body.indexOf("\"latitude\"", r);
    int gk = body.indexOf("\"longitude\"", r);
    int nk = body.indexOf("\"name\"", r);
    int ck = body.indexOf("\"country\"", r);
    if (lk < 0 || gk < 0) return false;
    lat = json_scan::floatField(body, "latitude", 1000.0f, lk);
    lon = json_scan::floatField(body, "longitude", 1000.0f, gk);
    if (lat > 90.0f || lat < -90.0f || lon > 180.0f || lon < -180.0f) return false;

    if (placeOut && placeOutSize > 0) {
        String name    = nk >= 0 ? json_scan::stringField(body, "name", nk)    : "";
        String country = ck >= 0 ? json_scan::stringField(body, "country", ck) : "";
        String label = name;
        if (country.length() > 0 && country != name) {
            if (label.length() > 0) label += ", ";
            label += country;
        }
        if (label.length() == 0) label = query;
        strncpy(placeOut, label.c_str(), placeOutSize - 1);
        placeOut[placeOutSize - 1] = '\0';
    }
    return true;
}
