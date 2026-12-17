#include "src/ha/ha_bridge.h"
#include "src/heat/virtual_setpoint.h"
#include "src/ha/controller_id.h"
#include "src/ha/broadcast_address.h"
#include "src/ha/mqtt_client.h"
#include "src/bus/bus.h"
#include "src/ha/live_state.h"
#include "src/hw/event_log.h"
#include "src/nasa/samsung_error_codes.h"
#include "src/hw/status_led.h"
#include "src/diag/heap_watch.h"   // Phase RAII for heap attribution
#include "src/core/ota_state.h"    // suppress publishes during OTA upload
#include "src/nasa/conversions.h"
#include "src/nasa/protocol_nasa.h"
#include "src/ble/ble_sensor.h"
#include "src/analysis/baseline.h"
#include "src/analysis/dhw_model.h"
#include "src/analysis/heat_loss.h"
#include <cmath>

// ─── Compressor cycle counter ─────────────────────────────────────────────
// Track timestamps of the last few 0→1 compressor transitions in a tiny
// ring so we can answer "cycles in the last hour" cheaply. Used by the
// load-compensation tick to warn when our writes might be aggravating
// short-cycling.
static constexpr int      CYCLE_HIST_LEN  = 24;
static constexpr uint32_t CYCLE_WINDOW_MS = 60UL * 60UL * 1000UL;
static uint32_t cycleHist[CYCLE_HIST_LEN] = {0};
static int      cycleHistIdx = 0;

static void recordCompressorOn() {
    cycleHist[cycleHistIdx] = millis();
    cycleHistIdx = (cycleHistIdx + 1) % CYCLE_HIST_LEN;
}
int compressorCyclesLastHour() {
    uint32_t now = millis();
    int n = 0;
    for (int i = 0; i < CYCLE_HIST_LEN; i++) {
        if (cycleHist[i] && (now - cycleHist[i]) < CYCLE_WINDOW_MS) n++;
    }
    return n;
}

using esphome::samsung_ac::Mode;
using esphome::samsung_ac::FanMode;
using esphome::samsung_ac::AddressType;
using esphome::samsung_ac::get_address_type;
using esphome::samsung_ac::mode_to_str;
using esphome::samsung_ac::ProtocolRequest;
using esphome::samsung_ac::Protocol;
using esphome::samsung_ac::get_protocol;

// ─── Setup ─────────────────────────────────────────────────────────────────

void HaBridge::setup(const HvacConfig &cfg) {
    topicPrefix_   = cfg.mqttTopicPrefix;
    haPrefix_      = cfg.haDiscoveryPrefix;
    controllerId_  = ha::controllerIdFromTag(cfg.mqttDeviceTag).c_str();
    haEnabled_     = cfg.haEnabled;
    writesEnabled_ = cfg.writesEnabled;
    glycolPercent_ = cfg.glycolPercent;

    // Register subscriptions at SETUP time, not inside onMqttConnected.
    // The mqtt client's attemptConnect replays the subscriptions[] list
    // before firing connect callbacks AND only flips state==Connected
    // after them — so any mqtt::subscribe() invoked from a callback
    // pushes to the list but skips the actual client.subscribe() (gated
    // on isConnected()), meaning the broker never sees the subscription
    // until the next reconnect's replay loop catches it. Registering
    // here puts the entries in the list before the first connect, so
    // the replay subscribes them every time. This is what made writes
    // from HA silently drop on a steady-state boot.
    //
    // Runs again when the config is saved, so it drops whatever the new
    // settings no longer call for.
    static const char *const OWNER = "ha";
    String commandTopic = (haEnabled_ && writesEnabled_) ? topicPrefix_ + "/+/set/+" : String();
    String statusTopic  = haEnabled_ ? haPrefix_ + "/status" : String();
    if (commandTopic_.length() && commandTopic_ != commandTopic) mqtt::unsubscribe(commandTopic_, OWNER);
    if (statusTopic_.length() && statusTopic_ != statusTopic) mqtt::unsubscribe(statusTopic_, OWNER);
    commandTopic_ = commandTopic;
    statusTopic_  = statusTopic;

    if (haEnabled_ && writesEnabled_) {
        String pattern = commandTopic;
        mqtt::subscribe(pattern,
            [this](const String &t, const String &p) { handleCommand(t, p); }, OWNER);
        Serial.printf("[ha] subscribed to commands: %s\n", pattern.c_str());
    }
    if (haEnabled_) {
        String haStatusTopic = statusTopic;
        mqtt::subscribe(haStatusTopic, [this](const String &, const String &p) {
            haStatus_ = p;
            haStatusAtMs_ = millis();
            Serial.printf("[ha] homeassistant/status = %s\n", p.c_str());
        }, OWNER);
    }
}

void HaBridge::onMqttConnected() {
    if (!haEnabled_) return;
    heapWatch::Phase _hp("ha::discoveryFlood");
    discoveredAddresses_.clear();
    for (const auto &a : addresses()) maybePublishDiscovery(a);
}

void HaBridge::subscribeCommands() {
    // Retained for header compatibility; the real subscribe happens
    // in setup() now (see comment there for the rationale).
}

// ─── Helpers ──────────────────────────────────────────────────────────────

String HaBridge::safeId(const std::string &address) {
    String s = address.c_str();
    s.replace('.', '_');
    return s;
}

String HaBridge::stateTopic(const std::string &address, const char *field) const {
    String t = topicPrefix_;
    t += '/';
    t += address.c_str();
    t += '/';
    t += field;
    return t;
}

String HaBridge::commandTopic(const std::string &address, const char *field) const {
    String t = topicPrefix_;
    t += '/';
    t += address.c_str();
    t += "/set/";
    t += field;
    return t;
}

// ─── publish_data: NASA encoder hands us a fully-formed frame ─────────────

void HaBridge::publish_data(uint8_t id, std::vector<uint8_t> &&data) {
    SerialBusTarget::publish_data(id, std::vector<uint8_t>(data));
    transmitBytes(data.data(), data.size());
}

// ─── Inbound command dispatch ─────────────────────────────────────────────

void HaBridge::handleCommand(const String &topic, const String &payload) {
    // Expected: <prefix>/<addr>/set/<field>
    int first = topic.indexOf('/');
    int set   = topic.indexOf("/set/");
    if (first < 0 || set < 0 || set < first) return;
    String addr  = topic.substring(first + 1, set);
    String field = topic.substring(set + 5);

    Serial.printf("[cmd] %s/%s = %s\n", addr.c_str(), field.c_str(), payload.c_str());
    dispatchSet(addr.c_str(), field, payload);
}

void HaBridge::dispatchSet(const std::string &address, const String &field, const String &payload) {
    if (!writesEnabled_) {
        Serial.println(F("[cmd] writes disabled — dropping"));
        return;
    }

    ProtocolRequest req;
    if (field == "mode") {
        if (payload == "off") {
            req.power = false;
        } else {
            req.power = true;
            if      (payload == "heat")     req.mode = Mode::Heat;
            else if (payload == "cool")     req.mode = Mode::Cool;
            else if (payload == "auto")     req.mode = Mode::Auto;
            else if (payload == "dry")      req.mode = Mode::Dry;
            else if (payload == "fan_only") req.mode = Mode::Fan;
            else { Serial.printf("[cmd] unknown mode '%s'\n", payload.c_str()); return; }
        }
    } else if (field == "temperature") {
        float t = payload.toFloat();
        if (t < 5 || t > 35) {
            Serial.printf("[cmd] target temp out of range: %.1f\n", t);
            return;
        }
        // With the virtual setpoint on, HA's target is the reference
        // room's: it writes desired + offset itself.
        if (virtual_setpoint::enabled()) {
            if (!virtual_setpoint::setDesired(t))
                Serial.printf("[cmd] virtual setpoint refused %.1f\n", t);
            return;
        }
        req.target_temp = t;
    } else if (field == "fan_mode") {
        if      (payload == "auto")   req.fan_mode = FanMode::Auto;
        else if (payload == "low")    req.fan_mode = FanMode::Low;
        else if (payload == "medium") req.fan_mode = FanMode::Mid;
        else if (payload == "high")   req.fan_mode = FanMode::High;
        else { Serial.printf("[cmd] unknown fan mode '%s'\n", payload.c_str()); return; }
    } else if (field == "dhw_power" || field == "water_heater") {
        bool on = (payload == "ON" || payload == "on" || payload == "1" || payload == "true");
        req.water_heater_power = on;
    } else if (field == "dhw_target") {
        float t = payload.toFloat();
        if (t < 30 || t > 65) {
            Serial.printf("[cmd] dhw_target out of range: %.1f\n", t);
            return;
        }
        req.target_water_temp = t;
    } else if (field == "dhw_mode") {
        using esphome::samsung_ac::WaterHeaterMode;
        if      (payload == "eco")      req.waterheatermode = WaterHeaterMode::Eco;
        else if (payload == "standard") req.waterheatermode = WaterHeaterMode::Standard;
        else if (payload == "power")    req.waterheatermode = WaterHeaterMode::Power;
        else if (payload == "force")    req.waterheatermode = WaterHeaterMode::Force;
        else { Serial.printf("[cmd] unknown dhw mode '%s'\n", payload.c_str()); return; }
    } else if (field == "water_law_offset") {
        float v = payload.toFloat();
        if (v < -5 || v > 5) {
            Serial.printf("[cmd] water_law_offset out of range: %.1f\n", v);
            return;
        }
        req.water_law_offset = v;
    } else if (field == "quiet_mode") {
        bool on = (payload == "ON" || payload == "on" || payload == "1" || payload == "true");
        req.quiet_mode = on;
    } else if (field == "flow_target") {
        float v = payload.toFloat();
        if (v < 15 || v > 65) {
            Serial.printf("[cmd] flow_target out of range: %.1f\n", v);
            return;
        }
        req.water_outlet_target = v;
    } else {
        Serial.printf("[cmd] unknown field '%s'\n", field.c_str());
        return;
    }

    Protocol *p = get_protocol(address);
    if (!p) { Serial.println(F("[cmd] no protocol for address")); return; }
    p->publish_request(this, address, req);
}

void HaBridge::publishField(const std::string &address, const char *field, const char *value) {
    if (!mqtt::isConnected()) return;
    // Suppress publishes during a baseline capture — keeps MQTT TX
    // off the radio while we measure idle-state chip temp. The broker
    // connection stays alive (LWT remains "online" so HA doesn't see
    // us drop), we just don't push state updates for the 10 min.
    if (baseline::isActive()) return;
    // Same gate during an OTA upload — frees the heap that the
    // streaming firmware download + Update.write() need.
    if (ota_state::inProgress()) return;
    // Build the topic into a stack buffer rather than via stateTopic
    // (which constructs a temp String with 4 += operations). publishField
    // is called dozens of times per second during bus-decode; the topic
    // alloc was a big contributor to the boot-time heap pressure
    // tracked by heap_watch on 2026-06-08.
    char topic[96];
    snprintf(topic, sizeof(topic), "%s/%s/%s",
             topicPrefix_.c_str(), address.c_str(), field);
    mqtt::publish(topic, value, true);
}

// String overload retained for callers we haven't migrated yet —
// routes through .c_str() so we don't double-up on allocations.
void HaBridge::publishField(const std::string &address, const char *field, const String &value) {
    publishField(address, field, value.c_str());
}

void HaBridge::publishFieldF(const std::string &address, const char *field,
                              float v, int decimals) {
    char buf[16];
    snprintf(buf, sizeof(buf), "%.*f", decimals, (double)v);
    publishField(address, field, buf);
}

