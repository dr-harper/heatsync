#ifndef DIAG_BOOT_LOG_H
#define DIAG_BOOT_LOG_H

#include <esp_system.h>
#include <stddef.h>

// Diagnostic / observability — the "what just happened" side of stability
// work. Shared home for things the device needs to record about its own
// state so we can debug it after the fact.
//
// Two layers of reset-cause truth:
//
//   1. esp_reset_reason() — the IDF abstraction, which collapses several
//      raw hardware causes into one enum. Convenient but lossy: chip-
//      level brownout vs clean power-on are both ESP_RST_POWERON because
//      the hardware really can't tell them apart at the RTC level (see
//      soc_reset_reason_t in reset_reasons.h: CHIP_POWER_ON, CHIP_BROWN_OUT,
//      and CHIP_SUPER_WDT all return 0x01).
//
//   2. Persisted-uptime heuristic. Last observed uptime is checkpointed
//      to RTC slow memory (survives digital-core reset) and NVS (survives
//      everything except a wipe). On boot, if we see reason=POWERON but a
//      checkpoint says we were up >60s, that's a strong "supply rail
//      collapsed" signal — almost certainly brownout, since users don't
//      unplug their device on a 4-minute cadence.
//
// Histogram of raw reset reasons accumulates in NVS so we get a real
// rate-of-occurrence picture over hours / days instead of one anecdote.

// Map esp_reset_reason() values to short labels. Suitable for event-log
// entries and JSON responses. Used to live as a static in web_server.cpp
// — moved here so the same string is available at boot, /api/status, and
// any future coredump report.
const char *resetReasonStr(esp_reset_reason_t r);

// Map the RAW soc_reset_reason_t value (from esp_rom_get_reset_reason)
// to a short label. Distinct from the IDF abstraction because the raw
// value can distinguish e.g. brownout-of-digital-core (15) from clean
// power-on (1), where the IDF abstraction may not.
const char *rawResetReasonStr(int r);

// Emit boot-context events:
//   - prev reset reason (both IDF-abstract and raw RTC)
//   - heuristic "suspected brownout" flag if last-known uptime was high
//     but we just rebooted with reason=POWERON
//   - free heap, min-free, largest contiguous, total heap size
//
// Call exactly once from setup(), AFTER eventLogInit() and AFTER the
// existing "boot · HeatSync v…" line. Idempotent if called more than
// once (only the first call emits — subsequent calls are no-ops).
//
// Also increments the persisted reset-reason histogram in NVS so the
// /api/diagnose surface can show frequency-over-time.
void logBootContext();

// Update the running-uptime checkpoint. Cheap: writes RTC slow memory
// on every call, writes NVS only every ~10 min. Call from loop() —
// internally rate-limited, so calling every iteration is fine.
//
// The two checkpoints serve different purposes:
//   - RTC slow memory: detects "device was running for Xs then digital
//     core reset" — most brownouts on ESP32-S3 fall into this bucket
//     because the analog block is more robust than the digital core
//   - NVS: detects the worst case where the chip-level analog block
//     also reset (clears RTC slow memory). Coarser (10 min) but
//     authoritative across any reset cause
void bootLogUpdateUptime(uint32_t nowMs);

// Emit the reset-reason histogram as a JSON object. Only reasons with
// nonzero counters are included. Writes into the caller's buffer, returns
// the number of bytes written (0 if buf was too small).
//
// Output shape:
//   {"power-on":4,"brownout":12,"sw-cpu":1,"susBrown":3}
//
// Where "susBrown" is the heuristic-detected suspected-brownout counter
// (independent of what the hardware reported).
size_t resetHistogramAppendJson(char *buf, size_t bufSize);

#endif // DIAG_BOOT_LOG_H
