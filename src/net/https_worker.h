#ifndef HTTPS_WORKER_H
#define HTTPS_WORKER_H

#include <Arduino.h>

// Shared HTTPS worker — one FreeRTOS task that runs all the project's
// blocking TLS calls (updater manifest check, OTA install, carbon
// intensity, weather forecast). Replaces three module-private tasks
// (updater/carbon/weather) that were architecturally redundant: they
// already serialised on the `net_resource` mutex, so we were paying
// three task stack budgets to do work that ran one-at-a-time anyway.
//
// Saving: ~14 KB internal SRAM (carbon's 8 KB + weather's 6 KB stacks
// + ~1 KB combined TCB overhead). Stack stays at 12 KB to cover the
// OTA-install deepest call chain (mbedTLS + Update.write + SHA-256
// + esp_https_ota internals).
//
// Coalescing: enqueue is idempotent per kind. A second WeatherFetch
// enqueue while the first is still pending in the queue is a no-op,
// preserving the "burst of forceRefresh() calls = one fetch" semantic
// that the per-task xTaskNotifyGive pattern gave us for free.
//
// See docs/architecture/ADR-001-heap-budget-and-https.md for the
// load-bearing-defensive-gates context this refactor is preserving —
// each module's own gates still run inside their handler functions.

enum class HttpsJobKind : uint8_t {
    UpdaterCheck   = 0,
    UpdaterInstall = 1,
    CarbonFetch    = 2,
    WeatherFetch   = 3,
    _Count         = 4,   // sentinel, used to size the pending bitset
};

// Create the job queue + spawn the worker task. Call once from setup()
// BEFORE the per-module setupX() calls (so any tick that fires
// immediately on first call after setup has a worker to enqueue into).
void httpsWorkerSetup();

// Enqueue a job. Idempotent per kind: if a job of the same kind is
// already pending (queued, or currently executing) the call is a no-op
// and returns false. Safe to call from any task / ISR-deferred context
// running on Core 1 (main loop) — uses xQueueSend with zero timeout,
// will not block.
//
// Returns true if a new job was enqueued, false if it was coalesced.
bool httpsWorkerEnqueue(HttpsJobKind kind);

// True if a job of this kind is currently queued OR executing. Used
// by the updater's auto-install gate to avoid stacking work on top
// of an already-pending manifest check. Cheap (single atomic byte
// read), safe to call from any task.
bool httpsWorkerIsPending(HttpsJobKind kind);

// Diagnostic: how many jobs are currently waiting in the queue (not
// including the one being executed). Used by the boot log + the /api
// surface to show heap+task state.
uint8_t httpsWorkerQueueDepth();

// Module handlers — defined in the respective modules' .cpp files
// (updater.cpp, carbon.cpp, weather.cpp). The worker task calls these
// based on the job kind. Each handler is responsible for its own
// heap / wifi-state / config-readiness defensive gates; the worker
// just dispatches.
void updaterHandleCheckJob();
void updaterHandleInstallJob();
void carbonHandleFetchJob();
void weatherHandleFetchJob();

#endif // HTTPS_WORKER_H
