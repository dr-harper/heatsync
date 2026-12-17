#include "conversions.h"

// ESPHome `climate::*` ↔ `Mode`/`FanMode`/`SwingMode`/`ClimatePreset`
// converters from upstream have been stripped. Our ha_bridge maps
// enums to HA MQTT strings directly.

namespace esphome
{
  namespace samsung_ac
  {
    Mode str_to_mode(const std::string &value)
    {
      if (value == "Auto")
        return Mode::Auto;
      if (value == "Cool")
        return Mode::Cool;
      if (value == "Dry")
        return Mode::Dry;
      if (value == "Fan")
        return Mode::Fan;
      if (value == "Heat")
        return Mode::Heat;
      return Mode::Unknown;
    }

    std::string mode_to_str(Mode mode)
    {
      switch (mode)
      {
      case Mode::Auto:
        return "Auto";
      case Mode::Cool:
        return "Cool";
      case Mode::Dry:
        return "Dry";
      case Mode::Fan:
        return "Fan";
      case Mode::Heat:
        return "Heat";
      default:
        return "Unknown";
      };
    }

    WaterHeaterMode str_to_water_heater_mode(const std::string &value)
    {
      if (value == "Eco")
        return WaterHeaterMode::Eco;
      if (value == "Standard")
        return WaterHeaterMode::Standard;
      if (value == "Power")
        return WaterHeaterMode::Power;
      if (value == "Force")
        return WaterHeaterMode::Force;
      return WaterHeaterMode::Unknown;
    }

    std::string water_heater_mode_to_str(WaterHeaterMode waterheatermode)
    {
      switch (waterheatermode)
      {
      case WaterHeaterMode::Eco:
        return "Eco";
      case WaterHeaterMode::Standard:
        return "Standard";
      case WaterHeaterMode::Power:
        return "Power";
      case WaterHeaterMode::Force:
        return "Force";
      default:
        return "Unknown";
      };
    }

    std::string fanmode_to_custom_climatefanmode(FanMode fanmode)
    {
      switch (fanmode)
      {
      case FanMode::Turbo:
        return "Turbo";
      default:
        return "";
      }
    }

    FanMode customfanmode_to_fanmode(const std::string &value)
    {
      if (value == "Turbo")
        return FanMode::Turbo;
      return FanMode::Auto;
    }

  } // namespace samsung_ac
} // namespace esphome
