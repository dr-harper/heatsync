#ifndef SERIAL_TARGET_H
#define SERIAL_TARGET_H

#include <set>
#include <string>
#include "src/nasa/protocol.h"

// SerialBusTarget — receives decoded NASA fields and prints them to Serial.
// Also keeps a registry of unique addresses observed on the bus, which the
// onboarding wizard uses to confirm "I'm seeing your indoor + outdoor unit".
//
// In phase 4 this will sit alongside (or be replaced by) a Home Assistant
// MQTT bridge implementing the same MessageTarget interface.
class SerialBusTarget : public esphome::samsung_ac::MessageTarget {
public:
    // Bus-transport plumbing
    uint32_t get_miliseconds() override;
    void publish_data(uint8_t id, std::vector<uint8_t> &&data) override;
    void ack_data(uint8_t id) override;
    void register_address(const std::string &address) override;

    // Indoor unit state
    void set_power(const std::string &address, bool value) override;
    void set_automatic_cleaning(const std::string &address, bool value) override;
    void set_water_heater_power(const std::string &address, bool value) override;
    void set_room_temperature(const std::string &address, float value) override;
    void set_target_temperature(const std::string &address, float value) override;
    void set_water_outlet_target(const std::string &address, float value) override;
    void set_outdoor_temperature(const std::string &address, float value) override;
    void set_indoor_eva_in_temperature(const std::string &address, float value) override;
    void set_indoor_eva_out_temperature(const std::string &address, float value) override;
    void set_target_water_temperature(const std::string &address, float value) override;
    void set_mode(const std::string &address, esphome::samsung_ac::Mode mode) override;
    void set_water_heater_mode(const std::string &address, esphome::samsung_ac::WaterHeaterMode m) override;
    void set_fanmode(const std::string &address, esphome::samsung_ac::FanMode fanmode) override;
    void set_altmode(const std::string &address, esphome::samsung_ac::AltMode altmode) override;
    void set_swing_vertical(const std::string &address, bool vertical) override;
    void set_swing_horizontal(const std::string &address, bool horizontal) override;
    void set_custom_sensor(const std::string &address, uint16_t message_number, float value) override;
    void set_error_code(const std::string &address, int error_code) override;

    // Outdoor unit telemetry
    void set_outdoor_instantaneous_power(const std::string &address, float value) override;
    void set_outdoor_cumulative_energy(const std::string &address, float value) override;
    void set_outdoor_current(const std::string &address, float value) override;
    void set_outdoor_voltage(const std::string &address, float value) override;
    void set_outdoor_operation_odu_mode_text_sensor(const std::string &address, int value) override;
    void set_outdoor_operation_heatcool_text_sensor(const std::string &address, int value) override;

    // Address registry — read by dashboard / onboarding
    const std::set<std::string> &addresses() const { return addresses_; }

private:
    std::set<std::string> addresses_;
    void note(const std::string &addr) { addresses_.insert(addr); }
};

#endif // SERIAL_TARGET_H
