#ifndef HEATSYNC_SIM_HA_BRIDGE_H
#define HEATSYNC_SIM_HA_BRIDGE_H
#include <string>
class HaBridge {
public:
    void publishFieldF(const std::string &address, const char *field, float value, int decimals);
};
#endif
