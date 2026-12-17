// Safe millis()-based time-elapsed comparison helpers.
//
// The naive pattern `(now - then) >= threshold` (both uint32_t) is
// correct in single-context code where `then` was set with millis()
// called from the same execution path as `now`. It breaks when
// `then` is updated from a DIFFERENT code path AFTER `now` was
// captured — most commonly:
//
//   main loop:    uint32_t now = millis();    // captured early
//   webserver:    ... handler runs, sets s_lastX = millis()
//   main loop:    something::tick(now);       // uses old `now`
//                 if ((now - s_lastX) >= 30000) ...
//
// `s_lastX > now` → unsigned subtraction underflows to ~4 billion ms
// → trivially >= 30 000 → the gate fires immediately.
//
// We hit this in display_state.cpp on 2026-06-07: setPage()/onButton-
// ShortPress() update s_lastButtonMs via millis() called from the
// WebServer task during loop iteration, while display::state::tick(now)
// later in the same loop iteration uses the older `now` from the top
// of loop(). Net effect: every button press appeared to instantly
// revert to the Glance page.
//
// Audit (2026-06-08) confirmed one other vulnerable site:
// baseline.cpp's start() is called from the /api/baseline/start
// handler and then baseline::tick(nowMs) uses an outer `nowMs` to
// compare against s_startedMs. Same shape, same risk.
//
// Most `(now - lastX)` patterns in the codebase are SAFE because
// either:
//   (a) `now` is captured fresh inside the consuming function
//       (e.g. heap_watch::tick(), stack_watch::tick()), OR
//   (b) `lastX` is only mutated from the consumer's own call path
//       (e.g. updateButton, room_temp_injector, energy_cost).
//
// The vulnerable pattern is specifically:
//   - consumer takes `now` as a parameter (plumbed from outer caller)
//   - state variable `lastX` can be set from a different task/handler
// Use `elapsedAtLeast` defensively in those call sites. Casting to
// int32_t in the comparison makes the underflow case read as a
// negative number, which correctly fails the `>= threshold` check.

#pragma once

#include <stdint.h>

namespace heatsync {
namespace time_compare {

// True if `now - then >= thresholdMs` accounting for `then` being
// slightly ahead of `now` (the underflow case described above).
// Falls back to "false" when `then > now + 2^31 ms` (~25 days) —
// which we treat as "still recent enough not to fire the gate",
// the safe default. In practice that scenario shouldn't arise.
inline bool elapsedAtLeast(uint32_t now, uint32_t then,
                           uint32_t thresholdMs) {
    return (int32_t)(now - then) >= (int32_t)thresholdMs;
}

// True if `now - then < thresholdMs` (i.e. "we're still inside the
// rate-limit window since `then`"). Complement of elapsedAtLeast;
// useful for "early-return when we ticked recently" guards.
inline bool stillWithin(uint32_t now, uint32_t then,
                        uint32_t thresholdMs) {
    return (int32_t)(now - then) < (int32_t)thresholdMs;
}

}   // namespace time_compare
}   // namespace heatsync
