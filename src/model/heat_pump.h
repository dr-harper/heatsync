#ifndef HEATSYNC_MODEL_HEAT_PUMP_H
#define HEATSYNC_MODEL_HEAT_PUMP_H

#include "src/ha/ha_bridge.h"
#include "src/nasa/protocol_nasa.h"

#include <optional>
#include <string>
#include <cstdint>

// Domain model — typed accessors for the heat pump's indoor + outdoor
// units. Replaces the recurring pattern across the codebase:
//
//     std::string target;
//     for (const auto &a : haPtr->addresses()) {
//         if (esphome::samsung_ac::get_address_type(a) ==
//             esphome::samsung_ac::AddressType::Indoor && a.size() != 2) {
//             target = a; break;
//         }
//     }
//     if (target.empty()) { /* no indoor */ }
//     const LiveDeviceState *s = liveStateGet(target);
//     if (!s || std::isnan(s->tankTemp)) { /* no tank temp */ }
//     float tank = s->tankTemp;
//
// becomes:
//
//     auto indoor = heat_pump::current().primaryIndoor();
//     if (!indoor.exists()) return;       // no indoor seen
//     auto tank = indoor.tankTemp();
//     if (!tank) return;                  // tank temp not yet read
//     float t = *tank;
//
// Why std::optional rather than NaN sentinels: NaN propagates silently
// through arithmetic and string-formatting; std::optional forces the
// caller to acknowledge "this field might not be populated yet". For
// fields where NaN/sentinel checks were already enforced at call sites,
// this just moves the check into the type system.
//
// Why value types (IndoorUnit/OutdoorUnit) rather than refs/pointers:
// each accessor re-fetches the underlying LiveDeviceState pointer via
// liveStateGet(), so a stale value-type can't accidentally hold onto a
// stale snapshot of the bus state. The 6-char address string is the
// only state cached inside the value.
//
// Future-proofing: secondaryIndoor() / secondaryOutdoor() can be added
// for the F3/F4 second-bus work (multi-zone systems). For now the
// "primary" accessors match the existing single-unit code paths.

namespace heat_pump {

class IndoorUnit {
public:
    explicit IndoorUnit(std::string address = {}) : address_(std::move(address)) {}

    // Has this unit been seen on the bus at all?
    bool        exists() const { return !address_.empty(); }
    const char *address() const { return address_.c_str(); }

    // Sensor + setpoint reads. All return std::nullopt when the field
    // isn't yet populated (no live state, or NaN/sentinel value).
    std::optional<float> roomTemp() const;
    std::optional<float> targetTemp() const;
    std::optional<float> tankTemp() const;
    std::optional<float> dhwTarget() const;
    std::optional<bool>  dhwPower() const;
    std::optional<float> flowActual() const;
    std::optional<float> flowTarget() const;
    std::optional<float> waterLawOffset() const;
    std::optional<int>   valve3Way() const;     // 0 = heating loop, 1 = DHW tank

    // Publish a write request to this indoor unit. Returns true if the
    // request was queued; false if the unit has no protocol attached
    // (no bus connection yet) or no HaBridge is bound.
    //
    // ProtocolRequest is taken by non-const ref because the underlying
    // protocol_nasa API mutates it during serialisation (its signature
    // is fixed, can't be made const-correct from here).
    bool publish(esphome::samsung_ac::ProtocolRequest &req);

private:
    std::string address_;
};

class OutdoorUnit {
public:
    explicit OutdoorUnit(std::string address = {}) : address_(std::move(address)) {}

    bool        exists() const { return !address_.empty(); }
    const char *address() const { return address_.c_str(); }

    std::optional<float> outdoorTemp() const;
    std::optional<float> powerW() const;
    std::optional<int>   oduMode() const;       // 0..4: standby/cool/heat/dhw/defrost
    std::optional<float> compFreq() const;

private:
    std::string address_;
};

class HeatPump {
public:
    // Lookups walk haPtr->addresses() each call so the model stays in
    // sync with bus discovery (indoor/outdoor units appearing as packets
    // arrive). Cheap — typical address list is 2-3 entries.
    IndoorUnit  primaryIndoor() const;
    OutdoorUnit primaryOutdoor() const;

    bool ready() const;   // both primaries seen at least once
};

// Bind to the running HaBridge. Call once from samsung_controller.ino
// setup() before any consumer's tick() runs.
void setup(HaBridge &ha);

// Singleton accessor. Returns the HeatPump bound at setup; safe to call
// before setup (the returned HeatPump just reports !ready() / !exists()).
HeatPump &current();

}   // namespace heat_pump

#endif   // HEATSYNC_MODEL_HEAT_PUMP_H
