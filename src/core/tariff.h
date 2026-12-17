#ifndef HEATSYNC_CORE_TARIFF_H
#define HEATSYNC_CORE_TARIFF_H

#include "config.h"
#include <ctime>
#include <cstdint>

// Shared tariff-window helpers.
//
// `isOffPeakHour(h, cfg)` returns true when hour `h` (0-23) falls inside
// any enabled off-peak window in `cfg.tariffWindows[]`. A window with
// startHour == endHour is treated as disabled (no off-peak hours).
// Windows that wrap midnight (e.g. 23:00-07:00) are handled.
//
// Four callers depend on this exact semantic — DHW scheduler, heating
// night uplift / load-comp boost, cost accounting peak/off-peak split,
// and the dashboard's preview chart. Lives in src/core/ so a future
// fifth caller (Matter integration, MQTT-only build, etc.) finds it
// without having to inherit it from src/web/.

namespace tariff {

inline bool isOffPeakHour(int hour, const HvacConfig &cfg) {
    for (int i = 0; i < TARIFF_WINDOW_MAX; i++) {
        const auto &w = cfg.tariffWindows[i];
        if (w.startHour == w.endHour) continue;   // disabled slot
        if (w.startHour <= w.endHour) {
            if (hour >= w.startHour && hour < w.endHour) return true;
        } else {
            // Wraps midnight, e.g. 23 → 7.
            if (hour >= w.startHour || hour < w.endHour) return true;
        }
    }
    return false;
}

// Describe the next contiguous off-peak run anchored to LOCAL time
// from `now` onward. Used by the DHW scheduler's MQTT publish step so
// HA can show "next cheap window starts at 23:00, ends at 07:00".
//   startEpoch / endEpoch — Unix seconds, both 0 when no off-peak
//     window is reachable in the next 24 hours (e.g. all slots disabled).
//   inside — true if `now` itself falls in an off-peak hour. When true,
//     startEpoch is the top of the CURRENT hour (we're already inside).
struct NextOffPeakRun {
    uint32_t startEpoch;
    uint32_t endEpoch;
    bool     inside;
};

// Pure: compute the next off-peak run given the wall clock + the tariff
// config. Tests don't need a working RTC — they pass an epoch directly.
// Pre-NTP guard (epoch < 24 h since 1970) returns {0, 0, false} so
// stale boots can't publish bogus windows. mktime's overflow handling
// is what lets us simply add a positive hour delta and let it normalise
// into tomorrow when the run crosses midnight.
inline NextOffPeakRun nextOffPeakRun(time_t now, const HvacConfig &cfg) {
    NextOffPeakRun r{0, 0, false};
    if (now < 24 * 3600) return r;

    struct tm tmv;
    localtime_r(&now, &tmv);
    r.inside = isOffPeakHour(tmv.tm_hour, cfg);

    int startOff = -1;
    if (r.inside) {
        startOff = 0;
    } else {
        for (int dh = 1; dh < 24; dh++) {
            if (isOffPeakHour((tmv.tm_hour + dh) % 24, cfg)) {
                startOff = dh;
                break;
            }
        }
    }
    if (startOff < 0) return r;   // no off-peak hour reachable in 24 h

    int endOff = startOff;
    while (endOff < startOff + 24 &&
           isOffPeakHour((tmv.tm_hour + endOff) % 24, cfg)) {
        endOff++;
    }

    struct tm s = tmv;
    s.tm_hour = tmv.tm_hour + startOff;
    s.tm_min  = 0;
    s.tm_sec  = 0;
    r.startEpoch = (uint32_t)mktime(&s);

    struct tm e = tmv;
    e.tm_hour = tmv.tm_hour + endOff;
    e.tm_min  = 0;
    e.tm_sec  = 0;
    r.endEpoch = (uint32_t)mktime(&e);
    return r;
}

}   // namespace tariff

#endif   // HEATSYNC_CORE_TARIFF_H
