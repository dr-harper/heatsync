#include "src/bus/serial_target.h"
#include "src/bus/bus_sniffer.h"
#include "src/nasa/conversions.h"

using esphome::samsung_ac::Mode;
using esphome::samsung_ac::FanMode;
using esphome::samsung_ac::WaterHeaterMode;
using esphome::samsung_ac::AltMode;
using esphome::samsung_ac::mode_to_str;
using esphome::samsung_ac::water_heater_mode_to_str;

// ─── Bus-transport plumbing (phase 6 will use these for writes) ───────────

uint32_t SerialBusTarget::get_miliseconds() {
    return millis();
}

void SerialBusTarget::publish_data(uint8_t id, std::vector<uint8_t> &&data) {
    // Outbound write request from the NASA layer. Phase 6 wires this to the
    // RS-485 transmitter. In phase 3 we just log that one was requested.
    Serial.printf("[tx-pending] id=%u %u bytes\n", id, (unsigned)data.size());
}

void SerialBusTarget::ack_data(uint8_t /*id*/) {
    // Inbound ack for a tx we'd previously sent — no-op in phase 3.
}

void SerialBusTarget::register_address(const std::string &address) {
    if (addresses_.insert(address).second) {
        Serial.printf("[discover] new address: %s\n", address.c_str());
    }
}

// ─── Indoor unit state ───────────────────────────────────────────────────

void SerialBusTarget::set_power(const std::string &a, bool v) {
    note(a); Serial.printf("[%s] power=%s\n", a.c_str(), v ? "on" : "off");
}
void SerialBusTarget::set_automatic_cleaning(const std::string &a, bool v) {
    note(a); Serial.printf("[%s] auto_clean=%s\n", a.c_str(), v ? "on" : "off");
}
void SerialBusTarget::set_water_heater_power(const std::string &a, bool v) {
    note(a); Serial.printf("[%s] water_heater=%s\n", a.c_str(), v ? "on" : "off");
}
void SerialBusTarget::set_room_temperature(const std::string &a, float v) {
    note(a); Serial.printf("[%s] room=%.1f°C\n", a.c_str(), v);
}
void SerialBusTarget::set_target_temperature(const std::string &a, float v) {
    note(a); Serial.printf("[%s] target=%.1f°C\n", a.c_str(), v);
}
void SerialBusTarget::set_water_outlet_target(const std::string &a, float v) {
    note(a); Serial.printf("[%s] flow_target=%.1f°C\n", a.c_str(), v);
}
void SerialBusTarget::set_outdoor_temperature(const std::string &a, float v) {
    note(a); Serial.printf("[%s] outdoor=%.1f°C\n", a.c_str(), v);
}
void SerialBusTarget::set_indoor_eva_in_temperature(const std::string &a, float v) {
    note(a); Serial.printf("[%s] eva_in=%.1f°C\n", a.c_str(), v);
}
void SerialBusTarget::set_indoor_eva_out_temperature(const std::string &a, float v) {
    note(a); Serial.printf("[%s] eva_out=%.1f°C\n", a.c_str(), v);
}
void SerialBusTarget::set_target_water_temperature(const std::string &a, float v) {
    note(a); Serial.printf("[%s] dhw_target=%.1f°C\n", a.c_str(), v);
}
void SerialBusTarget::set_mode(const std::string &a, Mode m) {
    note(a); Serial.printf("[%s] mode=%s\n", a.c_str(), mode_to_str(m).c_str());
}
void SerialBusTarget::set_water_heater_mode(const std::string &a, WaterHeaterMode m) {
    note(a); Serial.printf("[%s] dhw_mode=%s\n", a.c_str(), water_heater_mode_to_str(m).c_str());
}
void SerialBusTarget::set_fanmode(const std::string &a, FanMode m) {
    static const char *names[] = {"auto", "low", "mid", "high", "turbo", "off"};
    int idx = (int)m;
    const char *name = (idx >= 0 && idx < 6) ? names[idx] : "unknown";
    note(a); Serial.printf("[%s] fan=%s\n", a.c_str(), name);
}
void SerialBusTarget::set_altmode(const std::string &a, AltMode m) {
    note(a); Serial.printf("[%s] altmode=%u\n", a.c_str(), (unsigned)m);
}
void SerialBusTarget::set_swing_vertical(const std::string &a, bool v) {
    note(a); Serial.printf("[%s] swing_v=%s\n", a.c_str(), v ? "on" : "off");
}
void SerialBusTarget::set_swing_horizontal(const std::string &a, bool v) {
    note(a); Serial.printf("[%s] swing_h=%s\n", a.c_str(), v ? "on" : "off");
}
void SerialBusTarget::set_custom_sensor(const std::string &a, uint16_t msg, float v) {
    note(a);
    sniffRecord(a, msg, v);
    // Don't spam Serial — sniffer captures the data, and Serial.printf for
    // every packet drowns out everything else. Re-enable for deep debug.
    // Serial.printf("[%s] custom 0x%04x=%g\n", a.c_str(), msg, v);
}
void SerialBusTarget::set_error_code(const std::string &a, int code) {
    note(a); Serial.printf("[%s] error=%d\n", a.c_str(), code);
}

// ─── Outdoor unit telemetry ───────────────────────────────────────────────

void SerialBusTarget::set_outdoor_instantaneous_power(const std::string &a, float v) {
    note(a); Serial.printf("[%s] power=%.0f W\n", a.c_str(), v);
}
void SerialBusTarget::set_outdoor_cumulative_energy(const std::string &a, float v) {
    note(a); Serial.printf("[%s] energy=%.1f kWh\n", a.c_str(), v);
}
void SerialBusTarget::set_outdoor_current(const std::string &a, float v) {
    note(a); Serial.printf("[%s] current=%.2f A\n", a.c_str(), v);
}
void SerialBusTarget::set_outdoor_voltage(const std::string &a, float v) {
    note(a); Serial.printf("[%s] voltage=%.1f V\n", a.c_str(), v);
}
void SerialBusTarget::set_outdoor_operation_odu_mode_text_sensor(const std::string &a, int v) {
    note(a); Serial.printf("[%s] odu_mode=%d\n", a.c_str(), v);
}
void SerialBusTarget::set_outdoor_operation_heatcool_text_sensor(const std::string &a, int v) {
    note(a); Serial.printf("[%s] heatcool=%d\n", a.c_str(), v);
}
