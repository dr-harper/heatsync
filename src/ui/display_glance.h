// Glance page renderer (ADR-009 phase 5b).
//
// One value, large. Headline = room temp. Below = mode (HEATING /
// COOLING / OFF), colour-coded by semantic. Bottom strip = flow
// target + current kW for context. Top-right corner: status pixels
// for WiFi / MQTT / heap-LOW.
//
// Caller (display_state.cpp) is responsible for the 1 Hz render-rate
// cap; this function just draws.

#pragma once

#include <stdint.h>

namespace display {
namespace glance {

// Compute a 32-bit hash of all glance-page-visible state. If this
// matches what was previously rendered, skip the redraw entirely —
// the dirty-flag optimisation that keeps render cost near zero
// when the heat pump is in steady state.
uint32_t contentHash();

// Full redraw. Clears, then composes the headline + secondary lines
// + status pixels. ~5 ms on the target hardware (M5GFX direct
// drawing, no sprite buffer).
void render();

} // namespace glance
} // namespace display