void HaBridge::publishFieldI(const std::string &address, const char *field, int v) {
    char buf[16];
    snprintf(buf, sizeof(buf), "%d", v);
    publishField(address, field, buf);
}

void HaBridge::publishEvent(const std::string &address, const char *event_type,
                             const char *extra_json) {
    if (!mqtt::isConnected()) return;
    // Match publishField's gates for consistency — baseline capture
    // and OTA both suppress MQTT TX to protect their measurement /
    // heap respectively.
    if (baseline::isActive())    return;
    if (ota_state::inProgress()) return;

    char topic[96];
    snprintf(topic, sizeof(topic), "%s/%s/event",
             topicPrefix_.c_str(), address.c_str());

    // Envelope: {"event_type": "...", "ts_ms": ..., <extra>}
    // ts_ms is millis()-based (uptime), NOT wall-clock — HA gets
    // its own timestamp from receipt time. This one is here for
    // cross-correlation with the on-device state timeline.
    char body[192];
    int n;
    if (extra_json && *extra_json) {
        n = snprintf(body, sizeof(body),
                     "{\"event_type\":\"%s\",\"ts_ms\":%lu,%s}",
                     event_type, (unsigned long)millis(), extra_json);
    } else {
        n = snprintf(body, sizeof(body),
                     "{\"event_type\":\"%s\",\"ts_ms\":%lu}",
                     event_type, (unsigned long)millis());
    }
    if (n <= 0 || n >= (int)sizeof(body)) return;
    // retained=false — the whole point of the event topic
    mqtt::publish(topic, body, false);
}

// ─── BLE sensors → HA ─────────────────────────────────────────────────────
// Paired BLE sensors (Xiaomi ATC / BTHome v2 / Govee) get exposed as
// extra entities on the HeatSync HA device, NOT as their own separate
// devices. Reasoning: they're part of the HeatSync ecosystem (paired via
// the device, room-temp injected onto the NASA bus) and the user wants
// "one HeatSync device card" in HA with all the entities under it.
//
// Per paired sensor, we publish:
//   • temperature    (°C, device_class=temperature)
//   • humidity       (%,  device_class=humidity)         — when supported
//   • battery        (%,  device_class=battery)          — when supported
//   • signal_strength (dBm, device_class=signal_strength)
//
// Entity names use the sensor's friendly name ("Living Room") so they
// read as "Living Room temperature" / "Living Room humidity" in HA.
//
// MAC colons → underscores for topic safety. State topic shape:
//   <prefix>/ble/<mac-safe>/<field>
//
// Called periodically from samsung_controller.ino (every ~30 s). The
// discoveredBleMacs_ set deduplicates discovery emission so we only
// publish the config payload once per sensor; state values get
// republished every call so HA sees fresh data.

static String bleMacSafe(const std::string &mac) {
    String s = mac.c_str();
    s.replace(':', '_');
    return s;
}

void HaBridge::publishBleSensors() {
    if (!haEnabled_ || !mqtt::isConnected()) return;

    const String &controllerId = controllerId_;
    String availTopic   = topicPrefix_ + "/_ctl/availability";

    auto sensors = bleSensors();
    for (const auto &s : sensors) {
        if (!s.paired) continue;  // only expose sensors the user explicitly paired

        String macSafe = bleMacSafe(s.mac);
        String stateBase = topicPrefix_ + "/ble/" + macSafe;
        String friendlyName = s.name.empty() ? String(s.mac.c_str()) : String(s.name.c_str());

        bool needDiscovery = !discoveredBleMacs_.count(s.mac);

        // Reusable device block — same identifiers as the heat-pump entities,
        // so HA links every sensor to the "HeatSync" device card.
        auto deviceBlock = [&]() {
            String d = "\"device\":{\"identifiers\":[\"" + controllerId + "\"]";
            d += ",\"name\":\"HeatSync\",\"manufacturer\":\"Samsung\",\"model\":\"NASA HP\"}";
            return d;
        };

        auto discover = [&](const char *field, const char *fieldLabel,
                            const char *unit, const char *deviceClass) {
            String topic = haPrefix_ + "/sensor/" + controllerId + "_ble_" + macSafe + "_" + field + "/config";
            String p = "{";
            p += "\"name\":\""; p += friendlyName; p += ' '; p += fieldLabel; p += "\",";
            p += "\"unique_id\":\"" + controllerId + "_ble_" + macSafe + "_" + field + "\",";
            p += "\"availability_topic\":\"" + availTopic + "\",";
            p += "\"state_topic\":\""; p += stateBase; p += '/'; p += field; p += "\",";
            if (unit && *unit) { p += "\"unit_of_measurement\":\""; p += unit; p += "\","; }
            if (deviceClass && *deviceClass) {
                p += "\"device_class\":\""; p += deviceClass; p += "\",";
            }
            p += "\"state_class\":\"measurement\",";
            p += deviceBlock();
            p += "}";
            mqtt::publish(topic, p, true);
        };

        if (needDiscovery) {
            discover("temperature", "temperature", "°C", "temperature");
            if (!std::isnan(s.humidity))
                discover("humidity", "humidity", "%", "humidity");
            if (!std::isnan(s.battery))
                discover("battery", "battery", "%", "battery");
            discover("signal", "signal", "dBm", "signal_strength");
            discoveredBleMacs_.insert(s.mac);
            EVT_I("ble · HA discovery published for %s (%s)", s.name.c_str(), s.mac.c_str());
        }

        // State values — republish every tick so HA sees fresh data.
        if (!std::isnan(s.temperatureC))
            mqtt::publish(stateBase + "/temperature", String(s.temperatureC, 1), true);
        if (!std::isnan(s.humidity))
            mqtt::publish(stateBase + "/humidity",    String(s.humidity, 0),    true);
        if (!std::isnan(s.battery))
            mqtt::publish(stateBase + "/battery",     String(s.battery, 0),     true);
        mqtt::publish(stateBase + "/signal", String((int)s.rssi), true);
    }
}

// ─── Slow derived metrics → MQTT ─────────────────────────────────────────
// Cylinder volume, standing-loss UA, building heat-loss U, last DHW
// reheat duration. Published every ~30 s from the main loop (alongside
// publishBleSensors / publishDiagnostics) so HA's sensors stay live
// without each estimator having to know about MQTT.

void HaBridge::publishDhwModelSensors() {
    if (!haEnabled_ || !mqtt::isConnected()) return;
    if (baseline::isActive()) return;

    // Find first indoor address. All these sensors hang off the
    // indoor unit's topic — that's where the climate + DHW entities
    // already live, so HA groups them cleanly under one device card.
    std::string indoor;
    for (const auto &addr : addresses()) {
        if (get_address_type(addr) == AddressType::Indoor && addr.size() != 2) {
            indoor = addr;
            break;
        }
    }
    if (indoor.empty()) return;

    auto dhw = dhw_model::status();
    if (!std::isnan(dhw.volumeL)) {
        publishFieldF(indoor, "cylinder_volume", dhw.volumeL, 0);
    }
    if (!std::isnan(dhw.standingLossWperK)) {
        publishFieldF(indoor, "cylinder_loss", dhw.standingLossWperK, 2);
    }
    if (!std::isnan(dhw.lastCycleDurationMin)) {
        publishFieldF(indoor, "dhw_last_duration", dhw.lastCycleDurationMin, 1);
    }

    HeatLossSnapshot hl = heatLossGetSnapshot();
    if (hl.ready && !std::isnan(hl.U_WperK)) {
        publishFieldF(indoor, "building_ua", hl.U_WperK, 1);
    }

    // Backup + booster heater accumulators. Two roles here:
    //   1. Advance the accumulator if either heater is currently on
    //      (long spells don't lose their heat between OFF edges).
    //   2. Publish the total_increasing sensors so HA's Energy
    //      dashboard picks them up. Published even when heater is
    //      off (state = last-known total, unchanged since last off).
    LiveDeviceState &si = liveStateFor(indoor);
    if (si.backupHeater  && si.backupLastAccumMs  != 0) accumulateHeaterOnTime(si, false);
    if (si.boosterHeater && si.boosterLastAccumMs != 0) accumulateHeaterOnTime(si, true);
    publishFieldF(indoor, "backup_heater_energy_kwh",  si.backupSessionKwh, 3);
    publishFieldF(indoor, "backup_heater_runtime_h",   si.backupSessionSec / 3600.0f, 3);
    publishFieldF(indoor, "booster_heater_energy_kwh", si.boosterSessionKwh, 3);
    publishFieldF(indoor, "booster_heater_runtime_h",  si.boosterSessionSec / 3600.0f, 3);
}

// ─── Diagnostics → MQTT ──────────────────────────────────────────────────
// Forensic telemetry for "MQTT alive but HTTP dead" failure mode. The
// trick is: if WebServer hangs, /api/diagnose can't tell us anything;
// but MQTT keeps publishing from the main loop. So we duplicate the
// most-important diagnostic signals onto MQTT topics. When the device
// goes dead next, just check these topics:
//   loop_per_sec stuck at 0     → main loop blocked (a tick is wedged)
//   loop_per_sec OK but flatlining http_requests → WebServer task hung
//   longest_block_ms huge       → something in the loop took ages
//   heap_largest crashing       → fragmentation
//   heap_free shrinking         → leak

extern volatile uint32_t loopCounter;          // samsung_controller.ino
extern volatile uint32_t longestLoopBlockMs;   // samsung_controller.ino
extern volatile uint32_t httpReqCount;         // src/web/web_server.cpp

void HaBridge::publishDiagnostics() {
    if (!haEnabled_ || !mqtt::isConnected()) return;

    String base = topicPrefix_ + "/_diag/";

    // Heap snapshot
    mqtt::publish(base + "heap_free",    String((unsigned long)ESP.getFreeHeap()),    true);
    mqtt::publish(base + "heap_largest", String((unsigned long)ESP.getMaxAllocHeap()), true);

    // Main-loop rate (computed across the window since last call)
    static uint32_t lastTickMs = 0;
    static uint32_t lastLoopCount = 0;
    uint32_t now = millis();
    if (lastTickMs > 0) {
        uint32_t elapsedMs = now - lastTickMs;
        uint32_t loops = loopCounter - lastLoopCount;
        uint32_t loopsPerSec = elapsedMs > 0 ? (loops * 1000UL) / elapsedMs : 0;
        mqtt::publish(base + "loop_per_sec",     String(loopsPerSec),              true);
        mqtt::publish(base + "longest_block_ms", String((unsigned long)longestLoopBlockMs), true);
        longestLoopBlockMs = 0;  // reset for the next window
    }
    lastTickMs = now;
    lastLoopCount = loopCounter;

    // Rolling HTTP-request count. HA's MQTT integration can turn this
    // into a per-minute delta via a derivative sensor; the absolute
    // number going flat while loop_per_sec stays high = WebServer hung.
    mqtt::publish(base + "http_requests", String((unsigned long)httpReqCount), true);

    // ESP32-PICO-D4 internal die-temperature sensor. Absolute reading is
    // ±5 °C uncalibrated (Espressif's spec), so it's no replacement for
    // an external probe — but it's a very accurate signal for *relative
    // changes* (trends), which is the actual safeguard we want: detect
    // the cabinet warming up because of nearby hot pipes / electronics,
    // or the device itself drawing too much from a marginal regulator.
    // Typical idle: ~35-50 °C. >70 °C is worth investigating; the chip's
    // hardware thermal shutdown is at 110 °C.
    float chipC = temperatureRead();
    if (!std::isnan(chipC)) {
        mqtt::publish(base + "chip_temp_c", String(chipC, 1), true);
    }
}

