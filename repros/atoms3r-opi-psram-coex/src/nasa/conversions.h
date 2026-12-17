#pragma once

// String ↔ enum helpers from upstream. The ESPHome `climate::*` conversion
// helpers have been stripped — our ha_bridge maps directly to MQTT strings.

#include "compat.h"
#include "protocol.h"

namespace esphome
{
  namespace samsung_ac
  {
    Mode str_to_mode(const std::string &value);
    std::string mode_to_str(Mode mode);

    WaterHeaterMode str_to_water_heater_mode(const std::string &value);
    std::string water_heater_mode_to_str(WaterHeaterMode waterheatermode);

    std::string fanmode_to_custom_climatefanmode(FanMode fanmode);
    FanMode customfanmode_to_fanmode(const std::string &value);
  } // namespace samsung_ac
} // namespace esphome
