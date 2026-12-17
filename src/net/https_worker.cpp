#include "https_worker.h"

#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <freertos/queue.h>

#include "src/hw/event_log.h"
#include "src/diag/watchdog.h"

namespace {

// Queue depth = number of distinct job kinds. With idempotent enqueue
// the queue can never hold duplicates, so {_Count} slots is exactly
// the worst case (one pending of each kind). Each slot is 1 byte
// (just the enum), so the whole queue is 4 bytes of static RAM.
constexpr uint8_t QUEUE_DEPTH = (uint8_t)HttpsJobKind::_Count;

// 12 KB stack — sized for the OTA install path (the deepest call
// chain through mbedTLS + Update.write + SHA-256). Carbon and weather
// only need ~8 KB and ~6 KB respectively, but the worker runs them
// on the same stack so we have to plan for the worst case. Net cost
// is still 14 KB less than running three tasks at 12+8+6.
constexpr uint32_t WORKER_STACK_BYTES = 12 * 1024;

// Pinned to Core 0 (same as the previous per-module tasks) so the
// blocking TLS work runs alongside the WiFi/lwIP tasks instead of
// fighting the main loop on Core 1.
constexpr BaseType_t WORKER_CORE = 0;
constexpr UBaseType_t WORKER_PRIO = 1;

QueueHandle_t  workerQueue   = nullptr;
TaskHandle_t   workerHandle  = nullptr;

// Per-kind pending flags — set on enqueue, cleared once the worker
// has dequeued and is about to execute. Using a small bitset rather
// than a bool array because (a) it's 1 byte vs 4 bytes and (b) we get
// atomic set-and-test from GCC built-ins. The 4-job ceiling means
// "atomic" here is really just "single 8-bit volatile write" which
// the S3 guarantees natively, but the built-ins document the intent.
volatile uint8_t pendingBits = 0;

inline bool tryMarkPending(HttpsJobKind k) {
    const uint8_t bit = (uint8_t)(1u << (uint8_t)k);
    // Read current, OR in the new bit, store. If the bit was already
    // set we coalesce (return false).
    uint8_t expected = __atomic_load_n(&pendingBits, __ATOMIC_ACQUIRE);
    while (true) {
        if (expected & bit) return false;
        uint8_t desired = expected | bit;
        if (__atomic_compare_exchange_n(&pendingBits, &expected, desired,
                                        true,
                                        __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
            return true;
        }
        // expected was updated by the failed CAS — loop and retry.
    }
}

inline void clearPending(HttpsJobKind k) {
    const uint8_t bit = (uint8_t)(1u << (uint8_t)k);
    __atomic_and_fetch(&pendingBits, (uint8_t)~bit, __ATOMIC_RELEASE);
}

void dispatch(HttpsJobKind kind) {
    switch (kind) {
        case HttpsJobKind::UpdaterCheck:   updaterHandleCheckJob();   break;
        case HttpsJobKind::UpdaterInstall: updaterHandleInstallJob(); break;
        case HttpsJobKind::CarbonFetch:    carbonHandleFetchJob();    break;
        case HttpsJobKind::WeatherFetch:   weatherHandleFetchJob();   break;
        case HttpsJobKind::_Count:                                    break; // unreachable
    }
}

void workerTaskFn(void *) {
    HttpsJobKind job;
    for (;;) {
        // Block indefinitely waiting for the next job. xQueueReceive
        // with portMAX_DELAY is the FreeRTOS-canonical idle pattern —
        // the task consumes zero CPU between jobs.
        if (xQueueReceive(workerQueue, &job, portMAX_DELAY) != pdTRUE) {
            continue;   // spurious wake (shouldn't happen with portMAX_DELAY)
        }
        // Clear the pending bit BEFORE dispatching so that a new
        // enqueue during execution can succeed and be picked up on
        // the next iteration. This matches the coalescing semantic
        // we had with xTaskNotifyGive's clear-on-exit behaviour:
        // notifications arriving during the handler are honoured.
        clearPending(job);
        // Enrol with the task watchdog ONLY during dispatch — the
        // queue-wait sleeps the task forever between jobs, and an
        // always-enrolled task would trip the WDT every 30s of idle.
        // The RAII scope unenrols on every code path out of dispatch().
        // Long-running jobs (OTA install in particular) must call
        // watchdog::pet() inside their inner loops; without that, the
        // 30-60s firmware download would trip on its own. See
        // updater.cpp downloadAndFlash() for the pet point.
        WatchdogPetScope _wdt;
        dispatch(job);
    }
}

}   // namespace

void httpsWorkerSetup() {
    if (workerQueue || workerHandle) return;   // idempotent
    workerQueue = xQueueCreate(QUEUE_DEPTH, sizeof(HttpsJobKind));
    if (!workerQueue) {
        EVT_E("https-worker · queue create failed");
        return;
    }
    BaseType_t ok = xTaskCreatePinnedToCore(
        workerTaskFn, "https-worker",
        WORKER_STACK_BYTES, nullptr, WORKER_PRIO,
        &workerHandle, WORKER_CORE);
    if (ok != pdPASS) {
        EVT_E("https-worker · task spawn failed");
        vQueueDelete(workerQueue);
        workerQueue = nullptr;
        workerHandle = nullptr;
        return;
    }
    EVT_I("https-worker · started (stack=%u core=%d prio=%u)",
          (unsigned)WORKER_STACK_BYTES, (int)WORKER_CORE,
          (unsigned)WORKER_PRIO);
}

bool httpsWorkerEnqueue(HttpsJobKind kind) {
    if (!workerQueue) return false;
    if (!tryMarkPending(kind)) return false;   // already queued or running
    if (xQueueSend(workerQueue, &kind, 0) != pdTRUE) {
        // Queue full — undo the pending bit so a later retry can
        // get through. Shouldn't happen with QUEUE_DEPTH == _Count
        // and idempotent enqueue, but defend in depth.
        clearPending(kind);
        return false;
    }
    return true;
}

bool httpsWorkerIsPending(HttpsJobKind kind) {
    const uint8_t bit = (uint8_t)(1u << (uint8_t)kind);
    return (__atomic_load_n(&pendingBits, __ATOMIC_ACQUIRE) & bit) != 0;
}

uint8_t httpsWorkerQueueDepth() {
    if (!workerQueue) return 0;
    return (uint8_t)uxQueueMessagesWaiting(workerQueue);
}