// ─── DHW schedule MQTT exposure ────────────────────────────────────────
// Publishes the schedule decision so Home Assistant can render the
// "next scheduled slot" without polling the device's HTTP API. Topic
// layout sits under <prefix>/_sched/ so HA's discovery (below) can
// pick them up.
//
// Topics:
//   <prefix>/_sched/dhw_mode             — "tariff" / "carbon" / "efficiency"
//   <prefix>/_sched/dhw_enabled          — "on" / "off"
//   <prefix>/_sched/dhw_active           — "on" if currently in preferred window
//   <prefix>/_sched/dhw_window_start     — ISO 8601 timestamp or empty
//   <prefix>/_sched/dhw_window_end       — ISO 8601 timestamp or empty
//   <prefix>/_sched/dhw_status           — human-readable, e.g. "efficiency · charge to full"
//
// Discovery payloads are published the first time we hit this method
// (gated by s_schedDiscoveryDone) so the entities appear in HA
// automatically. retained=true on all topics so a restart of HA still
// has the right state.
static bool s_schedDiscoveryDone = false;

void HaBridge::publishDhwSchedule(uint8_t mode, bool enabled,
                                  uint32_t windowStartEpoch,
                                  uint32_t windowEndEpoch,
                                  bool insideWindow,
                                  const char *statusText) {
    if (!haEnabled_ || !mqtt::isConnected()) return;
    if (baseline::isActive()) return;  // quiet during calibration

    String base = topicPrefix_ + "/_sched/";

    // Mode string
    const char *modeStr = (mode == 2) ? "efficiency"
                       : (mode == 1) ? "carbon"
                       :                "tariff";
    mqtt::publish(base + "dhw_mode",    String(modeStr),                       true);
    mqtt::publish(base + "dhw_enabled", String(enabled ? "on" : "off"),        true);
    mqtt::publish(base + "dhw_active",  String(insideWindow ? "on" : "off"),   true);
    mqtt::publish(base + "dhw_status",  String(statusText ? statusText : ""),  true);

    auto isoFor = [](uint32_t epoch) -> String {
        if (epoch == 0) return String("");
        char buf[32];
        time_t t = (time_t)epoch;
        struct tm tmv;
        gmtime_r(&t, &tmv);
        strftime(buf, sizeof(buf), "%Y-%m-%dT%H:%M:%SZ", &tmv);
        return String(buf);
    };
    mqtt::publish(base + "dhw_window_start", isoFor(windowStartEpoch), true);
    mqtt::publish(base + "dhw_window_end",   isoFor(windowEndEpoch),   true);

    if (s_schedDiscoveryDone) return;

    // ── HA auto-discovery for the four entities ──
    // All attached to the existing HeatSync device via shared
    // device.identifiers[]. Same controllerId used by maybePublishDiscovery.
    const String &controllerId = controllerId_;
    String availTopic = topicPrefix_ + "/_ctl/availability";

    auto deviceBlock = [&]() {
        String d = "\"device\":{\"identifiers\":[\"" + controllerId + "\"]}";
        return d;
    };

    // Mode (text sensor)
    {
        String topic = haPrefix_ + "/sensor/" + controllerId + "_dhw_mode/config";
        String p = "{";
        p += "\"name\":\"DHW schedule mode\",";
        p += "\"unique_id\":\"" + controllerId + "_dhw_mode\",";
        p += "\"state_topic\":\"" + base + "dhw_mode\",";
        p += "\"availability_topic\":\"" + availTopic + "\",";
        p += "\"icon\":\"mdi:water-thermometer\",";
        p += "\"entity_category\":\"diagnostic\",";
        p += deviceBlock() + "}";
        mqtt::publish(topic, p, true);
    }
    // Active (binary sensor)
    {
        String topic = haPrefix_ + "/binary_sensor/" + controllerId + "_dhw_active/config";
        String p = "{";
        p += "\"name\":\"DHW schedule active\",";
        p += "\"unique_id\":\"" + controllerId + "_dhw_active\",";
        p += "\"state_topic\":\"" + base + "dhw_active\",";
        p += "\"payload_on\":\"on\",\"payload_off\":\"off\",";
        p += "\"availability_topic\":\"" + availTopic + "\",";
        p += "\"icon\":\"mdi:clock-check\",";
        p += deviceBlock() + "}";
        mqtt::publish(topic, p, true);
    }
    // Window start (timestamp)
    {
        String topic = haPrefix_ + "/sensor/" + controllerId + "_dhw_window_start/config";
        String p = "{";
        p += "\"name\":\"DHW next window start\",";
        p += "\"unique_id\":\"" + controllerId + "_dhw_window_start\",";
        p += "\"state_topic\":\"" + base + "dhw_window_start\",";
        p += "\"device_class\":\"timestamp\",";
        p += "\"availability_topic\":\"" + availTopic + "\",";
        p += "\"entity_category\":\"diagnostic\",";
        p += deviceBlock() + "}";
        mqtt::publish(topic, p, true);
    }
    // Window end (timestamp)
    {
        String topic = haPrefix_ + "/sensor/" + controllerId + "_dhw_window_end/config";
        String p = "{";
        p += "\"name\":\"DHW next window end\",";
        p += "\"unique_id\":\"" + controllerId + "_dhw_window_end\",";
        p += "\"state_topic\":\"" + base + "dhw_window_end\",";
        p += "\"device_class\":\"timestamp\",";
        p += "\"availability_topic\":\"" + availTopic + "\",";
        p += "\"entity_category\":\"diagnostic\",";
        p += deviceBlock() + "}";
        mqtt::publish(topic, p, true);
    }

    s_schedDiscoveryDone = true;
    EVT_I("ha · DHW schedule discovery published");
}

// ─── Discovery ────────────────────────────────────────────────────────────

