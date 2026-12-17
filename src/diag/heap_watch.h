#ifndef DIAG_HEAP_WATCH_H
#define DIAG_HEAP_WATCH_H

#include <Arduino.h>

// Heap-pressure observability. The first /api/diagnose snapshot after
// the wave-1 stability work showed `heapMinFree=96 bytes` in a 65 min
// uptime — the device came that close to OOM during real operation.
// The defensive gates in net_resource.cpp are working (they refuse a
// fetch when `getMaxAllocHeap()` is too low) but we have no idea
// WHICH allocation tipped us towards zero in the unguarded moment.
//
// This module fills that gap. Two surfaces:
//
// 1. Sample loop. stackWatch-style: called from loop(), internally
//    rate-limited to every 500 ms. Tracks the lowest `getFreeHeap()`
//    value we've directly observed (NOT esp_get_minimum_free_heap_size,
//    which is monotonic across the whole boot — useless for episode
//    detection). When a new minimum is hit, captures the current
//    "phase" (see below) + worker queue depth + RSSI + largest
//    contiguous block. Emits EVT_W once per boot when the lowest seen
//    crosses LOW_HEAP_THRESHOLD.
//
// 2. Phase markers. RAII guards that callers push onto a small stack
//    so the watcher knows what was active when the heap dipped:
//
//        void weather::fetchForecast() {
//            heapWatch::Phase _p("net::fetch:weather");
//            // ... TLS handshake + GET ...
//        }
//
//    Phases nest naturally; the top of the stack is the "innermost
//    activity". The watcher captures that name (a `const char *`,
//    no copy — callers MUST use string literals or otherwise-
//    static-lifetime strings).
//
// Phases we instrument (initial pass):
//   - "net::fetch:<module>"  in net_resource::fetchStream/fetchString
//   - "updater::install"     in updater::downloadAndFlash
//   - "mqtt::burst-publish"  in loop()'s 30s republish block
//   - "loopWebServer"        wraps the WebServer tick cascade
//
// Once production data shows which phase coincides with the heap
// minimum, we know where to focus the actual fix.

namespace heapWatch {

constexpr uint32_t LOW_HEAP_FREE_THRESHOLD = 16 * 1024;  // emit EVT_W below
constexpr uint32_t SAMPLE_PERIOD_MS         = 500;

// Load the all-time worst dip from NVS (call once at boot before
// init). Emits a one-line boot log "heap · worst-ever … at phase …
// uptime …s" so we can spot long-uptime regressions across reboots
// without needing a poll script running.
void loadAllTimeFromNvs();

// Save the current session's worst dip to NVS if it beats the all-
// time record. Called periodically from tick(); fast no-op when
// nothing has changed.
void persistAllTimeIfBetter();

// Wipe the all-time record from NVS + the in-memory cache. Used when
// the historical worst-ever is known to be from an ancient firmware
// (e.g. before a specific fix) and blocks fresh baselines from
// forming. Exposed via POST /api/heap/reset-all-time; owner-authed.
void resetAllTime();

// Tick. Call once per loop iteration; self rate-limits.
void tick();

// Snapshot for /api/diagnose. Appends:
//   "heapWatch":{"lowestFree":N,"lowestLargest":N,"phaseAtLowest":"...",
//                "queueAtLowest":N,"uptimeAtLowest":N,
//                "currentPhase":"..."}
size_t appendJson(char *buf, size_t bufSize);

// RAII phase marker. Construct at the start of a heap-hungry region;
// the watcher records this name if the heap dips while the marker is
// in scope. `name` MUST point to a string literal / static-lifetime
// string — the watcher stores the raw pointer, doesn't copy.
struct Phase {
    explicit Phase(const char *name);
    ~Phase();
private:
    bool pushed;
};

// Top of phase stack, or "(idle)" if empty. Mostly for tests.
const char *currentPhase();

// True once the EVT_W "heap · LOW" has been emitted this boot. Used
// by the display state machine to render the amber heap-warning
// pixel in the corner of every page (ADR-009 status pixels).
bool isLowHeapWarned();

}   // namespace heapWatch

#endif // DIAG_HEAP_WATCH_H
