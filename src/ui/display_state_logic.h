// Pure logic of the display state machine, extracted so it can be
// tested on the host with no M5GFX / FreeRTOS / Arduino dependencies.
//
// display_state.cpp wires these into the live tick path; the real
// HvacConfig + safeMode + updater queries are flattened into the
// scalar parameters here so the host test can exercise every branch
// with hand-crafted inputs.
//
// The test that exists for this file (test/test_display_state.cpp)
// would have caught the unsigned-underflow auto-revert bug we
// shipped on 2026-06-07 — 5 lines of input/expected assertion.

#pragma once

#include <stdint.h>

#include "src/ui/display_state.h"
#include "src/util/time_compare.h"

namespace display {
namespace state {

// Advance `current` to the next page whose corresponding `enabled`
// entry is true. Wraps modulo _Count. If every entry is false,
// returns `current` unchanged. Pure: no globals, no time, no I/O.
inline Page nextEnabledPage(Page current, const bool enabled[4]) {
    const uint8_t count = static_cast<uint8_t>(Page::_Count);
    uint8_t next = static_cast<uint8_t>(current);
    for (uint8_t i = 0; i < count; ++i) {
        next = (next + 1) % count;
        if (enabled[next]) return static_cast<Page>(next);
    }
    return current;
}

// Resolve which Override (if any) preempts the cycle, given the four
// boolean trigger conditions. Strict priority — first true in this
// order wins: OtaInstall > Setup > SafeMode > Fault > None.
inline Override resolveOverridePure(bool otaInstalling,
                                    bool setupActive,
                                    bool safeModeActive,
                                    bool faultActive) {
    if (otaInstalling)  return Override::OtaInstall;
    if (setupActive)    return Override::Setup;
    if (safeModeActive) return Override::SafeMode;
    if (faultActive)    return Override::Fault;
    return Override::None;
}

// Decide whether tick() should revert the page back to Glance.
// Captures the four conditions from display_state.cpp's tick into
// one testable expression. Uses the time_compare helper so the
// unsigned-underflow case (lastButtonMs > now) is handled correctly.
inline bool shouldAutoRevert(Page currentPage,
                             Override desired,
                             bool buttonEverPressed,
                             uint32_t now,
                             uint32_t lastButtonMs,
                             uint32_t thresholdMs) {
    if (desired != Override::None)        return false;
    if (!buttonEverPressed)               return false;
    if (currentPage == Page::Glance)      return false;
    return heatsync::time_compare::elapsedAtLeast(
        now, lastButtonMs, thresholdMs);
}

}   // namespace state
}   // namespace display