void HaBridge::maybePublishDiscovery(const std::string &address) {
    if (!haEnabled_ || !mqtt::isConnected()) return;
    // Filter NASA segment-broadcast addresses (XX.ff.ff) — they
    // aren't real devices, see src/ha/broadcast_address.h for why.
    if (ha::isBroadcastAddress(address)) return;
    if (discoveredAddresses_.count(address)) return;
    heapWatch::Phase _hp("ha::publishDiscovery");

    AddressType at = get_address_type(address);
    const String sid    = safeId(address);
    const String avail  = topicPrefix_ + "/_ctl/availability";
    const String &cid   = controllerId_;
    const String devId  = cid + "_" + sid;

    // Enrich the HA model string with rated capacity once we've seen it.
    float ratedKw = NAN;
    for (const auto &addr : addresses()) {
        const LiveDeviceState *st = liveStateGet(addr);
        if (st && !std::isnan(st->productCapaKw)) { ratedKw = st->productCapaKw; break; }
    }

    // ─── Fixed-buffer discovery emitter ─────────────────────────────
    // Refactored 2026-06-08 from String t; String p; p += ... patterns
    // (40+ calls of the sensor/bsensor lambdas + 5 big payloads × ~15
    // String += each = ~700 heap allocations during the boot flood).
    // The OOM crash earlier in the day was driven by this pattern.
    //
    // Now: two stack-allocated char buffers (1 KB payload + 160 B
    // topic), reused across every entity. snprintf into them, single
    // mqtt::publish call. Zero String allocations after the const
    // initialisers above. Each entity's JSON output is byte-identical
    // to the pre-refactor version (validated against
    // tools/snapshot-discovery before committing).
    char topic  [160];
    char payload[1024];
    size_t pos = 0;

    auto setTopic = [&](const char *fmt, ...) {
        va_list ap; va_start(ap, fmt);
        vsnprintf(topic, sizeof(topic), fmt, ap);
        va_end(ap);
    };
    auto resetP = [&]() { pos = 0; payload[0] = '\0'; };
    auto appendP = [&](const char *fmt, ...) {
        if (pos >= sizeof(payload) - 1) return;
        va_list ap; va_start(ap, fmt);
        int n = vsnprintf(payload + pos, sizeof(payload) - pos, fmt, ap);
        va_end(ap);
        if (n > 0 && (size_t)n < sizeof(payload) - pos) pos += n;
    };
    // Appends the trailing "device":{...} object that every discovery
    // payload ends with. Always inserts a leading comma if the payload
    // isn't empty (it's never empty at call sites — there's always at
    // least the opening "{").
    auto appendDeviceBlock = [&]() {
        if (std::isnan(ratedKw)) {
            appendP("\"device\":{\"identifiers\":[\"%s\"],"
                    "\"name\":\"HeatSync\",\"manufacturer\":\"Samsung\","
                    "\"model\":\"NASA HP\"}", cid.c_str());
        } else {
            appendP("\"device\":{\"identifiers\":[\"%s\"],"
                    "\"name\":\"HeatSync\",\"manufacturer\":\"Samsung\","
                    "\"model\":\"NASA HP %.0f kW\"}",
                    cid.c_str(), (double)ratedKw);
        }
    };
    auto send = [&]() {
        payload[pos] = '\0';
        mqtt::publish(topic, payload, true);
    };
    // Helper for the topicPrefix_ + "/" + address + "/" + field
    // pattern. Returns the address+field tail as a fresh String;
    // call sites embed via %s. The String alloc is unavoidable
    // here (PubSubClient wants a C string), but it's one alloc not
    // one-per-field-as-before. Use sparingly — usually we can hand
    // the address.c_str() + field literals directly to snprintf.
    const char *tp = topicPrefix_.c_str();
    const char *hp = haPrefix_.c_str();
    const char *addr_c = address.c_str();
    const char *dev_c  = devId.c_str();
    const char *av_c   = avail.c_str();

    if (at == AddressType::Indoor) {
        // Climate entity
        // Auto-bound the temperature slider using the firmware's
        // reported FSV_1041/1042 (heating room-target min/max) when
        // we've seen them. Falls back to 16..30 defaults on units
        // where the bounds haven't arrived yet (they land after the
        // first FSV poll cycle; we re-emit discovery on the
        // transition — see the 0x4250/4251/424E/424F handlers).
        const LiveDeviceState *stBounds = liveStateGet(address);
        float climateMin = 16.0f, climateMax = 30.0f;
        if (stBounds && stBounds->fsvHeatTargetMinSet && !std::isnan(stBounds->fsvHeatTargetMin))
            climateMin = stBounds->fsvHeatTargetMin;
        if (stBounds && stBounds->fsvHeatTargetMaxSet && !std::isnan(stBounds->fsvHeatTargetMax))
            climateMax = stBounds->fsvHeatTargetMax;

        setTopic("%s/climate/%s/config", hp, dev_c);
        resetP();
        appendP("{\"name\":\"Heat pump\","
                "\"unique_id\":\"%s_climate\","
                "\"availability_topic\":\"%s\","
                "\"payload_available\":\"online\","
                "\"payload_not_available\":\"offline\","
                "\"mode_state_topic\":\"%s/%s/mode\","
                "\"temperature_state_topic\":\"%s/%s/target_temp\","
                "\"current_temperature_topic\":\"%s/%s/room_temp\","
                "\"fan_mode_state_topic\":\"%s/%s/fan_mode\",",
                dev_c, av_c,
                tp, addr_c, tp, addr_c, tp, addr_c, tp, addr_c);
        if (writesEnabled_) {
            appendP("\"mode_command_topic\":\"%s/%s/set/mode\","
                    "\"temperature_command_topic\":\"%s/%s/set/temperature\","
                    "\"fan_mode_command_topic\":\"%s/%s/set/fan_mode\",",
                    tp, addr_c, tp, addr_c, tp, addr_c);
        }
        appendP("\"modes\":[\"off\",\"heat\",\"cool\",\"auto\",\"dry\",\"fan_only\"],"
                "\"fan_modes\":[\"auto\",\"low\",\"medium\",\"high\"],"
                "\"min_temp\":%.1f,\"max_temp\":%.1f,\"temp_step\":0.5,"
                "\"temperature_unit\":\"C\",",
                (double)climateMin, (double)climateMax);
        appendDeviceBlock();
        appendP("}");
        send();

        // water_heater entity for DHW
        setTopic("%s/water_heater/%s/config", hp, dev_c);
        resetP();
        appendP("{\"name\":\"Hot water\","
                "\"unique_id\":\"%s_dhw\","
                "\"availability_topic\":\"%s\","
                "\"current_temperature_topic\":\"%s/%s/tank_temp\","
                "\"temperature_state_topic\":\"%s/%s/dhw_target\","
                "\"mode_state_topic\":\"%s/%s/dhw_mode\","
                "\"power_state_topic\":\"%s/%s/water_heater\",",
                dev_c, av_c,
                tp, addr_c, tp, addr_c, tp, addr_c, tp, addr_c);
        if (writesEnabled_) {
            appendP("\"temperature_command_topic\":\"%s/%s/set/dhw_target\","
                    "\"mode_command_topic\":\"%s/%s/set/dhw_mode\","
                    "\"power_command_topic\":\"%s/%s/set/dhw_power\","
                    "\"payload_on\":\"ON\",\"payload_off\":\"OFF\",",
                    tp, addr_c, tp, addr_c, tp, addr_c);
        }
        // Auto-bound DHW target with FSV_1031/1032 when known.
        float dhwMin = 30.0f, dhwMax = 65.0f;
        if (stBounds && stBounds->fsvDhwTargetMinSet && !std::isnan(stBounds->fsvDhwTargetMin))
            dhwMin = stBounds->fsvDhwTargetMin;
        if (stBounds && stBounds->fsvDhwTargetMaxSet && !std::isnan(stBounds->fsvDhwTargetMax))
            dhwMax = stBounds->fsvDhwTargetMax;
        appendP("\"modes\":[\"eco\",\"standard\",\"power\",\"force\"],"
                "\"min_temp\":%.1f,\"max_temp\":%.1f,\"precision\":0.5,"
                "\"temperature_unit\":\"C\",",
                (double)dhwMin, (double)dhwMax);
        appendDeviceBlock();
        appendP("}");
        send();

        // number entity for water-law offset
        if (writesEnabled_) {
            setTopic("%s/number/%s_water_law_offset/config", hp, dev_c);
            resetP();
            appendP("{\"name\":\"Water-law offset\","
                    "\"unique_id\":\"%s_water_law_offset_n\","
                    "\"availability_topic\":\"%s\","
                    "\"state_topic\":\"%s/%s/water_law_offset\","
                    "\"command_topic\":\"%s/%s/set/water_law_offset\","
                    "\"unit_of_measurement\":\"°C\","
                    "\"min\":-5,\"max\":5,\"step\":0.5,\"mode\":\"slider\","
                    "\"icon\":\"mdi:tune-vertical\",",
                    dev_c, av_c, tp, addr_c, tp, addr_c);
            appendDeviceBlock();
            appendP("}");
            send();
        }

        // number entity for flow target
        if (writesEnabled_) {
            setTopic("%s/number/%s_flow_target/config", hp, dev_c);
            resetP();
            appendP("{\"name\":\"Flow target\","
                    "\"unique_id\":\"%s_flow_target_n\","
                    "\"availability_topic\":\"%s\","
                    "\"state_topic\":\"%s/%s/flow_target\","
                    "\"command_topic\":\"%s/%s/set/flow_target\","
                    "\"unit_of_measurement\":\"°C\","
                    "\"min\":15,\"max\":65,\"step\":0.5,\"mode\":\"box\","
                    "\"icon\":\"mdi:water-thermometer\",",
                    dev_c, av_c, tp, addr_c, tp, addr_c);
            appendDeviceBlock();
            appendP("}");
            send();
        }

        // switch entity for quiet mode
        if (writesEnabled_) {
            setTopic("%s/switch/%s_quiet_mode/config", hp, dev_c);
            resetP();
            appendP("{\"name\":\"Quiet mode\","
                    "\"unique_id\":\"%s_quiet_mode_sw\","
                    "\"availability_topic\":\"%s\","
                    "\"state_topic\":\"%s/%s/quiet_mode\","
                    "\"command_topic\":\"%s/%s/set/quiet_mode\","
                    "\"payload_on\":\"ON\",\"payload_off\":\"OFF\","
                    "\"icon\":\"mdi:volume-off\",",
                    dev_c, av_c, tp, addr_c, tp, addr_c);
            appendDeviceBlock();
            appendP("}");
            send();
        }

        // sensor + bsensor builders. Each is one snprintf + send.
        // Same JSON output as the pre-refactor lambdas; zero String
        // allocations per call. Called ~30 times below.
        auto sensor = [&](const char *suffix, const char *name, const char *field,
                          const char *unit, const char *device_class,
                          const char *entity_category = "",
                          const char *state_class = "measurement") {
            setTopic("%s/sensor/%s_%s/config", hp, dev_c, suffix);
            resetP();
            appendP("{\"name\":\"%s\","
                    "\"unique_id\":\"%s_%s\","
                    "\"availability_topic\":\"%s\","
                    "\"state_topic\":\"%s/%s/%s\",",
                    name, dev_c, suffix, av_c, tp, addr_c, field);
            if (unit && *unit) appendP("\"unit_of_measurement\":\"%s\",", unit);
            if (device_class && *device_class)
                appendP("\"device_class\":\"%s\",", device_class);
            if (state_class && *state_class)
                appendP("\"state_class\":\"%s\",", state_class);
            if (entity_category && *entity_category)
                appendP("\"entity_category\":\"%s\",", entity_category);
            appendDeviceBlock();
            appendP("}");
            send();
        };
        auto bsensor = [&](const char *suffix, const char *name, const char *field,
                           const char *device_class,
                           const char *entity_category = "",
                           const char *json_attrs_field = "") {
            setTopic("%s/binary_sensor/%s_%s/config", hp, dev_c, suffix);
            resetP();
            appendP("{\"name\":\"%s\","
                    "\"unique_id\":\"%s_%s\","
                    "\"availability_topic\":\"%s\","
                    "\"state_topic\":\"%s/%s/%s\","
                    "\"payload_on\":\"ON\",\"payload_off\":\"OFF\",",
                    name, dev_c, suffix, av_c, tp, addr_c, field);
            if (device_class && *device_class)
                appendP("\"device_class\":\"%s\",", device_class);
            if (entity_category && *entity_category)
                appendP("\"entity_category\":\"%s\",", entity_category);
            if (json_attrs_field && *json_attrs_field)
                appendP("\"json_attributes_topic\":\"%s/%s/%s\",",
                        tp, addr_c, json_attrs_field);
            appendDeviceBlock();
            appendP("}");
            send();
        };
        // Main-view sensors (visible by default on the device card).
        // Names are mode-neutral — same flow + return sensors work for
        // heating and cooling, so we don't prefix with "Heating".
        sensor("tank_temp",        "Tank temp",         "tank_temp",        "°C",    "temperature");
        sensor("flow_actual",      "Flow temp",         "flow_actual",      "°C",    "temperature");
        sensor("water_inlet",      "Return temp",       "water_inlet",      "°C",    "temperature");
        sensor("flow_target",      "Flow setpoint",     "flow_target",      "°C",    "temperature");
        sensor("water_law_target", "Curve target",      "water_law_target", "°C",    "temperature");
        sensor("water_law_offset", "Curve offset",      "water_law_offset", "°C",    "temperature");
        sensor("vs_offset",        "Setpoint offset",   "vs_offset",        "°C",    "temperature");
        sensor("vs_reference",     "Reference room temp", "vs_reference",   "°C",    "temperature");
        sensor("dhw_target",       "Hot water target",  "dhw_target",       "°C",    "temperature");
        sensor("humidity",         "Humidity",          "humidity",         "%",     "humidity");
        sensor("flow_rate",        "Water flow rate",   "flow_rate",        "L/min", "volume_flow_rate");
        // Newly-surfaced bus reads from commit f089558 — see ADR-006
        // for the empirical writability map. All read-only.
        sensor("indoor_outer_temp", "Outer-air temp (indoor)", "indoor_outer_temp", "°C", "temperature");
        sensor("indoor_capacity_kw","Rated capacity",     "indoor_capacity_kw","kW",   "power");
        sensor("indoor_model_code", "Model code",         "indoor_model_code", "",     "", "diagnostic");
        // 0x4211 — outdoor modulation demand as %. Enables reliability
        // signals downstream (short-cycle detection, deadband thrash).
        sensor("capacity_request",  "Capacity request",   "capacity_request",  "%",    "power_factor");
        // 0x4284 — indoor-side electrical draw. Silent on E-series
        // firmware; publishes when a supporting unit broadcasts it.
        sensor("indoor_power_w",    "Indoor unit power",  "indoor_power_w",    "W",    "power");
        // Zone 2 sensors — broadcast as NaN-equivalent on single-zone
        // installs, so HA shows them as Unknown until the unit actually
        // reports useful values. No-op for most users; auto-populates
        // for multi-zone systems.
        sensor("zone2_room_temp",    "Zone 2 room temp",    "zone2_room_temp",    "°C", "temperature");
        sensor("zone2_target_temp",  "Zone 2 target temp",  "zone2_target_temp",  "°C", "temperature");
        sensor("zone2_flow_target",  "Zone 2 flow setpoint","zone2_flow_target",  "°C", "temperature");
        sensor("zone1_flow_actual",  "Zone 1 flow temp",    "zone1_flow_actual",  "°C", "temperature");
        sensor("zone2_flow_actual",  "Zone 2 flow temp",    "zone2_flow_actual",  "°C", "temperature");
        // Derived sensor — instantaneous thermal output, published by
        // recomputeCalorimetric in publish_request. Name swapped from
        // "thermal_power" → "Thermal output" so it doesn't read as
        // synonymous with electrical Power on the outdoor unit.
        sensor("thermal_power",    "Thermal output",    "thermal_power",    "W",     "power");
        // Lifetime thermal energy — paired with outdoor electrical
        // "Energy consumed" for SCOP. total_increasing → HA Energy
        // dashboard ingests it.
        sensor("energy_generated", "Energy delivered",  "energy_generated", "kWh",   "energy", "", "total_increasing");
        // Derived sensors — computed values from observed bus data +
        // analytical models. cop and dt_water + capacity_used update
        // alongside thermal_power (inside recomputeCalorimetric).
        // The DHW-model and heat-loss values come from a periodic
        // publishDhwModelSensors() call.
        sensor("live_cop",          "Live COP",                  "live_cop",          "",    "");
        sensor("dt_water",          "Flow-return ΔT",            "dt_water",          "K",   "temperature");
        sensor("capacity_used",     "Capacity used",             "capacity_used",     "%",   "");
        sensor("cylinder_volume",   "Cylinder volume (learned)", "cylinder_volume",   "L",   "",         "diagnostic");
        sensor("cylinder_loss",     "Cylinder standing loss",    "cylinder_loss",     "W/K", "",         "diagnostic");
        sensor("dhw_last_duration", "Last DHW reheat duration",  "dhw_last_duration", "min", "duration", "diagnostic");
        sensor("building_ua",       "Building heat-loss",        "building_ua",       "W/K", "",         "diagnostic");
        // Resistance-heater accumulators — session totals since last
        // boot (persistence to NVS is a documented follow-up). Both
        // are total_increasing so the Energy dashboard picks them up
        // and treats a boot-reset as a cycle reset rather than a
        // negative spike. Kilowatt is user-configurable via the
        // hvacConfig.backupHeaterKw / boosterHeaterKw defaults.
        sensor("backup_heater_energy_kwh",  "Backup heater energy",  "backup_heater_energy_kwh",  "kWh", "energy",   "diagnostic", "total_increasing");
        sensor("backup_heater_runtime_h",   "Backup heater runtime", "backup_heater_runtime_h",   "h",   "duration", "diagnostic", "total_increasing");
        sensor("booster_heater_energy_kwh", "Booster heater energy", "booster_heater_energy_kwh", "kWh", "energy",   "diagnostic", "total_increasing");
        sensor("booster_heater_runtime_h",  "Booster heater runtime","booster_heater_runtime_h",  "h",   "duration", "diagnostic", "total_increasing");

        // Diagnostic — installer-grade values, collapsed under
        // Diagnostic on the device card.
        sensor("eva_in",     "Evaporator inlet temp",  "eva_in",     "°C", "temperature", "diagnostic");
        sensor("eva_out",    "Evaporator outlet temp", "eva_out",    "°C", "temperature", "diagnostic");
        sensor("pump_pwm",   "Water pump speed",       "pump_pwm",   "%",  "",            "diagnostic");
        sensor("eev_indoor", "EEV opening (indoor)",   "eev_indoor", "",   "",            "diagnostic");
        // Binary sensors.
        bsensor("pump",    "Water pump",     "pump",    "running");
        // Electric resistance heaters — main-view because if either
        // is on, electrical consumption jumps 2-9 kW and COP drops
        // sharply. Users want to see this state without drilling
        // into Diagnostic. backup = inline BUH for space heating,
        // booster = immersion in DHW tank.
        bsensor("backup_heater",  "Backup heater",  "backup_heater",  "running");
        bsensor("booster_heater", "DHW booster heater", "booster_heater", "running");
        bsensor("defrost", "Defrost active", "defrost", "running", "diagnostic");
    }

    if (at == AddressType::Outdoor) {
        // Same sensor + bsensor pattern as the Indoor branch but the
        // outdoor's sensor lambda has a slightly different parameter
        // order (state_class is required, not defaulted) because most
        // outdoor metrics are "measurement" while indoor mixes
        // "measurement" with the diagnostic-default. Identical fixed-
        // buffer pattern; identical JSON output.
        auto sensor = [&](const char *suffix, const char *name, const char *field,
                          const char *unit, const char *device_class,
                          const char *state_class,
                          const char *entity_category = "") {
            setTopic("%s/sensor/%s_%s/config", hp, dev_c, suffix);
            resetP();
            appendP("{\"name\":\"%s\","
                    "\"unique_id\":\"%s_%s\","
                    "\"availability_topic\":\"%s\","
                    "\"state_topic\":\"%s/%s/%s\",",
                    name, dev_c, suffix, av_c, tp, addr_c, field);
            if (unit && *unit) appendP("\"unit_of_measurement\":\"%s\",", unit);
            if (device_class && *device_class)
                appendP("\"device_class\":\"%s\",", device_class);
            appendP("\"state_class\":\"%s\",", state_class);
            if (entity_category && *entity_category)
                appendP("\"entity_category\":\"%s\",", entity_category);
            appendDeviceBlock();
            appendP("}");
            send();
        };
        auto bsensor = [&](const char *suffix, const char *name, const char *field,
                           const char *device_class,
                           const char *entity_category = "",
                           const char *json_attrs_field = "") {
            setTopic("%s/binary_sensor/%s_%s/config", hp, dev_c, suffix);
            resetP();
            appendP("{\"name\":\"%s\","
                    "\"unique_id\":\"%s_%s\","
                    "\"availability_topic\":\"%s\","
                    "\"state_topic\":\"%s/%s/%s\","
                    "\"payload_on\":\"ON\",\"payload_off\":\"OFF\",",
                    name, dev_c, suffix, av_c, tp, addr_c, field);
            if (device_class && *device_class)
                appendP("\"device_class\":\"%s\",", device_class);
            if (entity_category && *entity_category)
                appendP("\"entity_category\":\"%s\",", entity_category);
            if (json_attrs_field && *json_attrs_field)
                appendP("\"json_attributes_topic\":\"%s/%s/%s\",",
                        tp, addr_c, json_attrs_field);
            appendDeviceBlock();
            appendP("}");
            send();
        };
        // Main-view sensors.
        sensor("power",       "Power",          "power",       "W",   "power",       "measurement");
        sensor("energy",      "Energy consumed", "energy",     "kWh", "energy",      "total_increasing");
        sensor("outdoor_temp","Outdoor temp",   "outdoor_temp","°C",  "temperature", "measurement");
        // Compressor frequency is the single best "how hard is the
        // heat pump working" proxy — main view.
        sensor("comp_freq",   "Compressor frequency", "comp_freq", "Hz", "frequency", "measurement");
        // Binary sensors that belong on the main card. fault entity
        // carries json_attributes payload (code, description, since,
        // prev, transitions_today) so automations get first-class
        // structured context without parsing state topics separately.
        bsensor("compressor", "Compressor",     "compressor",  "running");
        bsensor("fault",      "Fault",          "fault",       "problem", "", "fault_attrs");
        // Plain-English rendering of the current error code — see
        // src/nasa/samsung_error_codes.cpp for the lookup table.
        // Empty string when there's no fault or the code is unknown.
        sensor("error_description", "Fault description",    "error_description", "", "", "");
        // HA `event` component — non-retained edge stream. Fires on
        // real transitions (compressor_on/off, defrost_start/end,
        // backup_heater_on/off, booster_heater_on/off, fault_raised/
        // cleared). Automations use this instead of retained
        // binary_sensor state so a HA restart doesn't re-fire them.
        // See HaBridge::publishEvent + the edge dispatches in
        // set_custom_sensor / set_error_code for the emitter side.
        {
            setTopic("%s/event/%s_event/config", hp, dev_c);
            resetP();
            appendP("{\"name\":\"Heat-pump event\","
                    "\"unique_id\":\"%s_event\","
                    "\"availability_topic\":\"%s\","
                    "\"state_topic\":\"%s/%s/event\","
                    "\"event_types\":["
                    "\"compressor_on\",\"compressor_off\","
                    "\"defrost_start\",\"defrost_end\","
                    "\"backup_heater_on\",\"backup_heater_off\","
                    "\"booster_heater_on\",\"booster_heater_off\","
                    "\"fault_raised\",\"fault_cleared\"],"
                    "\"value_template\":\"{{ value_json.event_type }}\",",
                    dev_c, av_c, tp, addr_c);
            appendDeviceBlock();
            appendP("}");
            send();
        }
        // Diagnostic — electrical detail + refrigerant + compressor
        // internals. Useful for debugging, hidden from the default view.
        sensor("current",          "Current",                  "current",          "A",   "current",     "measurement", "diagnostic");
        sensor("voltage",          "Voltage",                  "voltage",          "V",   "voltage",     "measurement", "diagnostic");
        sensor("comp_freq_target", "Compressor frequency target", "comp_freq_target", "Hz", "frequency", "measurement", "diagnostic");
        sensor("comp_freq_order",  "Compressor frequency order",  "comp_freq_order",  "Hz", "frequency", "measurement", "diagnostic");
        sensor("fan_rpm",          "Outdoor fan RPM",          "fan_rpm",          "rpm","",            "measurement", "diagnostic");
        sensor("eev_main",         "EEV opening (outdoor)",    "eev_main",         "",   "",            "measurement", "diagnostic");
        sensor("discharge_temp",   "Compressor discharge temp","discharge_temp",   "°C", "temperature", "measurement", "diagnostic");
        sensor("suction_temp",     "Compressor suction temp",  "suction_temp",     "°C", "temperature", "measurement", "diagnostic");
        sensor("high_sat_temp",    "High-side saturation temp","high_sat_temp",    "°C", "temperature", "measurement", "diagnostic");
        sensor("low_sat_temp",     "Low-side saturation temp", "low_sat_temp",     "°C", "temperature", "measurement", "diagnostic");
        // Compressor dome temperature — safety sentinel, alert fires when
        // sustained >105 °C for >2 min (see set_custom_sensor case 0x8280).
        sensor("dome_temp",        "Compressor dome temp",     "dome_temp",        "°C", "temperature", "measurement", "diagnostic");
        bsensor("dome_over_temp",  "Dome over-temp",           "dome_over_temp",   "problem");
        // Compressor short-cycling — 0→1 starts seen in the last 60 min.
        // Threshold of concern is ~6/h (mechanical-wear guideline);
        // HA users can build their own alert against it.
        sensor("cycles_per_hour", "Compressor cycles/h", "cycles_per_hour", "/h", "", "measurement", "diagnostic");
    }

    discoveredAddresses_.insert(address);
    // Snapshot whether we had ALL four FSV bounds at this publish —
    // used by the 0x4250/4251/424E/424F handlers to trigger one
    // re-emit if the last bound arrives after discovery. Prevents
    // spam: once true, no further re-emissions per boot.
    if (LiveDeviceState *sMut =
            const_cast<LiveDeviceState *>(liveStateGet(address))) {
        sMut->fsvBoundsAllKnownAtDiscovery =
            sMut->fsvHeatTargetMinSet && sMut->fsvHeatTargetMaxSet &&
            sMut->fsvDhwTargetMinSet  && sMut->fsvDhwTargetMaxSet;
    }
    Serial.printf("[ha] discovery published for %s (%s)\n", address.c_str(),
                  at == AddressType::Indoor ? "indoor" :
                  at == AddressType::Outdoor ? "outdoor" : "other");
}

