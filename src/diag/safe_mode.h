#ifndef DIAG_SAFE_MODE_H
#define DIAG_SAFE_MODE_H

#include <Arduino.h>

// Crash-loop detection → safe mode.
//
// Problem: if we ship a firmware that boots, gets partway through
// `setup()`, then panics or watchdog-resets, the device endlessly
// crash-loops. The OTA rollback safety net (ADR-008 phase 3 status)
// only fires if `markOtaValidImmediately()` hasn't been called yet
// AND the rollback delay hasn't passed — for a stable image that
// panicks because of a new BLE sensor / a misconfigured bus / a
// corrupted NVS value, neither condition catches it, and the device
// is stuck until someone reflashes via USB.
//
// Solution: RTC-retained boot counter. Each boot increments it.
// 60 s of uptime resets it to zero — implying the device got far
// enough through setup that whatever caused the previous crash
// isn't an immediate, deterministic crash-on-boot. If the counter
// reaches SAFE_MODE_THRESHOLD before that 60 s elapses, we know
// we're in a crash loop and the current boot enters "safe mode":
//
//   - WiFi + WebServer come up normally so the operator can reach
//     the device and roll back / inspect.
//   - The dangerous subsystems (RS485 bus, BLE, HTTPS workers, MQTT,
//     domain models) are NOT initialised.
//   - The dashboard shows a safe-mode banner with the reset reason
//     of the most recent crash and a one-click rollback button
//     (existing OTA-rollback path).
//
// API contract:
//   - safeMode::init() — call FIRST in setup(), after eventLogInit().
//   - safeMode::active() — returns true if we're booting into safe
//     mode. Wrap dangerous setupX() calls with this guard.
//   - safeMode::tick() — call once per loop(). After
//     SAFE_MODE_CLEAR_MS of uptime, writes 0 to the counter so the
//     next boot starts fresh.
//
// Safe mode survives power-cycle (uses RTC slow memory, retained
// across software resets; cleared on hard power-cycle). This is
// deliberate — if a panic is followed by an operator pressing
// the reset button, we want to keep the safe-mode state.

namespace safeMode {

constexpr uint32_t SAFE_MODE_THRESHOLD = 3;          // crashes before entering
constexpr uint32_t SAFE_MODE_CLEAR_MS  = 60UL * 1000UL;   // healthy uptime needed to reset counter

// Call once, very early in setup(). Increments RTC counter, decides
// whether this boot is safe-mode. Idempotent — only the first call
// has effect.
void init();

// True if the current boot is running in safe mode (post-init).
// Returns false until init() has been called.
bool active();

// Current value of the RTC boot counter (post-init). Useful for the
// dashboard banner: "this is boot N of a crash loop". 0 if not in
// crash-loop territory yet.
uint32_t bootCounter();

// Call once per loop(). After SAFE_MODE_CLEAR_MS of uptime with no
// crash, resets the counter to zero so the next boot starts fresh.
// No-op once already cleared this session.
void tick();

}   // namespace safeMode

#endif // DIAG_SAFE_MODE_H
