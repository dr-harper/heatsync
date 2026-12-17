// The heat pump as the virtual setpoint sees it, backed by the simulated
// unit in harness.cpp instead of frames off the bus.
#ifndef HEATSYNC_SIM_HEAT_PUMP_H
#define HEATSYNC_SIM_HEAT_PUMP_H
#include <optional>
#include "src/nasa/protocol.h"
namespace heat_pump {
class IndoorUnit {
public:
    bool        exists() const;
    const char *address() const { return "20.00.00"; }
    std::optional<float> roomTemp() const;
    std::optional<float> targetTemp() const;
    bool publish(esphome::samsung_ac::ProtocolRequest &req);
};
class OutdoorUnit {
public:
    std::optional<float> compFreq() const;
};
class HeatPump {
public:
    IndoorUnit  primaryIndoor() const { return {}; }
    OutdoorUnit primaryOutdoor() const { return {}; }
};
HeatPump &current();
}
#endif