// ─── State overrides — forward to SerialBusTarget, then publish to MQTT ──

void HaBridge::register_address(const std::string &a) {
    SerialBusTarget::register_address(a);
    touchLiveState(a);
    maybePublishDiscovery(a);
}

void HaBridge::set_power(const std::string &a, bool v) {
    SerialBusTarget::set_power(a, v);
    LiveDeviceState &s = liveStateFor(a);
    s.powerSet = true; s.power = v;
    maybePublishDiscovery(a);
    publishField(a, "power", v ? "ON" : "OFF");
}

void HaBridge::set_mode(const std::string &a, Mode m) {
    SerialBusTarget::set_mode(a, m);
    LiveDeviceState &s = liveStateFor(a);
    s.modeSet = true; s.mode = m;
    maybePublishDiscovery(a);
    // Map Samsung's enum to HA climate mode strings.
    const char *ha;
    switch (m) {
        case Mode::Auto: ha = "auto";     break;
        case Mode::Cool: ha = "cool";     break;
        case Mode::Dry:  ha = "dry";      break;
        case Mode::Fan:  ha = "fan_only"; break;
        case Mode::Heat: ha = "heat";     break;
        default:         ha = "off";      break;
    }
    publishField(a, "mode", ha);
}

void HaBridge::set_fanmode(const std::string &a, FanMode m) {
    SerialBusTarget::set_fanmode(a, m);
    LiveDeviceState &s = liveStateFor(a);
    s.fanSet = true; s.fan = m;
    maybePublishDiscovery(a);
    const char *ha;
    switch (m) {
        case FanMode::Low:   ha = "low";    break;
        case FanMode::Mid:   ha = "medium"; break;
        case FanMode::High:  ha = "high";   break;
        case FanMode::Auto:  ha = "auto";   break;
        case FanMode::Turbo: ha = "high";   break;   // No HA equivalent
        case FanMode::Off:   ha = "auto";   break;
        default:             ha = "auto";   break;
    }
    publishField(a, "fan_mode", ha);
}

