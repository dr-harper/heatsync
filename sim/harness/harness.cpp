// Runs the firmware's real virtual setpoint (src/heat/virtual_setpoint.cpp)
// on the laptop, against a simulated heat pump driven by sim/engine.py.
//
// The stand-ins in fakes/ replace the bus, BLE, MQTT and storage. Python
// sends one command per line on stdin and gets one JSON object per line
// on stdout:
//
//   boot <enabled> <desired|nan> <maxOffset> <source> <topic|->
//   step <ms> <indoor> <target> <room> <compHz> <writes> <fsvMin> <fsvMax> <bleC> <bleAgeMs>
//   desired <c>
//   enable <0|1>
//   mqtt <topic> <payload...>
//
// Every reply carries the writes the module made, its events, its status
// and the config as last saved (not the live copy), so a reboot (Python
// restarting this process) starts from what the device would have kept in
// NVS, and a change the module forgot to save is lost as it would be.

#include <Arduino.h>

#include "config.h"
#include "src/ble/ble_sensor.h"
#include "src/bus/bus.h"
#include "src/core/persistence.h"
#include "src/ha/ha_bridge.h"
#include "src/ha/live_state.h"
#include "src/ha/mqtt_client.h"
#include "src/heat/virtual_setpoint.h"
#include "src/hw/event_log.h"
#include "src/model/heat_pump.h"

#include <iostream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

namespace {

struct World {
    bool     indoor  = true;
    float    target  = NAN;
    float    room    = NAN;
    float    comp    = NAN;
    bool     writes  = true;
    float    fsvMin  = NAN;
    float    fsvMax  = NAN;
    float    bleC    = NAN;
    uint32_t bleAge  = 0;
};

struct Sub {
    std::string           topic;
    std::string           owner;
    mqtt::MessageCallback cb;
};

HvacConfig                   cfg;
HvacConfig                   persisted;   // what saveHvacConfig() last stored
HaBridge                     ha;
World                        world;
LiveDeviceState              live;
std::vector<float>           writes;
std::vector<std::string>     events;
std::map<std::string, float> haFields;
std::vector<Sub>             subs;

std::string num(float v) {
    if (std::isnan(v)) return "null";
    char b[32];
    std::snprintf(b, sizeof(b), "%.3f", v);
    return b;
}

std::string quoted(const std::string &s) {
    std::string out = "\"";
    for (char c : s) {
        if (c == '"' || c == '\\') { out += '\\'; out += c; }
        else if ((unsigned char)c < 0x20) out += ' ';
        else out += c;
    }
    return out + "\"";
}

float parseF(const std::string &s) {
    return (s == "nan" || s == "-") ? NAN : std::strtof(s.c_str(), nullptr);
}

void reply(bool ok) {
    auto st = virtual_setpoint::status();
    std::ostringstream o;
    o << "{\"ok\":" << (ok ? "true" : "false") << ",\"writes\":[";
    for (size_t i = 0; i < writes.size(); ++i) o << (i ? "," : "") << num(writes[i]);
    o << "],\"events\":[";
    for (size_t i = 0; i < events.size(); ++i) o << (i ? "," : "") << quoted(events[i]);
    o << "],\"status\":{\"state\":" << quoted(virtual_setpoint::stateText(st.state))
      << ",\"desiredC\":" << num(st.desiredC)
      << ",\"offsetC\":" << num(st.offsetC)
      << ",\"unitTargetC\":" << num(st.unitTargetC)
      << ",\"referenceC\":" << num(st.referenceC)
      << ",\"referenceAgeS\":" << st.referenceAgeS
      << ",\"referenceFrom\":" << quoted(st.referenceFrom)
      << ",\"controllerC\":" << num(st.controllerC)
      << ",\"compressorIdleS\":" << st.idleS
      << "},\"saved\":{\"enabled\":" << (persisted.vsEnabled ? "true" : "false")
      << ",\"desiredC\":" << num(persisted.vsDesiredC)
      << ",\"maxOffsetC\":" << num(persisted.vsMaxOffsetC)
      << ",\"source\":" << (int)persisted.vsSource
      << "},\"ha\":{";
    bool first = true;
    for (auto &kv : haFields) {
        o << (first ? "" : ",") << quoted(kv.first) << ":" << num(kv.second);
        first = false;
    }
    o << "}}";
    std::cout << o.str() << std::endl;
    writes.clear();
    events.clear();
}

}   // namespace

// ── The stand-ins' bodies ────────────────────────────────────────────────

bool getWritesEnabled() { return world.writes; }
void saveHvacConfig(const HvacConfig &c) { persisted = c; }

const LiveDeviceState *liveStateGet(const std::string &) {
    live.fsvHeatTargetMax    = world.fsvMax;
    live.fsvHeatTargetMaxSet = !std::isnan(world.fsvMax);
    live.fsvHeatTargetMin    = world.fsvMin;
    live.fsvHeatTargetMinSet = !std::isnan(world.fsvMin);
    return &live;
}

