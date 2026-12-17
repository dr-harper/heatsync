#ifndef HEATSYNC_HEAT_LOAD_COMP_H
#define HEATSYNC_HEAT_LOAD_COMP_H

#include "config.h"
#include "src/ha/ha_bridge.h"
#include <cmath>   // roundf used by the inline computeOffset below

// Load compensation — single-input proportional controller modelled
// on Vaillant's "Active" mode. Computes a water-law offset
// (Samsung NASA register 0x4248) every 10 minutes proportional to
// the room-temperature error, and writes it via the existing bus
// channel. Off-peak tariff boost + heating night uplift fold in as
// additive terms so they all coexist with one writer of the offset
// register (preventing the previous "fighting writers" mess).
//
// The offset arithmetic is intentionally additive:
//
//     raw = pTerm − dTerm + tariffBoost + nightTerm
//     final = quantise(clamp(slew_limit(raw), -5, +5), 0.5)
//
// Extracted from web_server.cpp as part of the Phase A architecture
// pass (2026-05-29). The /api/load-comp/status HTTP handler stays
// in web_server.cpp as a thin wrapper that reads the accessors below.

namespace load_comp {

// Tuning constants that shape the offset behaviour. Hoisted into the
// header so the pure helper below and the tick() in load_comp.cpp share
// a single source of truth, and anyone reasoning about the controller
// can see the limits at the API surface.
constexpr float SLEW       = 1.0f;    // max °C change per tick
constexpr float OFFSET_MIN = -5.0f;   // hard clamp lower bound
constexpr float OFFSET_MAX = +5.0f;   // hard clamp upper bound
constexpr float QUANTUM    = 0.5f;    // NASA register step (°C)

// Pure: collapse the four additive offset terms into the value to write
// next tick. Slew-limit relative to prevOffset, hard-clamp to the
// register range, quantise to the half-degree step. Extracted as inline
// so it can be unit-tested without linking the stateful tick(); the real
// tick() in load_comp.cpp uses this same function so any change here
// changes both.
inline float computeOffset(float pTerm, float dTerm,
                           float tariffBoost, float nightTerm,
                           float prevOffset) {
    float raw = pTerm - dTerm + tariffBoost + nightTerm;
    // Slew limit relative to previous tick.
    float slewMin = prevOffset - SLEW;
    float slewMax = prevOffset + SLEW;
    if (raw < slewMin) raw = slewMin;
    if (raw > slewMax) raw = slewMax;
    // Hard clamp + quantise.
    if (raw < OFFSET_MIN) raw = OFFSET_MIN;
    if (raw > OFFSET_MAX) raw = OFFSET_MAX;
    // roundf is in <cmath>; pulled in via the production .cpp's
    // <Arduino.h> on-device and via the shim on the host.
    return roundf(raw / QUANTUM) * QUANTUM;
}

// One-time setup: bind to the running HvacConfig + HaBridge. Call
// from samsung_controller.ino setup() before tick() can do useful
// work.
void setup(HvacConfig &cfg, HaBridge &ha);

// Decide-and-act tick. Internally rate-limited to once per 10 min,
// so it's safe to call from the main loop every iteration.
void tick();

// Accessors for the /api/load-comp/status HTTP handler.
const char *statusText();        // short human-readable phrase
float       lastErr();           // last computed error (°C), NAN if N/A
float       lastSlope();         // last computed slope (°C/h), NAN if N/A
float       currentOffset();     // last offset written (°C)
int         cyclesLastHour();    // compressor short-cycles in last hour

}   // namespace load_comp

#endif   // HEATSYNC_HEAT_LOAD_COMP_H