void HaBridge::set_room_temperature(const std::string &a, float v) {
    SerialBusTarget::set_room_temperature(a, v);
    liveStateFor(a).roomTemp = v;
    maybePublishDiscovery(a);
    publishFieldF(a, "room_temp", virtual_setpoint::shownRoom(v), 1);
}

void HaBridge::set_target_temperature(const std::string &a, float v) {
    SerialBusTarget::set_target_temperature(a, v);
    liveStateFor(a).targetTemp = v;
    maybePublishDiscovery(a);
    publishFieldF(a, "target_temp", virtual_setpoint::shownTarget(v), 1);
}

void HaBridge::set_water_outlet_target(const std::string &a, float v) {
    SerialBusTarget::set_water_outlet_target(a, v);
    liveStateFor(a).flowTarget = v;
    maybePublishDiscovery(a);
    publishFieldF(a, "flow_target", v, 1);
}

void HaBridge::set_outdoor_temperature(const std::string &a, float v) {
    SerialBusTarget::set_outdoor_temperature(a, v);
    liveStateFor(a).outdoorTemp = v;
    maybePublishDiscovery(a);
    publishFieldF(a, "outdoor_temp", v, 1);
}

// Drop "sensor disconnected" garbage. Tightened to the physical range
// a Samsung NASA heat pump's sensors can plausibly report: −30 °C
// covers the coldest UK outdoor temps and refrigerant evap during
// defrost; +130 °C leaves headroom for hot discharge readings without
// permitting impossible values. The common −50 sentinel (raw −500
// when a probe is unplugged) now masks correctly.
static float clamp_real_temp(float c) {
    return (isnan(c) || c < -30.0f || c > 130.0f) ? NAN : c;
}
static bool publishable(float v) { return !isnan(v) && !isinf(v); }

void HaBridge::set_indoor_eva_in_temperature(const std::string &a, float v) {
    SerialBusTarget::set_indoor_eva_in_temperature(a, v);
    float c = clamp_real_temp(v);
    liveStateFor(a).evaIn = c;
    if (publishable(c)) publishFieldF(a, "eva_in", c, 1);
}

void HaBridge::set_indoor_eva_out_temperature(const std::string &a, float v) {
    SerialBusTarget::set_indoor_eva_out_temperature(a, v);
    float c = clamp_real_temp(v);
    liveStateFor(a).evaOut = c;
    if (publishable(c)) publishFieldF(a, "eva_out", c, 1);
}

void HaBridge::set_target_water_temperature(const std::string &a, float v) {
    SerialBusTarget::set_target_water_temperature(a, v);
    liveStateFor(a).dhwTarget = v;
    publishFieldF(a, "dhw_target", v, 1);
}

void HaBridge::set_error_code(const std::string &a, int code) {
    SerialBusTarget::set_error_code(a, code);
    LiveDeviceState &s = liveStateFor(a);
    int prev = s.errorSet ? s.errorCode : 0;
    s.errorSet = true; s.errorCode = code;
    publishFieldI(a, "error", code);

    // Human-readable description — published always (empty string when
    // no code, when code=0, or when the lookup misses). HA text sensor
    // + automation blueprints route this straight to phone push.
    const char *desc = (code != 0) ? samsungErrorDescription(code) : nullptr;
    publishField(a, "error_description", desc ? desc : "");

    // Edge-trigger: fault state (binary_sensor) flips on 0↔nonzero only.
    bool wasFault = prev != 0, isFault = code != 0;
    if (wasFault != isFault) {
        // Keep the prev-code and active-since bookkeeping on the edge,
        // not on every duplicate broadcast — reduces attribute-topic
        // churn on HA and keeps the UTC-day roll-over logic simple.
        uint32_t nowSec = (uint32_t)(millis() / 1000);
        s.errorPrevCode = prev;
        s.errorActiveSinceSec = isFault ? nowSec : 0;

        // Cleared-count-today: reset on UTC day-of-year change,
        // increment on every fault transition (both raise and clear).
        // Nasty intermittent sensor issues show up as high daily counts.
        time_t tSec = (time_t)time(nullptr);
        struct tm t = {};
        gmtime_r(&tSec, &t);
        uint32_t day = (uint32_t)(t.tm_year * 1000 + t.tm_yday);
        if (day != s.errorClearedTodayDay) {
            s.errorClearedTodayDay = day;
            s.errorClearedTodayCount = 0;
        }
        s.errorClearedTodayCount++;

        publishField(a, "fault", isFault ? "ON" : "OFF");

        // Non-retained edge event so HA automations fire once per
        // real transition instead of every restart. Payload carries
        // the numeric code — the description is available on the
        // json_attributes topic below for anything that wants it.
        char eventExtra[48];
        snprintf(eventExtra, sizeof(eventExtra),
                 "\"code\":%d,\"prev_code\":%d", code, prev);
        publishEvent(a, isFault ? "fault_raised" : "fault_cleared", eventExtra);

        // JSON attribute topic — HA's json_attributes_topic pattern.
        // Attributes ride the fault binary_sensor for scriptability
        // (state = ON/OFF, attributes = the rich context). Payload
        // stays small (<200 B) so this doesn't stress heap.
        char attrs[320];
        int n = snprintf(attrs, sizeof(attrs),
            "{\"code\":%d,"
            "\"description\":\"%s\","
            "\"active_since_sec\":%u,"
            "\"prev_code\":%d,"
            "\"transitions_today\":%u}",
            code,
            desc ? desc : "",
            (unsigned)s.errorActiveSinceSec,
            s.errorPrevCode,
            (unsigned)s.errorClearedTodayCount);
        if (n > 0 && n < (int)sizeof(attrs))
            publishField(a, "fault_attrs", attrs);

        if (isFault) {
            setLedFault(("error " + String(code)).c_str());
            if (desc) {
                EVT_E("fault · %s code=%d (%s)", a.c_str(), code, desc);
            } else {
                EVT_E("fault · %s code=%d (no description)", a.c_str(), code);
            }
        } else {
            EVT_I("fault · %s cleared", a.c_str());
        }
    }
}

void HaBridge::set_water_heater_power(const std::string &a, bool v) {
    SerialBusTarget::set_water_heater_power(a, v);
    LiveDeviceState &s = liveStateFor(a);
    s.dhwPowerSet = true; s.dhwPower = v;
    publishField(a, "water_heater", v ? "ON" : "OFF");
}

void HaBridge::set_water_heater_mode(const std::string &a, esphome::samsung_ac::WaterHeaterMode m) {
    SerialBusTarget::set_water_heater_mode(a, m);
    LiveDeviceState &s = liveStateFor(a);
    s.dhwModeSet = true; s.dhwMode = m;
    // Lowercase variant for MQTT — must match the lowercase `modes` list in
    // the water_heater discovery payload, OR HA renders the mode as Unknown.
    // (water_heater_mode_to_str returns capitalised "Standard" etc. for the
    // device's own dashboard JSON, so we can't change that globally.)
    using esphome::samsung_ac::WaterHeaterMode;
    const char *ha = "unknown";
    switch (m) {
        case WaterHeaterMode::Eco:      ha = "eco";      break;
        case WaterHeaterMode::Standard: ha = "standard"; break;
        case WaterHeaterMode::Power:    ha = "power";    break;
        case WaterHeaterMode::Force:    ha = "force";    break;
        default: break;
    }
    publishField(a, "dhw_mode", ha);
}

void HaBridge::set_outdoor_operation_odu_mode_text_sensor(const std::string &a, int v) {
    SerialBusTarget::set_outdoor_operation_odu_mode_text_sensor(a, v);
    LiveDeviceState &s = liveStateFor(a);
    s.oduModeSet = true; s.oduMode = v;
    publishFieldI(a, "odu_mode", v);
}

void HaBridge::set_outdoor_operation_heatcool_text_sensor(const std::string &a, int v) {
    SerialBusTarget::set_outdoor_operation_heatcool_text_sensor(a, v);
    LiveDeviceState &s = liveStateFor(a);
    s.heatCoolSet = true; s.heatCool = v;
    publishFieldI(a, "heatcool", v);
}

// Samsung NASA hands us register values as raw uint16 stored in a float,
// with no scaling applied. Most VAR_* temperature/freq registers are
// signed int16 in 0.1-unit increments; sensor-offline is 65535. This
// helper recovers the sign, applies the scale, and masks the sentinel.
static float scale_signed_x10(float raw) {
    if (raw >= 65535.0f) return NAN;
    float s = (raw >= 32768.0f) ? raw - 65536.0f : raw;
    return s / 10.0f;
}

// Capture interesting message numbers that upstream only routes through
// the generic custom-sensor firehose.
void HaBridge::accumulateHeaterOnTime(LiveDeviceState &s, bool isBooster) {
    extern HvacConfig hvacConfig;
    uint32_t &lastAccumMs = isBooster ? s.boosterLastAccumMs : s.backupLastAccumMs;
    if (lastAccumMs == 0) return;   // heater not currently on / no anchor
    uint32_t now = millis();
    if (now <= lastAccumMs) { lastAccumMs = now; return; }   // wrap guard
    uint32_t deltaMs = now - lastAccumMs;
    lastAccumMs = now;
    float kw = isBooster ? hvacConfig.boosterHeaterKw : hvacConfig.backupHeaterKw;
    if (kw <= 0) return;
    // seconds × kW / 3600 = kWh
    float deltaSec = (float)deltaMs / 1000.0f;
    float deltaKwh = deltaSec * kw / 3600.0f;
    if (isBooster) {
        s.boosterSessionKwh += deltaKwh;
        s.boosterSessionSec += (uint32_t)deltaSec;
    } else {
        s.backupSessionKwh  += deltaKwh;
        s.backupSessionSec  += (uint32_t)deltaSec;
    }
}

void HaBridge::reemitDiscoveryIfBoundsJustCompleted(const std::string &a,
                                                     LiveDeviceState &s) {
    if (s.fsvBoundsAllKnownAtDiscovery) return;   // already done this boot
    if (!(s.fsvHeatTargetMinSet && s.fsvHeatTargetMaxSet &&
          s.fsvDhwTargetMinSet  && s.fsvDhwTargetMaxSet)) return;
    // Only clear the guard if discovery has actually been published
    // once already — otherwise the next tick would emit for the first
    // time and the guard would prevent the fsvBoundsAllKnown latch
    // from being set (chicken/egg).
    if (discoveredAddresses_.count(a) == 0) return;
    discoveredAddresses_.erase(a);
    // fsvBoundsAllKnownAtDiscovery is flipped by the discovery emitter
    // itself on the re-emit, so no need to touch it here.
}

