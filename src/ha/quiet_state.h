#ifndef HEATSYNC_HA_QUIET_STATE_H
#define HEATSYNC_HA_QUIET_STATE_H

#include <optional>

// Canonical "is the unit currently in quiet mode" answer.
//
// Samsung's catalog has three quiet-related registers and different
// firmwares update different subsets — see LiveDeviceState (src/ha/
// live_state.h) for the field comments. This collapses the trio into
// a single tri-state for the UI:
//
//   nullopt — none of the three registers has reported yet → pending
//   true    — at least one register says "on"               → ON
//   false   — at least one register has reported and they all
//             say "off"                                      → OFF
//
// "Any-on wins" matches the existing dashboard chips, which light up if
// ANY of the three reports active. The level register counts as on when
// it reports a non-zero level (a zero level is the "off" reading).

namespace quiet_state {

inline std::optional<bool> isActive(
    bool quietMode,    bool quietModeSet,
    bool quietModeAlt, bool quietModeAltSet,
    int  quietLevel,   bool quietLevelSet) {

    if (!quietModeSet && !quietModeAltSet && !quietLevelSet) {
        return std::nullopt;
    }
    if (quietModeSet    && quietMode)       return true;
    if (quietModeAltSet && quietModeAlt)    return true;
    if (quietLevelSet   && quietLevel > 0)  return true;
    return false;
}

}   // namespace quiet_state

#endif   // HEATSYNC_HA_QUIET_STATE_H
