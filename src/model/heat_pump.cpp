#include "src/model/heat_pump.h"
#include "src/ha/live_state.h"

#include <cmath>

namespace heat_pump {

namespace {

HaBridge *haPtr = nullptr;
HeatPump instance;

// Address discovery helpers — walk the bridge's address book once per
// call. The bridge's address list is small (2-3 entries typically), so
// the linear scan is cheap. Centralising the "skip multi-byte broadcast
// addresses (size == 2)" check here means consumers don't have to
// remember that detail.
std::string findFirstAddress(esphome::samsung_ac::AddressType wanted) {
    if (!haPtr) return {};
    for (const auto &a : haPtr->addresses()) {
        if (esphome::samsung_ac::get_address_type(a) == wanted && a.size() != 2) {
            return a;
        }
    }
    return {};
}

// Read a float field via liveStateGet(addr), returning nullopt when
// either the state is missing or the field is NaN. Both checks together
// because every existing call site does both. Saves boilerplate at the
// accessor side.
std::optional<float> readFloat(const std::string &addr, float LiveDeviceState::*field) {
    if (addr.empty()) return std::nullopt;
    const LiveDeviceState *s = liveStateGet(addr);
    if (!s) return std::nullopt;
    float v = s->*field;
    if (std::isnan(v)) return std::nullopt;
    return v;
}

}   // namespace

void setup(HaBridge &ha) {
    haPtr = &ha;
}

HeatPump &current() {
    return instance;
}

// ─── HeatPump ─────────────────────────────────────────────────────────────

IndoorUnit HeatPump::primaryIndoor() const {
    return IndoorUnit(findFirstAddress(esphome::samsung_ac::AddressType::Indoor));
}

OutdoorUnit HeatPump::primaryOutdoor() const {
    return OutdoorUnit(findFirstAddress(esphome::samsung_ac::AddressType::Outdoor));
}

bool HeatPump::ready() const {
    return primaryIndoor().exists() && primaryOutdoor().exists();
}

// ─── IndoorUnit ───────────────────────────────────────────────────────────

std::optional<float> IndoorUnit::roomTemp()       const { return readFloat(address_, &LiveDeviceState::roomTemp); }
std::optional<float> IndoorUnit::targetTemp()     const { return readFloat(address_, &LiveDeviceState::targetTemp); }
std::optional<float> IndoorUnit::tankTemp()       const { return readFloat(address_, &LiveDeviceState::tankTemp); }
std::optional<float> IndoorUnit::dhwTarget()      const { return readFloat(address_, &LiveDeviceState::dhwTarget); }
std::optional<float> IndoorUnit::flowActual()     const { return readFloat(address_, &LiveDeviceState::flowActual); }
std::optional<float> IndoorUnit::flowTarget()     const { return readFloat(address_, &LiveDeviceState::flowTarget); }
std::optional<float> IndoorUnit::waterLawOffset() const { return readFloat(address_, &LiveDeviceState::waterLawOffset); }

std::optional<bool> IndoorUnit::dhwPower() const {
    if (address_.empty()) return std::nullopt;
    const LiveDeviceState *s = liveStateGet(address_);
    if (!s || !s->dhwPowerSet) return std::nullopt;
    return s->dhwPower;
}

std::optional<int> IndoorUnit::valve3Way() const {
    if (address_.empty()) return std::nullopt;
    const LiveDeviceState *s = liveStateGet(address_);
    if (!s || !s->valve3WaySet) return std::nullopt;
    return s->valve3Way;
}

bool IndoorUnit::publish(esphome::samsung_ac::ProtocolRequest &req) {
    if (address_.empty() || !haPtr) return false;
    auto *p = esphome::samsung_ac::get_protocol(address_);
    if (!p) return false;
    p->publish_request(haPtr, address_, req);
    return true;
}

// ─── OutdoorUnit ──────────────────────────────────────────────────────────

std::optional<float> OutdoorUnit::outdoorTemp() const { return readFloat(address_, &LiveDeviceState::outdoorTemp); }
std::optional<float> OutdoorUnit::powerW()      const { return readFloat(address_, &LiveDeviceState::powerW); }
std::optional<float> OutdoorUnit::compFreq()    const { return readFloat(address_, &LiveDeviceState::compFreq); }

std::optional<int> OutdoorUnit::oduMode() const {
    if (address_.empty()) return std::nullopt;
    const LiveDeviceState *s = liveStateGet(address_);
    if (!s || !s->oduModeSet) return std::nullopt;
    return s->oduMode;
}

}   // namespace heat_pump