BleFreshSensor bleFreshest() {
    BleFreshSensor b{};
    b.found        = !std::isnan(world.bleC);
    b.temperatureC = world.bleC;
    b.ageMs        = world.bleAge;
    return b;
}

void evtLog(EvtLevel level, const char *fmt, ...) {
    char buf[256];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    events.push_back(std::string(level == EVT_WARN ? "warn: " : level == EVT_ERROR ? "error: " : "") + buf);
}

void HaBridge::publishFieldF(const std::string &, const char *field, float value, int) {
    haFields[field] = value;
}

namespace mqtt {
void subscribe(const String &topic, MessageCallback cb, const char *owner) {
    std::string who = owner ? owner : "";
    for (auto &s : subs) {
        if (s.topic == topic.c_str() && s.owner == who && !who.empty()) { s.cb = cb; return; }
    }
    subs.push_back({topic.c_str(), who, cb});
}
void unsubscribe(const String &topic, const char *owner) {
    std::string who = owner ? owner : "";
    for (auto it = subs.begin(); it != subs.end();) {
        if (it->topic == topic.c_str() && it->owner == who) it = subs.erase(it);
        else ++it;
    }
}
}   // namespace mqtt

namespace heat_pump {
bool IndoorUnit::exists() const { return world.indoor; }
std::optional<float> IndoorUnit::roomTemp() const {
    if (std::isnan(world.room)) return std::nullopt;
    return world.room;
}
std::optional<float> IndoorUnit::targetTemp() const {
    if (std::isnan(world.target)) return std::nullopt;
    return world.target;
}
bool IndoorUnit::publish(esphome::samsung_ac::ProtocolRequest &req) {
    // Queued, as on the device: whether it lands is the simulator's call.
    if (req.target_temp) writes.push_back(*req.target_temp);
    return true;
}
std::optional<float> OutdoorUnit::compFreq() const {
    if (std::isnan(world.comp)) return std::nullopt;
    return world.comp;
}
HeatPump &current() {
    static HeatPump hp;
    return hp;
}
}   // namespace heat_pump

// ── Command loop ─────────────────────────────────────────────────────────

int main() {
    std::string line;
    bool booted = false;
    while (std::getline(std::cin, line)) {
        std::istringstream in(line);
        std::string cmd;
        in >> cmd;
        if (cmd == "boot") {
            std::string en, des, mx, src, topic;
            in >> en >> des >> mx >> src >> topic;
            cfg.vsEnabled    = en == "1";
            cfg.vsDesiredC   = parseF(des);
            cfg.vsMaxOffsetC = parseF(mx);
            cfg.vsSource     = (uint8_t)std::atoi(src.c_str());
            std::snprintf(cfg.vsMqttTopic, sizeof(cfg.vsMqttTopic), "%s", topic == "-" ? "" : topic.c_str());
            persisted = cfg;          // booting from what NVS held
            virtual_setpoint::setup(cfg, ha);
            booted = true;
            reply(true);
        } else if (!booted) {
            std::cout << "{\"ok\":false,\"error\":\"boot first\"}" << std::endl;
        } else if (cmd == "step") {
            std::string ms, indoor, target, room, comp, wr, fmin, fmax, bc, bage;
            in >> ms >> indoor >> target >> room >> comp >> wr >> fmin >> fmax >> bc >> bage;
            sim::nowMs   = (uint32_t)std::strtoul(ms.c_str(), nullptr, 10);
            world.indoor = indoor == "1";
            world.target = parseF(target);
            world.room   = parseF(room);
            world.comp   = parseF(comp);
            world.writes = wr == "1";
            world.fsvMin = parseF(fmin);
            world.fsvMax = parseF(fmax);
            world.bleC   = parseF(bc);
            world.bleAge = (uint32_t)std::strtoul(bage.c_str(), nullptr, 10);
            virtual_setpoint::tick();
            reply(true);
        } else if (cmd == "desired") {
            std::string c;
            in >> c;
            reply(virtual_setpoint::setDesired(parseF(c)));
        } else if (cmd == "enable") {
            std::string v;
            in >> v;
            // As the web route does: change, save, then (un)subscribe.
            cfg.vsEnabled = v == "1";
            saveHvacConfig(cfg);
            virtual_setpoint::subscribe();
            reply(true);
        } else if (cmd == "mqtt") {
            std::string topic, payload;
            in >> topic;
            std::getline(in, payload);
            if (!payload.empty() && payload[0] == ' ') payload.erase(0, 1);
            bool heard = false;
            for (auto &s : subs) {
                if (s.topic == topic && s.cb) { s.cb(String(topic), String(payload)); heard = true; }
            }
            reply(heard);
        } else {
            std::cout << "{\"ok\":false,\"error\":\"unknown command\"}" << std::endl;
        }
    }
    return 0;
}
