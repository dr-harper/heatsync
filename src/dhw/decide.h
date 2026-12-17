#ifndef HEATSYNC_DHW_DECIDE_H
#define HEATSYNC_DHW_DECIDE_H

#include "config.h"
#include <cmath>

// Pure-decision split out of dhw_scheduler::tick() so the three-case
// logic can be unit-tested without dragging in the HA bridge, the bus,
// the weather/carbon/Octopus caches, or millis(). The full scheduler in
// src/dhw/scheduler.{h,cpp} consults this same function — extract is
// semantics-preserving and a regression here changes both production
// behaviour and the test.

namespace dhw_scheduler {

struct Decision {
    enum Action : uint8_t {
        ChargeToFull,     // inside the preferred window
        EmergencyTopUp,   // outside the window, tank below hard limit
        StandDown,        // outside the window, tank still warm
    };

    Action action;
    bool   writeTarget;   // when false, leave dhwTarget alone
    float  wantTarget;    // °C — only meaningful when writeTarget is true
    bool   wantPower;     // true = heater on, false = off
};

// Three-case schedule decision:
//   1. preferred window           → charge to Full, power ON
//   2. outside, tank cold         → emergency top-up to Mid, power ON
//   3. outside, tank warm         → leave target alone, power OFF
//
// Case 3 used to return without writing anything; the heat pump then
// kept reheating to whatever the window-open tick last set (typically
// Full at 55 °C), which defeated the whole schedule. The explicit
// power-off write is the fix — pinned by test_stand_down_writes_power_off
// in test/test_dhw_scheduler_decide.cpp.
inline Decision decide(bool preferred, float tankC, const HvacConfig &cfg) {
    if (preferred) {
        return Decision{
            Decision::ChargeToFull,
            /*writeTarget*/ true,
            cfg.dhwSchedFullTarget,
            /*wantPower*/ true,
        };
    }
    // NaN compares false against any number, so a missing tank reading
    // (which production guards against upstream) falls through to
    // StandDown rather than triggering a spurious emergency top-up.
    if (tankC < cfg.dhwSchedHardLimit) {
        return Decision{
            Decision::EmergencyTopUp,
            /*writeTarget*/ true,
            cfg.dhwSchedMidTarget,
            /*wantPower*/ true,
        };
    }
    return Decision{
        Decision::StandDown,
        /*writeTarget*/ false,
        /*wantTarget*/ NAN,
        /*wantPower*/ false,
    };
}

}   // namespace dhw_scheduler

#endif   // HEATSYNC_DHW_DECIDE_H
