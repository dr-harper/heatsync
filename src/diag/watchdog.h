#ifndef DIAG_WATCHDOG_H
#define DIAG_WATCHDOG_H

#include <Arduino.h>

// Task watchdog timer (TWDT) wrapper. Centralised here so the timeout
// value is one constant + setup/pet/scope-pet have shared semantics.
//
// Before today: nothing called esp_task_wdt_*. If WiFiClientSecure
// half-opened a TCP connection past its handshake timeout, or NimBLE
// blocked forever on an internal lock, the device would wedge with
// no automatic recovery. The TWDT turns "wedged forever" into
// "panic + reset within 30 s" — combined with the crash-loop safe
// mode in src/diag/safe_mode.h, that's a complete liveness story.
//
// Design notes:
//
// - 30 s timeout. Long enough that the main loop's slowest legitimate
//   tick (TLS handshake during a fetch attempt, which we cap at 12 s)
//   stays well inside the budget. Short enough that a real hang
//   reboots the device before the operator gets impatient.
//
// - Main loop (loopTask) is enrolled at the end of watchdogSetup()
//   and pets via watchdogPetLoop() at the bottom of loop().
//
// - The shared HTTPS worker is special: it sleeps on xQueueReceive
//   between jobs, so we can't enrol it permanently or the WDT would
//   fire during normal idle. Instead it enrols itself JUST BEFORE
//   dispatching a job (watchdogPetScope::start) and unenrols after
//   (watchdogPetScope::end). The OTA install path pets explicitly
//   inside its 30-60 s streaming download loop.
//
// - `panic=true` means the WDT fires a real ESP-IDF panic on miss
//   (which dumps a backtrace + resets), not just a silent reset.
//   That panic is captured in the next boot's esp_reset_reason as
//   ESP_RST_TASK_WDT — visible to the boot logger.

void watchdogSetup();        // call once near top of setup()
void watchdogPetLoop();      // call at end of loop()

// RAII guard for worker-side enrolment. Construct before doing
// blocking HTTPS work, destruct after. Calls esp_task_wdt_add(NULL)
// on construct and esp_task_wdt_delete(NULL) on destruct.
struct WatchdogPetScope {
    WatchdogPetScope();
    ~WatchdogPetScope();
    void pet();   // call inside long loops (e.g. OTA download stream)
};

#endif // DIAG_WATCHDOG_H
