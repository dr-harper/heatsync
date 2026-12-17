#include "src/diag/watchdog.h"
#include "src/hw/event_log.h"

#include <esp_task_wdt.h>

namespace {

constexpr uint32_t TWDT_TIMEOUT_SEC = 30;

bool s_initialised = false;

}   // namespace

void watchdogSetup() {
    if (s_initialised) return;

    // Arduino-ESP32 3.x ships with the TWDT pre-initialised covering
    // the idle task only. Re-initialising would error out — use
    // esp_task_wdt_reconfigure() so we update the timeout cleanly.
    esp_task_wdt_config_t cfg = {
        .timeout_ms     = TWDT_TIMEOUT_SEC * 1000,
        .idle_core_mask = (1 << 0) | (1 << 1),   // both core idle tasks
        .trigger_panic  = true,
    };
    esp_err_t err = esp_task_wdt_reconfigure(&cfg);
    if (err != ESP_OK) {
        // Fall back to init in case Arduino-ESP32 hasn't set it up
        // (older 2.x cores). Safe to call once if reconfigure failed.
        err = esp_task_wdt_init(&cfg);
    }
    if (err != ESP_OK) {
        EVT_E("watchdog · init failed err=%d", (int)err);
        return;
    }

    // Enrol the calling task (the Arduino loopTask, since we're
    // invoked from setup()). The main loop pets via watchdogPetLoop().
    err = esp_task_wdt_add(NULL);
    if (err != ESP_OK) {
        EVT_E("watchdog · add(loopTask) failed err=%d", (int)err);
        return;
    }

    s_initialised = true;
    EVT_I("watchdog · armed timeout=%us panic=on (loopTask enrolled)",
          (unsigned)TWDT_TIMEOUT_SEC);
}

void watchdogPetLoop() {
    if (!s_initialised) return;
    esp_task_wdt_reset();
}

WatchdogPetScope::WatchdogPetScope() {
    // Best-effort enrolment for the current (worker) task. If the
    // watchdog isn't set up yet this is a silent no-op — we don't
    // want to refuse to dispatch HTTPS work just because the WDT
    // isn't ready. The check on s_initialised here is intentional;
    // the WDT may still be initialising in another setup() path.
    if (!s_initialised) return;
    esp_task_wdt_add(NULL);
}

WatchdogPetScope::~WatchdogPetScope() {
    if (!s_initialised) return;
    esp_task_wdt_delete(NULL);
}

void WatchdogPetScope::pet() {
    if (!s_initialised) return;
    esp_task_wdt_reset();
}
