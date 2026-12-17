#include "src/diag/heap_watch.h"
#include "src/hw/event_log.h"
#include "src/net/https_worker.h"
#include "src/build/version.h"        // FW_VERSION

#include <WiFi.h>
#include <Preferences.h>
#include <esp_heap_caps.h>

namespace heapWatch {

namespace {

constexpr uint8_t PHASE_STACK_MAX = 8;

const char *s_phaseStack[PHASE_STACK_MAX];
uint8_t     s_phaseDepth     = 0;

uint32_t    s_lastSampleMs    = 0;
uint32_t    s_lowestFreeSeen  = UINT32_MAX;
uint32_t    s_lowestLargest   = 0;
const char *s_phaseAtLowest   = "(none)";
uint8_t     s_queueAtLowest   = 0;
uint32_t    s_uptimeAtLowest  = 0;
bool        s_lowHeapWarned   = false;

// All-time-worst tracking. Persisted to NVS namespace "heap" so the
// record survives reboot — without this, the wave-2 catastrophic
// 96-byte observation would have been lost after the first reboot.
// We keep the values cached in RAM and only write NVS when the
// current session beats the record (the boot snapshot logger reads
// them once at startup).
constexpr const char *NVS_NAMESPACE     = "heap";
constexpr const char *NVS_KEY_FREE      = "atLow";
constexpr const char *NVS_KEY_PHASE     = "atPhase";
constexpr const char *NVS_KEY_UPTIME    = "atUptime";
constexpr const char *NVS_KEY_FW        = "atFw";

uint32_t s_allTimeLowestFree   = UINT32_MAX;
uint32_t s_allTimeUptimeAtLow  = 0;
char     s_allTimePhase[32]    = "(none)";
char     s_allTimeFw[24]       = "(unknown)";
uint32_t s_allTimePersistMs    = 0;        // last save timestamp, rate limit

const char *peekPhase() {
    return s_phaseDepth > 0 ? s_phaseStack[s_phaseDepth - 1] : "(idle)";
}

}   // namespace

// FIX 2026-06-11: getMaxAllocHeap walks the entire heap inside a
// critical section. With multiple Phases per loop iteration, that
// runs many times per second, holding multi_heap_internal_lock
// for milliseconds at a time. UART RX ISR that fires while we hold
// that lock spinlocks forever trying to enter its critical section
// — IWDT on Core 1. Throttle so getMaxAllocHeap fires at most every
// 1 s. Boundary sampling still works via fast getFreeHeap (no walk).
void recordSample() {
    const uint32_t freeNow = (uint32_t)ESP.getFreeHeap();
    static uint32_t s_lastLargestCheckMs = 0;
    static uint32_t s_lastLargest = 0;
    const uint32_t now_ms = millis();
    uint32_t largest;
    if (s_lastLargestCheckMs == 0 || now_ms - s_lastLargestCheckMs > 1000) {
        s_lastLargestCheckMs = now_ms;
        s_lastLargest = (uint32_t)ESP.getMaxAllocHeap();
    }
    largest = s_lastLargest;

    if (freeNow < s_lowestFreeSeen) {
        s_lowestFreeSeen = freeNow;
        s_lowestLargest  = largest;
        s_phaseAtLowest  = peekPhase();
        s_queueAtLowest  = httpsWorkerQueueDepth();
        s_uptimeAtLowest = millis();

        // Below threshold: emit a warning every time the low drops by
        // at least 1 KB so we trail down to the crash phase. Without
        // this, the latch means only the FIRST dip below 16 KB is
        // logged, hiding which sub-tick eats the last few KB before
        // a TWDT or stack overflow.
        if (freeNow < LOW_HEAP_FREE_THRESHOLD) {
            static uint32_t s_lastWarnedFree = UINT32_MAX;
            if (s_lastWarnedFree == UINT32_MAX ||
                s_lastWarnedFree - freeNow >= 1024) {
                s_lastWarnedFree = freeNow;
                EVT_W("heap · LOW free=%u largest=%u phase=%s qDepth=%u rssi=%d",
                      (unsigned)freeNow, (unsigned)largest,
                      s_phaseAtLowest, (unsigned)s_queueAtLowest,
                      (int)WiFi.RSSI());
            }
            s_lowHeapWarned = true;
        }
    }
}

void tick() {
    const uint32_t now = millis();
    // Periodic per-cap heap snapshot to the event log + serial so we can
    // see internal-vs-PSRAM utilization without needing HTTP to be live.
    // Every 60 s — cheap (~10 μs of heap walk) and the log volume is one
    // line per minute.
    static uint32_t s_lastCapsLogMs = 0;
    if (s_lastCapsLogMs == 0 || now - s_lastCapsLogMs > 60UL * 1000UL) {
        s_lastCapsLogMs = now;
        EVT_I("heap-caps · INT free=%u lrg=%u tot=%u · DMA free=%u lrg=%u · "
              "PSRAM free=%u lrg=%u tot=%u",
              (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
              (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL),
              (unsigned)heap_caps_get_total_size(MALLOC_CAP_INTERNAL),
              (unsigned)heap_caps_get_free_size(MALLOC_CAP_DMA),
              (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_DMA),
              (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
              (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM),
              (unsigned)heap_caps_get_total_size(MALLOC_CAP_SPIRAM));
    }
    if (s_lastSampleMs != 0 && (now - s_lastSampleMs) < SAMPLE_PERIOD_MS) return;
    s_lastSampleMs = now;
    // We track our OWN lowest-seen rather than esp_get_minimum_free_heap_size
    // because the IDF's value is monotonic across the entire boot — useless
    // for episode detection once we've hit a low. Sampling on phase
    // boundaries (see Phase ctor/dtor) catches the sub-500 ms dips.
    recordSample();
    persistAllTimeIfBetter();
}

void loadAllTimeFromNvs() {
    Preferences p;
    if (!p.begin(NVS_NAMESPACE, true)) {
        // Namespace doesn't exist yet — first boot with heap_watch.
        // Leave the sentinels in place; first persist will create it.
        return;
    }
    s_allTimeLowestFree  = p.getUInt(NVS_KEY_FREE,   UINT32_MAX);
    s_allTimeUptimeAtLow = p.getUInt(NVS_KEY_UPTIME, 0);
    p.getString(NVS_KEY_PHASE, s_allTimePhase, sizeof(s_allTimePhase));
    p.getString(NVS_KEY_FW,    s_allTimeFw,    sizeof(s_allTimeFw));
    p.end();

    // Boot-log the record so it shows up in the event ring + serial.
    // This is the long-uptime-regression early warning — if some new
    // firmware drops the worst-ever, the next boot's log shows it.
    if (s_allTimeLowestFree != UINT32_MAX) {
        EVT_I("heap · worst-ever free=%u at phase=%s uptime=%us fw=%s",
              (unsigned)s_allTimeLowestFree,
              s_allTimePhase,
              (unsigned)(s_allTimeUptimeAtLow / 1000),
              s_allTimeFw);
    }
}

void persistAllTimeIfBetter() {
    // Only persist if the current session's lowest beats the record.
    // Rate-limit NVS writes to once per 30 s so we don't burn flash
    // if a deep dip repeats rapidly.
    if (s_lowestFreeSeen >= s_allTimeLowestFree) return;
    const uint32_t now = millis();
    if (s_allTimePersistMs != 0 && (now - s_allTimePersistMs) < 30000) return;

    Preferences p;
    if (!p.begin(NVS_NAMESPACE, false)) return;
    p.putUInt  (NVS_KEY_FREE,   s_lowestFreeSeen);
    p.putUInt  (NVS_KEY_UPTIME, s_uptimeAtLowest);
    p.putString(NVS_KEY_PHASE,  s_phaseAtLowest);
    p.putString(NVS_KEY_FW,     FW_VERSION);
    p.end();

    // Update RAM cache so subsequent persistAllTimeIfBetter calls
    // compare against the new record, not the stale value.
    s_allTimeLowestFree  = s_lowestFreeSeen;
    s_allTimeUptimeAtLow = s_uptimeAtLowest;
    strncpy(s_allTimePhase, s_phaseAtLowest, sizeof(s_allTimePhase) - 1);
    s_allTimePhase[sizeof(s_allTimePhase) - 1] = '\0';
    strncpy(s_allTimeFw, FW_VERSION, sizeof(s_allTimeFw) - 1);
    s_allTimeFw[sizeof(s_allTimeFw) - 1] = '\0';
    s_allTimePersistMs = now;

    EVT_W("heap · new all-time low free=%u phase=%s uptime=%us — persisted",
          (unsigned)s_lowestFreeSeen,
          s_phaseAtLowest,
          (unsigned)(s_uptimeAtLowest / 1000));
}

void resetAllTime() {
    // Wipe NVS.
    Preferences p;
    if (p.begin(NVS_NAMESPACE, false)) {
        p.remove(NVS_KEY_FREE);
        p.remove(NVS_KEY_UPTIME);
        p.remove(NVS_KEY_PHASE);
        p.remove(NVS_KEY_FW);
        p.end();
    }
    // Wipe RAM cache so subsequent persist calls start from scratch.
    s_allTimeLowestFree  = UINT32_MAX;
    s_allTimeUptimeAtLow = 0;
    strcpy(s_allTimePhase, "(none)");
    strcpy(s_allTimeFw, "(unknown)");
    s_allTimePersistMs   = 0;
    EVT_W("heap · all-time record cleared");
}

size_t appendJson(char *buf, size_t bufSize) {
    if (bufSize == 0 || !buf) return 0;
    const bool sampled  = (s_lowestFreeSeen != UINT32_MAX);
    const bool allTimed = (s_allTimeLowestFree != UINT32_MAX);
    // Per-cap heap snapshots. 2026-06-14: added internal-vs-PSRAM split
    // so we can see at a glance whether internal SRAM is the constraint
    // (was before lowering SPIRAM_MALLOC_ALWAYSINTERNAL). DMA cap shows
    // whether DMA-suitable buffers are getting squeezed (common cause
    // of WiFi RX failures).
    const unsigned intFree = (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
    const unsigned intLrg  = (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL);
    const unsigned intTot  = (unsigned)heap_caps_get_total_size(MALLOC_CAP_INTERNAL);
    const unsigned dmaFree = (unsigned)heap_caps_get_free_size(MALLOC_CAP_DMA);
    const unsigned dmaLrg  = (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_DMA);
    const unsigned psFree  = (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
    const unsigned psLrg   = (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM);
    const unsigned psTot   = (unsigned)heap_caps_get_total_size(MALLOC_CAP_SPIRAM);
    int n = snprintf(buf, bufSize,
        "{\"lowestFree\":%u,\"lowestLargest\":%u,"
        "\"phaseAtLowest\":\"%s\",\"queueAtLowest\":%u,"
        "\"uptimeAtLowest\":%u,\"currentPhase\":\"%s\","
        "\"threshold\":%u,\"warned\":%s,"
        "\"caps\":{\"internal\":{\"free\":%u,\"largest\":%u,\"total\":%u},"
                  "\"dma\":{\"free\":%u,\"largest\":%u},"
                  "\"psram\":{\"free\":%u,\"largest\":%u,\"total\":%u}},"
        "\"allTime\":{\"lowestFree\":%u,\"phase\":\"%s\","
        "\"uptimeSec\":%u,\"fw\":\"%s\"}}",
        (unsigned)(sampled ? s_lowestFreeSeen : 0),
        (unsigned)s_lowestLargest,
        s_phaseAtLowest,
        (unsigned)s_queueAtLowest,
        (unsigned)s_uptimeAtLowest,
        peekPhase(),
        (unsigned)LOW_HEAP_FREE_THRESHOLD,
        s_lowHeapWarned ? "true" : "false",
        intFree, intLrg, intTot,
        dmaFree, dmaLrg,
        psFree, psLrg, psTot,
        (unsigned)(allTimed ? s_allTimeLowestFree : 0),
        s_allTimePhase,
        (unsigned)(s_allTimeUptimeAtLow / 1000),
        s_allTimeFw);
    return (n < 0 || (size_t)n >= bufSize) ? 0 : (size_t)n;
}

const char *currentPhase() { return peekPhase(); }

bool isLowHeapWarned() { return s_lowHeapWarned; }

Phase::Phase(const char *name) : pushed(false) {
    if (s_phaseDepth < PHASE_STACK_MAX) {
        s_phaseStack[s_phaseDepth++] = name;
        pushed = true;
        // Sample on entry — if the previous code path already pushed
        // free heap low, attribute it to whatever was running BEFORE
        // this phase. Cheap.
        recordSample();
    }
    // Silent drop on stack overflow — phases are debugging telemetry,
    // not load-bearing. Better to lose attribution than to corrupt
    // someone else's frame.
}

Phase::~Phase() {
    if (pushed) {
        // Sample on exit — this catches the dip caused BY this phase,
        // regardless of how fast the underlying allocation/free
        // happens. With the 500 ms tick we were missing transient
        // bursts entirely; this boundary sampling closes the gap.
        recordSample();
        if (s_phaseDepth > 0) s_phaseDepth--;
    }
}

}   // namespace heapWatch
