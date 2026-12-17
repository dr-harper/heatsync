// Onboard display interface (AtomS3R 0.85" 128×128 GC9107).
//
// All entry points are no-ops when HEATSYNC_HAS_DISPLAY=0, so the
// rest of the codebase can call display::* unconditionally and the
// Lite build still compiles cleanly with no M5GFX dependency.
//
// Phase 2 of ADR-008: just a logo splash. Phase 5 (state machine —
// glance + DHW + energy + system pages, with override states for
// OTA / setup / safe-mode / fault) is designed in ADR-009; this
// header provides the rendering primitives that src/ui/display_state.cpp
// composes into pages.

#pragma once

#include <stdint.h>

namespace display {

// Initialise the LCD driver, set brightness, and draw the boot logo.
// Idempotent — safe to call multiple times. Must be called once
// during setup(), early enough that the user sees the logo while
// the rest of init runs.
void setup();

// Draw the HeatSync logo on a clean dark background. Called
// automatically by setup(); also exposed so callers can return to
// this state after a transient view (error, pairing QR, etc).
void showLogo();

// Black the screen. Cheap; just fills with #000000.
void clear();

// True if the display is initialised and safe to render on. False
// on the Lite build (HEATSYNC_HAS_DISPLAY=0) or if init failed —
// callers can skip work in that case.
bool ready();

// Canvas dimensions (in pixels). Returns 0 if not ready. Phase-5
// pages use these for layout instead of hard-coding 128.
int width();
int height();

// Fill the whole panel with one colour. Wraps M5GFX::fillScreen.
void fillScreen(uint16_t color565);

// Draw a single string centred at (cx, cy). `size` is M5GFX's text-
// size multiplier (1 = 6×8 px glyphs, 2 = 12×16, 3 = 18×24). Used
// by 5a stubs + 5b glance page headline.
void drawCenteredText(const char *text, int cx, int cy,
                      uint16_t color565, int size);

// Draw a left-aligned string at (x, y). For secondary annotations
// where centring is wrong (kW + flow row on the glance page).
void drawText(const char *text, int x, int y,
              uint16_t color565, int size);

// Fill a rectangle. Used by status-pixel indicators in the top-
// right corner + the OTA-progress override state.
void fillRect(int x, int y, int w, int h, uint16_t color565);

// Adjust panel brightness. 0–255. Used by phase 5e's idle dim path;
// exposed now so the state machine can wire it without another API
// change later.
void setBrightness(uint8_t level);

} // namespace display