void HaBridge::set_custom_sensor(const std::string &a, uint16_t msg, float v) {
    SerialBusTarget::set_custom_sensor(a, msg, v);
    LiveDeviceState &s = liveStateFor(a);
    auto enumI = [&](int &dst, bool &dstSet, const char *topic) {
        dst = (int)v; dstSet = true; publishFieldI(a, topic, (int)v);
    };
    auto enumB = [&](bool &dst, bool &dstSet, const char *topic) {
        dst = (v != 0); dstSet = true; publishField(a, topic, (v != 0) ? "ON" : "OFF");
    };
    auto temp = [&](float &dst, const char *topic) {
        float t = clamp_real_temp(scale_signed_x10(v));
        dst = t;
        if (publishable(t)) publishFieldF(a, topic, t, 1);
    };
    // Recompute Q = flow × |ΔT| × (Cp · ρ / 60).
    //
    // Constant for pure water (~40 °C): Cp = 4186 J/(kg·K),
    // ρ ≈ 990 kg/m³ → 69.77 W per (L/min · K). Propylene-glycol mixes
    // shift both terms (lower Cp, higher ρ), so we pick from a small
    // lookup keyed off cfg.glycolPercent. Values approximated from
    // standard glycol property tables at typical heating-flow temps
    // (35–55 °C); good to a couple of percent which is within the
    // flow-sensor's own accuracy.
    //
    // Cooling mode (s.mode == Cool) is treated symmetrically — ΔT
    // is negative by design (flow leaves the unit colder than it
    // returned), and the magnitude is the cooling output. For
    // heating (or unknown mode) we keep the original "clamp negative
    // to 0" behaviour so defrost transients (briefly-reversed cycle)
    // don't show as bogus positive output.
    auto recomputeCalorimetric = [&]() {
        float fr = s.flowRate;
        float dt = s.flowActual - s.waterInlet;
        if (std::isnan(fr) || std::isnan(dt) || fr < 0.1f) {
            s.thermalW = NAN;
            return;
        }
        // Cp·ρ/60 lookup — W per (L/min · K). 10% steps; anything
        // out of range falls back to pure water.
        float k;
        switch (glycolPercent_) {
            case 10: k = 67.5f; break;
            case 20: k = 65.2f; break;
            case 30: k = 62.8f; break;
            case 40: k = 60.3f; break;
            default: k = 69.77f; break;   // 0% / unknown
        }
        // Take the magnitude of ΔT. The sign of (flowActual -
        // waterInlet) only tells us the direction of energy flow
        // (positive = heating, negative = cooling). The thermal
        // POWER is the magnitude — gauging how much energy is
        // moving, regardless of which way. This matters in two
        // common edge cases:
        //   (1) DHW active via 3-way valve while room mode = Cool.
        //       Water is being heated; we mustn't zero out the
        //       output just because s.mode says "cool".
        //   (2) Defrost — refrigerant cycle reverses briefly,
        //       water cools as it dumps heat to the outdoor coil.
        //       Energy is still moving and we should report it
        //       (it's a measured loss that COP calcs care about).
        // The compressor-off case is already handled by fr < 0.1
        // above, so this branch only fires when something is
        // actually running.
        if (dt < 0) dt = -dt;
        s.thermalW = fr * dt * k;
        publishFieldF(a, "thermal_power", s.thermalW, 0);
        // ΔT magnitude — useful on its own for spotting low-flow /
        // scaled heat-exchanger conditions (small ΔT at decent flow
        // = poor heat transfer).
        publishFieldF(a, "dt_water", dt, 1);

        // Live COP + capacity-used. Need the outdoor unit's electrical
        // input + rated kW. Look up the first outdoor we have state for.
        const LiveDeviceState *odu = nullptr;
        for (const auto &addr : addresses()) {
            if (get_address_type(addr) == AddressType::Outdoor) {
                odu = liveStateGet(addr);
                if (odu) break;
            }
        }
        if (odu) {
            // COP only meaningful with both signals real + non-tiny.
            // Below 200 W electrical or 200 W thermal we're in idle /
            // standby noise; ratio is dominated by sensor jitter.
            if (!std::isnan(odu->powerW) && odu->powerW > 200.0f &&
                s.thermalW > 200.0f) {
                float cop = s.thermalW / odu->powerW;
                // Sanity clamp — anything > 8 is almost certainly bad
                // electrical reading (heat pumps don't exceed COP 8).
                if (cop > 0.5f && cop < 10.0f) {
                    publishFieldF(a, "live_cop", cop, 2);
                }
            }
            // Capacity used vs nameplate (e.g. 16 kW / 12 kW = 133%).
            // Real heat pumps exceed nameplate at favourable conditions
            // (warm source + moderate flow), so values above 100% are
            // legitimate — just useful to surface as a stress signal.
            if (!std::isnan(odu->productCapaKw) && odu->productCapaKw > 1.0f) {
                float pct = (s.thermalW / (odu->productCapaKw * 1000.0f)) * 100.0f;
                if (pct >= 0.0f && pct < 250.0f) {
                    publishFieldF(a, "capacity_used", pct, 0);
                }
            }
        }
    };
    switch (msg) {
        // Tank / flow / inlet — signed °C × 0.1
        case 0x4237: temp(s.tankTemp,   "tank_temp");   break;
        case 0x4238: temp(s.flowActual, "flow_actual"); recomputeCalorimetric(); break;
        case 0x4236: temp(s.waterInlet, "water_inlet"); recomputeCalorimetric(); break;
        case 0x4038: s.humidity = v; publishFieldF(a, "humidity", v, 0); break;

        // Lifetime energy GENERATED (thermal kWh delivered to heating loop).
        // 0x4427 = NASA_TOTAL_GEN_POWER, value / 1000. With energyKwh (elec
        // consumed) this lets HA compute lifetime SCOP/COP directly.
        case 0x4427: {
            float k = v / 1000.0f;
            s.energyGeneratedKwh = k;
            publishFieldF(a, "energy_generated", k, 1);
            break;
        }

        // Water law: 0x4248 is the ±5 °C offset, 0x427F the computed
        // curve output. Both signed 0.1 °C.
        case 0x4248: temp(s.waterLawOffset, "water_law_offset"); break;
        case 0x427F: temp(s.waterLawTarget, "water_law_target"); break;

        // Indoor-side "outer" temperature — separate sensor from the
        // outdoor unit's 0x8204. Per 70p4z's NASA table this is the
        // indoor unit's view of outer-air temp (likely the wired
        // remote's external probe). Active on every settled system.
        case 0x420C: {
            float t = scale_signed_x10(v);
            s.indoorOuterTemp = t;
            s.indoorOuterTempSet = true;
            if (publishable(t)) publishFieldF(a, "indoor_outer_temp", t, 1);
            break;
        }
        // Indoor-reported rated capacity in kW. Replaces hard-coded
        // dashboard value when present.
        case 0x4212: {
            float k = v / 10.0f;
            s.indoorCapacityKw = k;
            s.indoorCapacityKwSet = true;
            publishFieldF(a, "indoor_capacity_kw", k, 1);
            break;
        }
        // CAPACITY_REQUEST — outdoor unit's live modulation demand as
        // a percentage of nameplate. Broadcast by the ODU at address
        // 20.xx.xx. Enables downstream reliability signals (short-
        // cycling from modulation deadband thrash, capacity-vs-
        // delivered gap pointing at oversized emitters). Raw value
        // observed 0-100 on E-series firmware — publish as-is.
        case 0x4211: {
            float pct = (float)v;
            s.capacityRequestPct = pct;
            s.capacityRequestPctSet = true;
            publishFieldF(a, "capacity_request", pct, 0);
            break;
        }
        // INDOOR_POWER_CONSUMPTION — controller PCB + pump + aux draw
        // in Watts. Combines with the outdoor's powerW to give
        // whole-system COP rather than ODU-only. NOT observed on the
        // developer's E-series unit (silent on F1/F2 like the FSV_2xxx
        // cluster documented in ADR-006); registers here defensively
        // for firmware variants that do broadcast it. Encoding assumed
        // raw Watts by symmetry with 0x8414 (odu powerW) — verify
        // against broadcast when first observed on a live unit.
        case 0x4284: {
            float w = (float)v;
            s.indoorPowerW = w;
            s.indoorPowerWSet = true;
            publishFieldF(a, "indoor_power_w", w, 0);
            break;
        }
        // Samsung's internal model identifier (raw int). Decoder lives
        // at the UI layer.
        case 0x4229:
            s.indoorModelCode = (int)v;
            s.indoorModelCodeSet = true;
            publishFieldI(a, "indoor_model_code", (int)v);
            break;

        // FSV_1xxx setpoint bounds the firmware advertises. Used to
        // auto-bound the dashboard sliders. Empirical note (probed
        // 2026-05-30): FSV_1xxx writes are silently rejected on F1/F2,
        // so these are READ-ONLY visibility for now — see
        // /api/bus/probe results in the commit message that introduced
        // these fields.
        // FSV bound cases — after the assignment, if all four are
        // now known but discovery was published before them, clear
        // the discovery guard so the next telemetry re-fires
        // maybePublishDiscovery with the real bounds. Fires at most
        // once per boot (fsvBoundsAllKnownAtDiscovery latches to
        // true on the re-emit).
        case 0x4250: { s.fsvHeatTargetMax = scale_signed_x10(v); s.fsvHeatTargetMaxSet = true; reemitDiscoveryIfBoundsJustCompleted(a, s); break; }
        case 0x4251: { s.fsvHeatTargetMin = scale_signed_x10(v); s.fsvHeatTargetMinSet = true; reemitDiscoveryIfBoundsJustCompleted(a, s); break; }
        case 0x424E: { s.fsvDhwTargetMax  = scale_signed_x10(v); s.fsvDhwTargetMaxSet  = true; reemitDiscoveryIfBoundsJustCompleted(a, s); break; }
        case 0x424F: { s.fsvDhwTargetMin  = scale_signed_x10(v); s.fsvDhwTargetMinSet  = true; reemitDiscoveryIfBoundsJustCompleted(a, s); break; }

        // Zone 2 cluster — NaN on single-zone (the unit reports the
        // 65036 / 0xFE0C "unused" sentinel which scale_signed_x10
        // already clamps to NAN via clamp_real_temp).
        case 0x42D4: temp(s.tempRoomZone2,                "zone2_room_temp"); s.tempRoomZone2Set = true; break;
        case 0x42D6: temp(s.tempTargetZone2,              "zone2_target_temp"); s.tempTargetZone2Set = true; break;
        case 0x42D7: temp(s.tempWaterOutletTargetZone2,   "zone2_flow_target"); s.tempWaterOutletTargetZone2Set = true; break;
        case 0x42D8: temp(s.tempWaterOutletZone1,         "zone1_flow_actual"); s.tempWaterOutletZone1Set = true; break;
        case 0x42D9: temp(s.tempWaterOutletZone2,         "zone2_flow_actual"); s.tempWaterOutletZone2Set = true; break;

        // Pump + flow
        case 0x4089: enumB(s.pumpOn, s.pumpOnSet, "pump");                  break;
        case 0x40C4: enumI(s.pumpPwm, s.pumpPwmSet, "pump_pwm");            break;
        case 0x42E9: {  // L/min × 0.1
            float r = v / 10.0f;
            s.flowRate = r;
            publishFieldF(a, "flow_rate", r, 1);
            recomputeCalorimetric();
            break;
        }
        case 0x42E8: s.flowSensorV = v / 100.0f; /* raw analog V */ break;

        // Valves + defrost
        case 0x4067: enumI(s.valve3Way,    s.valve3WaySet,    "valve_3way"); break;
        case 0x406C: {
            bool wasOn = s.backupHeaterSet && s.backupHeater;
            enumB(s.backupHeater,  s.backupHeaterSet,  "backup_heater");
            if (!wasOn && s.backupHeater) {
                publishEvent(a, "backup_heater_on");
                s.backupLastAccumMs = millis();
            } else if (wasOn && !s.backupHeater) {
                accumulateHeaterOnTime(s, false /*booster*/);
                publishEvent(a, "backup_heater_off");
            }
            break;
        }
        case 0x4087: {
            bool wasOn = s.boosterHeaterSet && s.boosterHeater;
            enumB(s.boosterHeater, s.boosterHeaterSet, "booster_heater");
            if (!wasOn && s.boosterHeater) {
                publishEvent(a, "booster_heater_on");
                s.boosterLastAccumMs = millis();
            } else if (wasOn && !s.boosterHeater) {
                accumulateHeaterOnTime(s, true /*booster*/);
                publishEvent(a, "booster_heater_off");
            }
            break;
        }
        case 0x402E: {
            // Defrost state — 0 = idle, non-zero = defrosting (Samsung's
            // sub-states vary by model; we emit start/end on the boundary
            // and let downstream keep the detail via the retained sensor).
            int prev = s.defrostSet ? s.defrostState : 0;
            enumI(s.defrostState, s.defrostSet, "defrost");
            bool wasOn = prev != 0, isOn = s.defrostState != 0;
            if (!wasOn && isOn) publishEvent(a, "defrost_start");
            else if (wasOn && !isOn) publishEvent(a, "defrost_end");
            break;
        }

        // Compressor frequencies — RAW Hz (no scaling). Observed 38 raw
        // while compressor was actively running; ÷10 made it look like
        // 3.8 Hz which is physically impossible. Sentinel 65535 → NAN.
        case 0x8238: {
            float f = (v >= 65535.0f) ? NAN : v;
            s.compFreq = f;
            if (publishable(f)) publishFieldF(a, "comp_freq", f, 0);
            break;
        }
        case 0x8237: {
            float f = (v >= 65535.0f) ? NAN : v;
            s.compFreqTarget = f;
            if (publishable(f)) publishFieldF(a, "comp_freq_target", f, 0);
            break;
        }
        case 0x8236: {
            float f = (v >= 65535.0f) ? NAN : v;
            s.compFreqOrder = f;
            if (publishable(f)) publishFieldF(a, "comp_freq_order", f, 0);
            break;
        }
        case 0x8010: {
            bool wasOn = s.compOnSet && s.compOn;
            enumB(s.compOn, s.compOnSet, "compressor");
            if (!wasOn && s.compOn) {
                recordCompressorOn();   // 0→1 edge — cycle counter
                // Include instantaneous freq if we have it, so HA
                // automations can distinguish a soft-start from a
                // full-load start.
                char extra[32];
                if (!std::isnan(s.compFreq)) {
                    snprintf(extra, sizeof(extra), "\"freq_hz\":%.0f",
                             (double)s.compFreq);
                    publishEvent(a, "compressor_on", extra);
                } else {
                    publishEvent(a, "compressor_on");
                }
            } else if (wasOn && !s.compOn) {
                publishEvent(a, "compressor_off");
            }
            break;
        }

        // Outdoor fan + EEVs (raw counts/steps)
        case 0x823D: enumI(s.fanRpm,    s.fanRpmSet,    "fan_rpm");           break;
        case 0x8229: enumI(s.eevMain,   s.eevMainSet,   "eev_main");          break;
        case 0x4217: enumI(s.eevIndoor, s.eevIndoorSet, "eev_indoor");        break;

        // Refrigerant temps — signed °C × 0.1
        case 0x420B: temp(s.dischargeTemp, "discharge_temp"); break;
        case 0x821A: temp(s.suctionTemp,   "suction_temp");   break;
        case 0x829F: temp(s.highSatTemp,   "high_sat_temp");  break;
        // Compressor dome temperature (0x8280). Threshold alert on
        // sustained >105 °C for >2 min — see comment on
        // compDomeTemp in live_state.h. 5 °C hysteresis on the way
        // down (<100 °C) so a temp oscillating near the threshold
        // doesn't spam the event log.
        case 0x8280: {
            float t = scale_signed_x10(v);
            s.compDomeTemp = t;
            if (publishable(t)) publishFieldF(a, "dome_temp", t, 1);
            constexpr float HIGH_C     = 105.0f;
            constexpr float CLEAR_C    = 100.0f;
            constexpr uint32_t SUSTAIN = 120 * 1000;   // 2 min
            uint32_t now = millis();
            if (publishable(t) && t > HIGH_C) {
                if (s.domeOverTempSinceMs == 0) {
                    s.domeOverTempSinceMs = now;
                } else if (!s.domeOverTempActive &&
                           (now - s.domeOverTempSinceMs) >= SUSTAIN) {
                    s.domeOverTempActive = true;
                    publishField(a, "dome_over_temp", "ON");
                    EVT_W("dome-temp · %s sustained %.1f°C >%.0f°C for >%us",
                          a.c_str(), (double)t, (double)HIGH_C,
                          (unsigned)(SUSTAIN / 1000));
                }
            } else if (publishable(t) && t < CLEAR_C) {
                if (s.domeOverTempActive) {
                    publishField(a, "dome_over_temp", "OFF");
                    EVT_I("dome-temp · %s cleared (%.1f°C < %.0f°C)",
                          a.c_str(), (double)t, (double)CLEAR_C);
                }
                s.domeOverTempSinceMs = 0;
                s.domeOverTempActive  = false;
            }
            break;
        }
        case 0x82A0: temp(s.lowSatTemp,    "low_sat_temp");   break;

        // ── Unit identity ── one-shot at install. Static once captured.
        // Samsung uses 0xFFFF (65535) as a "not applicable / not reported"
        // sentinel when a register isn't meaningful for this install.
        // Single-compressor residential units broadcast 65535 for
        // comp_count, for example — there's no real number to send.
        // We filter the sentinel so the diagnostics card doesn't claim
        // your unit has 65,535 compressors.
        case 0x82E3: {                              // rated capacity, kW × 10
            if (v >= 65535.0f) break;
            float k = v / 10.0f;
            if (k < 1.0f || k > 80.0f) break;       // sanity: domestic ASHP range
            s.productCapaKw = k;
            publishFieldF(a, "rated_kw", k, 1);
            break;
        }
        case 0x8202: {                              // number of compressors
            if (v >= 65535.0f) break;               // sentinel — not reported
            int c = (int)v;
            if (c < 1 || c > 32) break;             // Samsung max is 32 per system
            s.compCount = c;
            publishFieldI(a, "comp_count", c);
            break;
        }
        case 0x82BC: {                              // project code (Samsung model id)
            if (v >= 65535.0f || v <= 0.0f) break;  // sentinel or unset
            int c = (int)v;
            s.projectCode = c;
            publishFieldI(a, "project_code", c);
            break;
        }

        // Anti-legionella cluster (FSV3041–3045). Polled by fsvPoller +
        // forwarded by the wired remote. Same scaling conventions as
        // the rest of the table — enums land as raw int, target_temp
        // is signed × 10.
        case 0x4099: enumB(s.disinfectionEnabled, s.disinfectionEnabledSet, "disinfection_enabled"); break;
        case 0x409A: enumI(s.disinfectionDay,     s.disinfectionDaySet,     "disinfection_day");     break;
        case 0x4269: enumI(s.disinfectionHour,    s.disinfectionHourSet,    "disinfection_hour");    break;
        case 0x426A: {
            float t = scale_signed_x10(v);    // °C × 10 → °C
            s.disinfectionTargetC = t;
            if (t > 30.0f && t < 90.0f) publishFieldF(a, "disinfection_target", t, 1);
            break;
        }
        case 0x426B: enumI(s.disinfectionDurationMin, s.disinfectionDurationSet, "disinfection_duration_min"); break;

        // Heating-curve shape — FSV2011/2012 ambient bounds, FSV2021/2022
        // WL1 (floor) flow bounds, FSV2031/2032 WL2 (rads) flow bounds,
        // FSV2041 active-curve selector. Used by /heating's curve editor.
        case 0x4093: enumI(s.curveType, s.curveTypeSet, "curve_type"); break;

        // Quiet / silence mode cluster. Three candidate registers from
        // the 70p4z catalog — capture all of them so we can disambiguate
        // empirically which one the user's wired remote actually writes
        // to when they toggle quiet mode. Read-only for now; writable
        // path follows after the read side is confirmed working.
        case 0x4046: enumB(s.quietMode,    s.quietModeSet,    "quiet_mode");     break;
        case 0x406E: enumB(s.quietModeAlt, s.quietModeAltSet, "quiet_mode_alt"); break;
        case 0x4129: enumI(s.quietLevel,   s.quietLevelSet,   "quiet_level");    break;
        case 0x4254: temp(s.curveAmbMax,     "curve_amb_max");      break;
        case 0x4255: temp(s.curveAmbMin,     "curve_amb_min");      break;
        case 0x4256: temp(s.curveWl1FlowMax, "curve_wl1_flow_max"); break;
        case 0x4257: temp(s.curveWl1FlowMin, "curve_wl1_flow_min"); break;
        case 0x4258: temp(s.curveWl2FlowMax, "curve_wl2_flow_max"); break;
        case 0x4259: temp(s.curveWl2FlowMin, "curve_wl2_flow_min"); break;

        default: break;
    }
}

