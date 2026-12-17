#include "src/net/net_resource.h"
#include "src/ble/ble_sensor.h"   // BleScanPause RAII
#include "src/hw/event_log.h"     // EVT_I / EVT_W
#include "src/diag/heap_watch.h"  // Phase RAII for attribution

#include <WiFi.h>
#include <WiFiClientSecure.h>
#include "src/security/tls_ca_bundle.h"
#include <HTTPClient.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

namespace net_resource {

namespace {

// Single mutex serialising all HTTPS work. Created at boot in setup().
// Workers (carbon / weather / octopus / agile / updater) block on this
// for the duration of their fetch — typical fetches are 2-8 seconds,
// timing out at 60 s is safe with margin to spare.
SemaphoreHandle_t httpsMutex = nullptr;

// Tiny stack-only RAII for the BLE pause inside fetchStream/fetchString —
// avoids the std::unique_ptr<BleScanPause> dance when pauseBle is set
// conditionally.
struct OptionalBlePause {
    bool active;
    explicit OptionalBlePause(bool pause) : active(pause) {
        if (active) blePauseScan();
    }
    ~OptionalBlePause() {
        if (active) bleResumeScan();
    }
};

// Common pre-flight gate path used by both fetchStream and fetchString.
// Returns FetchResult::Ok if all gates passed; otherwise the specific
// reason for skipping. Caller bails on anything other than Ok.
FetchResult runGates(const FetchOpts &opts) {
    if (WiFi.status() != WL_CONNECTED) return FetchResult::SkippedWifi;

    if (opts.bootQuietMs > 0 && millis() < opts.bootQuietMs) {
        EVT_I("%s · skipping → boot stabilisation (%lu s left)",
              opts.moduleName,
              (unsigned long)((opts.bootQuietMs - millis()) / 1000));
        return FetchResult::SkippedBootQuiet;
    }

    int rssi = WiFi.RSSI();
    if (rssi != 0 && rssi < opts.minRssi) {
        EVT_I("%s · skipping → RSSI %d dBm below %d (TLS unreliable)",
              opts.moduleName, rssi, opts.minRssi);
        return FetchResult::SkippedRssi;
    }

    uint32_t largest = ESP.getMaxAllocHeap();
    if (largest < opts.minLargestBlock) {
        EVT_I("%s · skipping → largest heap block %u < %u (insufficient)",
              opts.moduleName, (unsigned)largest, (unsigned)opts.minLargestBlock);
        return FetchResult::SkippedHeap;
    }

    return FetchResult::Ok;
}

// Build the full URL once per call. Kept inline because String concat
// already costs a small allocation; the helper is just for clarity.
inline String buildUrl(const char *host, const String &path) {
    String url;
    url.reserve(8 + strlen(host) + path.length());
    url = "https://";
    url += host;
    url += path;
    return url;
}

}   // namespace

const char *resultString(FetchResult r) {
    switch (r) {
        case FetchResult::Ok:               return "ok";
        case FetchResult::SkippedWifi:      return "skipped-wifi";
        case FetchResult::SkippedBootQuiet: return "skipped-boot-quiet";
        case FetchResult::SkippedRssi:      return "skipped-rssi";
        case FetchResult::SkippedHeap:      return "skipped-heap";
        case FetchResult::SkippedLock:      return "skipped-lock";
        case FetchResult::HttpBeginFailed:  return "begin-failed";
        case FetchResult::HttpStatusBad:    return "http-status-bad";
        case FetchResult::ParseFailed:      return "parse-failed";
    }
    return "?";
}

bool resultIsOk(FetchResult r) { return r == FetchResult::Ok; }

// ─── ExclusiveHttps ───────────────────────────────────────────────────────

ExclusiveHttps::ExclusiveHttps(uint32_t timeoutMs) : held(false) {
    if (!httpsMutex) return;   // net_resource::setup() not called yet
    held = (xSemaphoreTake(httpsMutex, pdMS_TO_TICKS(timeoutMs)) == pdTRUE);
}

ExclusiveHttps::~ExclusiveHttps() {
    if (held && httpsMutex) xSemaphoreGive(httpsMutex);
}

void setup() {
    if (!httpsMutex) httpsMutex = xSemaphoreCreateMutex();
}

// ─── fetchStream ──────────────────────────────────────────────────────────

FetchResult fetchStream(const FetchOpts &opts, const String &path,
                        StreamParser parser) {
    FetchResult gate = runGates(opts);
    if (gate != FetchResult::Ok) return gate;

    ExclusiveHttps lock;
    if (!lock.ok()) {
        EVT_W("%s · skipping → HTTPS lock held >60s by another module",
              opts.moduleName);
        return FetchResult::SkippedLock;
    }

    // Phase marker for the heap watcher — see src/diag/heap_watch.h.
    // moduleName is a string literal at every call site, so storing
    // the raw pointer is safe (the watcher doesn't copy).
    heapWatch::Phase _hp(opts.moduleName);
    OptionalBlePause _blePause(opts.pauseBle);

    uint32_t t0 = millis();
    EVT_I("%s · begin → %s (heap free=%u largest=%u)",
          opts.moduleName, opts.host,
          (unsigned)ESP.getFreeHeap(), (unsigned)ESP.getMaxAllocHeap());

    String url = buildUrl(opts.host, path);
    FetchResult result = FetchResult::HttpBeginFailed;
    int lastCode = 0;

    for (int attempt = 1; attempt <= opts.maxAttempts; ++attempt) {
        WiFiClientSecure client;
        security::applyCaBundle(client);
        client.setHandshakeTimeout(opts.handshakeTimeoutSec);
        client.setTimeout(opts.connectTimeoutMs);

        HTTPClient https;
        https.setConnectTimeout(opts.connectTimeoutMs);
        https.setTimeout(opts.bodyTimeoutMs);
        https.setUserAgent(opts.userAgent);

        if (!https.begin(client, url)) {
            EVT_I("%s · attempt %d https.begin failed", opts.moduleName, attempt);
            result = FetchResult::HttpBeginFailed;
            if (attempt < opts.maxAttempts) delay(500 * attempt);
            continue;
        }
        if (opts.authHeader) https.addHeader("Authorization", opts.authHeader);
        https.addHeader("Accept", "application/json");

        int code = https.GET();
        lastCode = code;
        bool parsed = false;
        if (code == 200) {
            uint32_t deadline = millis() + opts.bodyTimeoutMs;
            parsed = parser(https.getStream(), deadline);
        }
        https.end();

        if (parsed) {
            result = FetchResult::Ok;
            break;
        }
        result = (code == 200) ? FetchResult::ParseFailed
                               : FetchResult::HttpStatusBad;
        EVT_I("%s · attempt %d code=%d parsed=%d heap=%u largest=%u",
              opts.moduleName, attempt, code, (int)parsed,
              (unsigned)ESP.getFreeHeap(), (unsigned)ESP.getMaxAllocHeap());
        if (attempt < opts.maxAttempts) delay(500 * attempt);
    }

    uint32_t dur = millis() - t0;
    if (dur >= 2000 && result != FetchResult::Ok) {
        EVT_W("%s · GET %s %lu ms code=%d result=%s (slow)",
              opts.moduleName, opts.host, (unsigned long)dur,
              lastCode, resultString(result));
    } else {
        EVT_I("%s · GET %s %lu ms code=%d result=%s",
              opts.moduleName, opts.host, (unsigned long)dur,
              lastCode, resultString(result));
    }
    return result;
}

// ─── fetchString ──────────────────────────────────────────────────────────

FetchResult fetchString(const FetchOpts &opts, const String &path,
                        String &outBody, int *httpCodeOut) {
    outBody = "";
    if (httpCodeOut) *httpCodeOut = 0;

    FetchResult gate = runGates(opts);
    if (gate != FetchResult::Ok) return gate;

    ExclusiveHttps lock;
    if (!lock.ok()) {
        EVT_W("%s · skipping → HTTPS lock held >60s by another module",
              opts.moduleName);
        return FetchResult::SkippedLock;
    }

    heapWatch::Phase _hp(opts.moduleName);   // attribution for heap dips
    OptionalBlePause _blePause(opts.pauseBle);

    uint32_t t0 = millis();
    EVT_I("%s · begin → %s (heap free=%u largest=%u)",
          opts.moduleName, opts.host,
          (unsigned)ESP.getFreeHeap(), (unsigned)ESP.getMaxAllocHeap());

    String url = buildUrl(opts.host, path);
    FetchResult result = FetchResult::HttpBeginFailed;
    int lastCode = 0;

    for (int attempt = 1; attempt <= opts.maxAttempts; ++attempt) {
        WiFiClientSecure client;
        security::applyCaBundle(client);
        client.setHandshakeTimeout(opts.handshakeTimeoutSec);
        client.setTimeout(opts.connectTimeoutMs);

        HTTPClient https;
        https.setConnectTimeout(opts.connectTimeoutMs);
        https.setTimeout(opts.bodyTimeoutMs);
        https.setUserAgent(opts.userAgent);

        if (!https.begin(client, url)) {
            EVT_I("%s · attempt %d https.begin failed", opts.moduleName, attempt);
            result = FetchResult::HttpBeginFailed;
            if (attempt < opts.maxAttempts) delay(500 * attempt);
            continue;
        }
        if (opts.authHeader) https.addHeader("Authorization", opts.authHeader);
        https.addHeader("Accept", "application/json");

        int code = https.GET();
        lastCode = code;
        if (httpCodeOut) *httpCodeOut = code;
        if (code == 200) {
            outBody = https.getString();
        }
        https.end();

        if (code == 200 && outBody.length() > 0) {
            result = FetchResult::Ok;
            break;
        }
        result = (code == 200) ? FetchResult::ParseFailed
                               : FetchResult::HttpStatusBad;
        outBody = "";
        EVT_I("%s · attempt %d code=%d body=%u heap=%u largest=%u",
              opts.moduleName, attempt, code, (unsigned)outBody.length(),
              (unsigned)ESP.getFreeHeap(), (unsigned)ESP.getMaxAllocHeap());
        if (attempt < opts.maxAttempts) delay(500 * attempt);
    }

    uint32_t dur = millis() - t0;
    if (dur >= 2000 && result != FetchResult::Ok) {
        EVT_W("%s · GET %s %lu ms code=%d result=%s (slow)",
              opts.moduleName, opts.host, (unsigned long)dur,
              lastCode, resultString(result));
    } else {
        EVT_I("%s · GET %s %lu ms code=%d result=%s body=%u",
              opts.moduleName, opts.host, (unsigned long)dur,
              lastCode, resultString(result), (unsigned)outBody.length());
    }
    return result;
}

}   // namespace net_resource
