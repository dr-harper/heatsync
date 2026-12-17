#ifndef BUTTON_H
#define BUTTON_H

#include <Arduino.h>
#include <functional>

// ATOM Lite button on GPIO39 — debounced state machine emitting three
// gestures. Hold thresholds are documented in PLAN.md §2.
//
//   Short press      (50 ms – 3 s) — cycle status display mode
//   Long press       (3 s  – 10 s) — set NVS flag and reboot into AP config
//   Very long press  (≥ 10 s)      — factory reset and reboot
enum ButtonEvent : uint8_t {
    BTN_SHORT_PRESS,
    BTN_LONG_PRESS,
    BTN_VERY_LONG_PRESS,
};

using ButtonHandler = std::function<void(ButtonEvent)>;

void initButton(ButtonHandler handler);
void updateButton();      // Call from loop()

// While the button is held, the duration so far (ms) — lets the LED give
// live feedback ("you're about to factory reset").
uint32_t buttonHoldMs();

// Diagnostic accessors — wired into /api/diagnose so we can see
// remotely whether button presses are being registered without
// needing a serial console. raw == "the pin is currently active-low
// (pressed)"; pressCount/longCount/veryLongCount accumulate every
// debounced gesture from boot. If raw never flips during a press,
// the issue is hardware (wrong pin, missing pull-up, dead switch);
// if raw flips but counts don't increment, the debounce or hold
// thresholds are wrong.
bool     buttonRawPressed();
uint32_t buttonShortPressCount();
uint32_t buttonLongPressCount();
uint32_t buttonVeryLongPressCount();
uint32_t buttonLastEdgeMs();

#endif // BUTTON_H
