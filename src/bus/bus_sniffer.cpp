#include "src/bus/bus_sniffer.h"
#include <cmath>
#include <cstring>
#include <map>
#include <set>

namespace {

constexpr size_t MAX_TUPLES = 256;
constexpr float  EPSILON    = 0.001f;

// Tuple key — F3/F4 added 2026-05-30 so a register that happens to be
// broadcast on both wires (e.g. 0x4203 TEMP_ROOM from the IDU on F1/F2
// *and* from the wired remote on F3/F4) keeps two distinct rows, with
// independent lastSeenMs / changes counters. Source address would
// already differ between the two in practice, but keying on bus too
// makes the separation explicit and survives the case where a future
// firmware happens to use the same source class on both wires.
struct Key {
    SnifferBus  bus;
    std::string source;
    uint16_t    msgNo;
    bool operator<(const Key &o) const {
        if (bus    != o.bus)    return bus    < o.bus;
        if (msgNo  != o.msgNo)  return msgNo  < o.msgNo;
        return source < o.source;
    }
};

std::map<Key, SnifferEntry> store;
uint32_t totalSamples = 0;

// Drop the entry with the oldest lastSeenMs to keep the map bounded.
void evictOldest() {
    if (store.empty()) return;
    auto victim = store.begin();
    for (auto it = store.begin(); it != store.end(); ++it) {
        if (it->second.lastSeenMs < victim->second.lastSeenMs) victim = it;
    }
    store.erase(victim);
}

// Subset of message numbers our parser exposes through dedicated
// MessageTarget callbacks. Kept in sync with the switch in
// src/nasa/protocol_nasa.cpp — any addition there should be reflected here
// so the UI's "hide well-known" filter stays accurate.
const std::set<uint16_t> WELL_KNOWN = {
    0x4000, // ENUM_in_operation_power
    0x4001, // ENUM_in_operation_mode
    0x4002, // ENUM_in_operation_mode_real
    0x4006, // ENUM_in_fan_mode
    0x4007, // ENUM_in_fan_mode_real
    0x4011, // ENUM_in_louver_hl_swing
    0x4038, // ENUM_in_state_humidity_percent
    0x4060, // ENUM_in_alt_mode
    0x4065, // ENUM_in_water_heater_power
    0x4066, // ENUM_in_water_heater_mode
    0x4111, // ENUM_in_operation_automatic_cleaning
    0x407e, // ENUM_in_louver_lr_swing
    0x4201, // VAR_in_temp_target_f
    0x4204, // VAR_in_temp_room_f
    0x4205, // VAR_in_temp_eva_in_f
    0x4206, // VAR_in_temp_eva_out_f
    0x4235, // VAR_in_temp_water_heater_target_f
    0x4247, // VAR_in_temp_water_outlet_target_f
    0x8204, // VAR_out_sensor_airout
};

} // namespace

void setupBusSniffer() {
    store.clear();
    totalSamples = 0;
}

void sniffRecord(SnifferBus bus, const std::string &source, uint16_t msgNo, float value) {
    if (std::isnan(value) || std::isinf(value)) return;

    Key key{bus, source, msgNo};
    auto it = store.find(key);
    uint32_t now = millis();

    if (it == store.end()) {
        if (store.size() >= MAX_TUPLES) evictOldest();
        SnifferEntry e{};
        e.bus           = bus;
        // Truncate-and-null-terminate. Real NASA addresses are
        // "xx.xx.xx" (8 chars); the buffer is 12 so we have headroom.
        // strncpy doesn't guarantee NUL on truncation — do it explicitly.
        std::strncpy(e.source, source.c_str(), sizeof(e.source) - 1);
        e.source[sizeof(e.source) - 1] = '\0';
        e.msgNo         = msgNo;
        e.value         = value;
        e.prevValue     = value;
        e.samples       = 1;
        e.changes       = 0;
        e.lastSeenMs    = now;
        e.lastChangedMs = now;
        store.emplace(key, std::move(e));
    } else {
        SnifferEntry &e = it->second;
        e.samples++;
        e.lastSeenMs = now;
        if (std::fabs(value - e.value) > EPSILON) {
            e.prevValue     = e.value;
            e.value         = value;
            e.changes++;
            e.lastChangedMs = now;
        }
    }
    totalSamples++;
}

// Legacy overload — existing F1/F2 call sites use this without
// specifying a bus. F3/F4 paths must call the typed overload above.
void sniffRecord(const std::string &source, uint16_t msgNo, float value) {
    sniffRecord(SnifferBus::F1F2, source, msgNo, value);
}

SnifferSnapshot sniffSnapshot() {
    SnifferSnapshot out;
    out.reserve(store.size());
    for (auto &kv : store) out.push_back(kv.second);
    return out;
}

uint32_t sniffTotalSamples() { return totalSamples; }
size_t   sniffTupleCount()   { return store.size(); }
bool     isWellKnownMessage(uint16_t msgNo) { return WELL_KNOWN.count(msgNo) > 0; }