void HaBridge::set_altmode(const std::string &a, esphome::samsung_ac::AltMode m) {
    SerialBusTarget::set_altmode(a, m);
    LiveDeviceState &s = liveStateFor(a);
    s.altModeSet = true; s.altMode = (int)m;
    publishFieldI(a, "alt_mode", (int)m);
}

void HaBridge::set_swing_vertical(const std::string &a, bool v) {
    SerialBusTarget::set_swing_vertical(a, v);
    LiveDeviceState &s = liveStateFor(a);
    s.swingVSet = true; s.swingV = v;
    publishField(a, "swing_v", v ? "ON" : "OFF");
}

void HaBridge::set_swing_horizontal(const std::string &a, bool v) {
    SerialBusTarget::set_swing_horizontal(a, v);
    LiveDeviceState &s = liveStateFor(a);
    s.swingHSet = true; s.swingH = v;
    publishField(a, "swing_h", v ? "ON" : "OFF");
}

void HaBridge::set_outdoor_instantaneous_power(const std::string &a, float v) {
    SerialBusTarget::set_outdoor_instantaneous_power(a, v);
    liveStateFor(a).powerW = v;
    maybePublishDiscovery(a);
    publishFieldF(a, "power", v, 0);
}

void HaBridge::set_outdoor_cumulative_energy(const std::string &a, float v) {
    SerialBusTarget::set_outdoor_cumulative_energy(a, v);
    // Samsung's LVAR_OUT_CONTROL_WATTMETER_ALL_UNIT_ACCUM is reported in
    // Wh; the field promises kWh, so convert here.
    float kwh = v / 1000.0f;
    liveStateFor(a).energyKwh = kwh;
    maybePublishDiscovery(a);
    publishFieldF(a, "energy", kwh, 1);
}

void HaBridge::set_outdoor_current(const std::string &a, float v) {
    SerialBusTarget::set_outdoor_current(a, v);
    // VAR_OUT_SENSOR_CT1 reports current in 0.1 A units (Samsung convention).
    // Upstream parser hands us the raw int, so divide here.
    float amps = v / 10.0f;
    liveStateFor(a).currentA = amps;
    maybePublishDiscovery(a);
    publishFieldF(a, "current", amps, 2);
}

void HaBridge::set_outdoor_voltage(const std::string &a, float v) {
    SerialBusTarget::set_outdoor_voltage(a, v);
    liveStateFor(a).voltageV = v;
    maybePublishDiscovery(a);
    publishFieldF(a, "voltage", v, 1);
}
