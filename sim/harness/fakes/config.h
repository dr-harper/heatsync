// The HvacConfig fields the virtual setpoint reads. A field renamed in the
// real config.h fails this build, which is the point: the harness must
// follow the firmware, not drift from it.
#ifndef HEATSYNC_SIM_CONFIG_H
#define HEATSYNC_SIM_CONFIG_H

#include <cmath>
#include <cstdint>

struct HvacConfig {
    char    mqttTopicPrefix[32] = "samsung";
    bool    vsEnabled    = false;
    float   vsDesiredC   = NAN;
    float   vsMaxOffsetC = 5.0f;
    uint8_t vsSource     = 0;
    char    vsMqttTopic[64] = "";
};

#endif
