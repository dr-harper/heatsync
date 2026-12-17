#ifndef HEATSYNC_SIM_LIVE_STATE_H
#define HEATSYNC_SIM_LIVE_STATE_H
#include <cmath>
#include <string>
struct LiveDeviceState {
    float fsvHeatTargetMax = NAN;  bool fsvHeatTargetMaxSet = false;
    float fsvHeatTargetMin = NAN;  bool fsvHeatTargetMinSet = false;
};
const LiveDeviceState *liveStateGet(const std::string &address);
#endif
