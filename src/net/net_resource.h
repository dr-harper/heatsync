#ifndef HEATSYNC_NET_RESOURCE_H
#define HEATSYNC_NET_RESOURCE_H

#include <Arduino.h>
#include <Stream.h>
#include <stdint.h>

// Shared HTTPS resource for all network-touching modules
// (carbon, weather, octopus, octopus_agile, updater).
//
// Why this exists: each module historically hand-rolled its own
// httpsGet() — same WiFi-status check, same RSSI gate, same heap
// gate, same retry loop, same BleScanPause RAII. That's ~80 lines
// of boilerplate × 5 modules = a maintenance liability. Worse, each
// module ran on its own FreeRTOS task with NO cross-task coordination,
// so two HTTPS calls could (and statistically did, ~once a day)
// allocate concurrently — each demanding ~70 KB of mbedTLS heap.
// Combined demand exceeds the budget; one or both fail.
//
// This module centralises:
//
//   1. The pre-flight gates (WiFi, boot quiet, RSSI, largest heap block)
//   2. The TLS client + HTTPClient setup
//   3. The 3-attempt retry loop
//   4. BLE pause via RAII for the duration of the fetch
//   5. **A single FreeRTOS mutex** so only one HTTPS call holds the
//      heap budget at any moment. Other callers block waiting (worker
//      tasks happy to sleep; main loop never calls these directly).
//
// Two entry points:
//
//   fetchStream() — caller provides a parser that consumes the response
//                   stream chunk-by-chunk. Used by carbon (30-50 KB JSON
//                   body) — never holds the whole body in heap.
//
//   fetchString() — for small bodies (~10 KB max). Caller parses the
//                   returned String themselves. Used by weather, octopus,
//                   octopus_agile (currently), updater manifest poll.
//
// Plus ExclusiveHttps as a RAII guard for modules with bespoke fetch
// loops that can't easily fit fetchStream/fetchString (e.g. updater's
// binary install streaming directly to Update.write()).

namespace net_resource {

enum class FetchResult : uint8_t {
    Ok,
    SkippedWifi,         // WiFi not connected
    SkippedBootQuiet,    // still in boot stabilisation window
    SkippedRssi,         // signal too weak for reliable TLS
    SkippedHeap,         // largest contig block below threshold
    SkippedLock,         // another HTTPS call held the mutex past timeout
    HttpBeginFailed,     // https.begin() returned false on every attempt
    HttpStatusBad,       // GET returned non-200 on every attempt
    ParseFailed,         // GET returned 200 but parser returned false
};

const char *resultString(FetchResult r);
bool        resultIsOk(FetchResult r);

struct FetchOpts {
    // Required: short tag for log lines, e.g. "carbon", "weather".
    const char *moduleName;
    // Required: hostname (no scheme).
    const char *host;

    // Optional: full Authorization header value (e.g. "Basic abc==").
    // Pass nullptr to skip; the module will still send Accept.
    const char *authHeader = nullptr;

    // Optional: User-Agent string.
    const char *userAgent  = "HeatSync/1.0";

    // mbedTLS handshake timeout in seconds (WiFiClientSecure expects s).
    uint32_t    handshakeTimeoutSec = 12;
    // HTTPClient connect timeout in milliseconds.
    uint32_t    connectTimeoutMs    = 8000;
    // HTTPClient body/idle timeout in milliseconds. Also doubles as
    // the per-attempt stream parser deadline.
    uint32_t    bodyTimeoutMs       = 10000;

    // Up to N attempts before giving up (1 = no retries).
    int         maxAttempts         = 3;

    // Pre-flight gates. Pass 0 to skip.
    uint32_t    bootQuietMs         = 60 * 1000;
    int         minRssi             = -85;
    uint32_t    minLargestBlock     = 35 * 1024;

    // Pause the BLE scanner via RAII for the duration of the fetch.
    bool        pauseBle            = true;
};

// Streaming fetch: parser is invoked with the HTTPClient's response
// Stream while the connection is open. Parser should return true to
// indicate success; false triggers a retry (up to maxAttempts).
//
// `deadlineMs` is millis()-based; parser should bail out if it's
// exceeded (already-typical guard pattern in our parsers).
typedef bool (*StreamParser)(Stream &stream, uint32_t deadlineMs);
FetchResult fetchStream(const FetchOpts &opts, const String &path,
                        StreamParser parser);

// Buffered fetch: response body returned via outBody. Caller owns
// outBody's lifetime; it's cleared before each attempt and populated
// on the successful attempt. For >10 KB bodies prefer fetchStream.
//
// `httpCodeOut`, if non-null, receives the HTTPClient status code
// of the last attempt — lets callers dispatch on 401/403/404 etc.
// without inferring from FetchResult alone. Set even on failure
// (e.g. 502, or 0 on connect failure).
FetchResult fetchString(const FetchOpts &opts, const String &path,
                        String &outBody, int *httpCodeOut = nullptr);

// RAII guard exposing the underlying HTTPS mutex. For modules that
// need to run their own fetch logic (e.g. updater install streaming
// the binary directly to Update.write()) but still must not race
// other HTTPS callers.
struct ExclusiveHttps {
    bool held;
    explicit ExclusiveHttps(uint32_t timeoutMs = 60000);
    ~ExclusiveHttps();
    bool ok() const { return held; }

    // Non-copyable, non-movable — RAII guard semantics.
    ExclusiveHttps(const ExclusiveHttps &)            = delete;
    ExclusiveHttps &operator=(const ExclusiveHttps &) = delete;
};

// Call once from setup() before any HTTPS work. Creates the mutex.
void setup();

}   // namespace net_resource

#endif   // HEATSYNC_NET_RESOURCE_H
