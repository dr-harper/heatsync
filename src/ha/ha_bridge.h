#ifndef HA_BRIDGE_H
#define HA_BRIDGE_H

#include <set>
#include <string>
#include "config.h"
#include "src/bus/serial_target.h"

struct LiveDeviceState;

// HaBridge — extends SerialBusTarget so we keep the dev-friendly Serial
// logging + address registry, then mirrors decoded state to MQTT for Home
// Assistant. Discovery configs are auto-published on first sight of each
// address; entities appear in HA without any manual config.
//
// Phase 4: read-only — state topics only, no command topics, HA shows
// entities but can't control them. Phase 6 adds command_topic + bus writes.
class HaBridge : public SerialBusTarget {
public:
    void setup(const HvacConfig &cfg);

    // MessageTarget transmit hook — phase 6. NASA encoder calls this with
    // a fully-formed frame; we forward to bus.cpp's transmitBytes().
    void publish_data(uint8_t id, std::vector<uint8_t> &&data) override;

    // Indoor unit state — each override forwards to SerialBusTarget then
    // publishes to MQTT.
    void register_address(const std::string &address) override;
    void set_power(const std::string &a, bool v) override;
    void set_mode(const std::string &a, esphome::samsung_ac::Mode m) override;
    void set_fanmode(const std::string &a, esphome::samsung_ac::FanMode m) override;
    void set_room_temperature(const std::string &a, float v) override;
    void set_target_temperature(const std::string &a, float v) override;
    void set_water_outlet_target(const std::string &a, float v) override;
    void set_outdoor_temperature(const std::string &a, float v) override;
    void set_indoor_eva_in_temperature(const std::string &a, float v) override;
    void set_indoor_eva_out_temperature(const std::string &a, float v) override;
    void set_target_water_temperature(const std::string &a, float v) override;
    void set_error_code(const std::string &a, int code) override;
    void set_custom_sensor(const std::string &a, uint16_t msg, float v) override;
    void set_water_heater_power(const std::string &a, bool v) override;
    void set_water_heater_mode(const std::string &a, esphome::samsung_ac::WaterHeaterMode m) override;
    void set_outdoor_operation_odu_mode_text_sensor(const std::string &a, int v) override;
    void set_outdoor_operation_heatcool_text_sensor(const std::string &a, int v) override;
    void set_altmode(const std::string &a, esphome::samsung_ac::AltMode m) override;
    void set_swing_vertical(const std::string &a, bool v) override;
    void set_swing_horizontal(const std::string &a, bool v) override;

    // Outdoor unit telemetry
    void set_outdoor_instantaneous_power(const std::string &a, float v) override;
    void set_outdoor_cumulative_energy(const std::string &a, float v) override;
    void set_outdoor_current(const std::string &a, float v) override;
    void set_outdoor_voltage(const std::string &a, float v) override;

    // Re-publishes discovery + availability after every MQTT (re)connect.
    void onMqttConnected();

    // BLE sensor → HA: publish discovery (once per sensor) + current
    // state (every call). Grouped under the same HeatSync device card
    // as the heat-pump entities — see deviceBlock() in ha_bridge.cpp.
    // Called from a periodic tick in samsung_controller.ino; idempotent.
    void publishBleSensors();

    // Slow-changing derived metrics — cylinder volume + standing
    // loss (from dhw_model), building heat-loss U (from heat_loss),
    // last DHW reheat duration. Published every 30 s alongside
    // BLE state + diagnostics. Skips entirely during a baseline
    // capture.
    void publishDhwModelSensors();

    // DHW schedule state — emitted to <prefix>/_sched/dhw_* and
    // surfaced in HA as sensor.* / binary_sensor.* entities under the
    // HeatSync device. Called once a minute from dhwScheduleTick().
    void publishDhwSchedule(uint8_t mode,
                            bool    enabled,
                            uint32_t windowStartEpoch,  // 0 if no window
                            uint32_t windowEndEpoch,
                            bool    insideWindow,
                            const char *statusText);

    // Per-tick diagnostics emitted to <prefix>/_diag/{heap_free,
    // heap_largest, loop_per_sec, longest_block_ms, http_requests}.
    // Used to diagnose hangs after-the-fact (the device might be HTTP-
    // dead but still publishing MQTT — these topics give us the
    // breadcrumb trail of what was healthy and what wasn't).
    void publishDiagnostics();

    // Push a derived metric to the same MQTT topic shape as bus events.
    // Used by periodic ticks (cycles/hour etc.) that compute outside the
    // SerialBusTarget callback path. Address must already be known to
    // the bridge (i.e. has appeared on the bus).
    //
    // The const char* overload is the no-allocation path — callers
    // build the value into their own stack buffer (or pass a literal
    // like "ON"). The String overload exists for backwards
    // compatibility but routes through .c_str() to the same internal
    // path; new code should prefer the const char* / publishFieldF
    // variants below.
    void publishField(const std::string &address, const char *field, const String &value);
    void publishField(const std::string &address, const char *field, const char *value);
    // Float convenience — snprintfs into a 16-byte stack buffer with
    // the requested precision, calls the const char* overload. Default
    // 1 decimal matches the most common pattern. Eliminates the per-
    // call String allocation of `String(v, decimals)`.
    void publishFieldF(const std::string &address, const char *field,
                       float v, int decimals = 1);
    // Integer convenience — same shape, for `String(int)` patterns.
    void publishFieldI(const std::string &address, const char *field, int v);

    // Non-retained event publish — writes {"event_type": ..., ...extra}
    // to <prefix>/<address>/event with retain=false, QoS=1. Consumed
    // by HA's MQTT `event` component (registered via discovery) so
    // automations trigger on the actual edge instead of on a retained
    // binary_sensor going ON at every HA restart. `extra` is a
    // fragment of JSON key/value pairs (no braces, no leading comma)
    // e.g. `"freq_hz":38` — merged into the envelope. Pass nullptr
    // if there's no payload beyond the type.
    void publishEvent(const std::string &address, const char *event_type,
                      const char *extra_json = nullptr);

    // Last received payload on `homeassistant/status` ("online" / "offline"),
    // and when. Used by the wizard's HA-verify step.
    const char *lastHaStatus() const { return haStatus_.c_str(); }
    uint32_t    lastHaStatusMs() const { return haStatusAtMs_; }

private:
    String topicPrefix_;
    String haPrefix_;
    String commandTopic_;   // what setup() last subscribed to
    String statusTopic_;
    String controllerId_;   // "heatsync" or "heatsync_<tag>", from controller_id.h
    bool   haEnabled_     = false;
    bool   writesEnabled_ = false;
    // Antifreeze concentration percent (0/10/20/30/40). Latched from
    // HvacConfig at setup() so recomputeCalorimetric() can pick the
    // right Cp·ρ constant without crossing module boundaries.
    uint8_t glycolPercent_ = 0;
    String haStatus_;
    uint32_t haStatusAtMs_ = 0;
    std::set<std::string> discoveredAddresses_;
    std::set<std::string> discoveredBleMacs_;   // BLE sensors with discovery already published

    void maybePublishDiscovery(const std::string &address);
    // If discovery already published for this address AND all four FSV
    // bounds (heat+DHW min/max) are now known BUT weren't at the
    // discovery-publish time, drop the address from discoveredAddresses_
    // so the next maybePublishDiscovery call re-emits with real bounds.
    // No-op once fsvBoundsAllKnownAtDiscovery latches true. Called from
    // the 0x4250/4251/424E/424F cases in set_custom_sensor.
    void reemitDiscoveryIfBoundsJustCompleted(const std::string &address,
                                              LiveDeviceState &s);
    // Fold elapsed on-time into the session totals for either the
    // backup or the booster resistance heater. Called from the OFF-
    // edge dispatcher AND from publishDhwModelSensors (the 30 s
    // periodic tick) so long "always on" spells still tick forward.
    // Uses the configured nameplate_kW to convert seconds → kWh.
    void accumulateHeaterOnTime(LiveDeviceState &s, bool isBooster);
    // publishField is in the public section above so web_server.cpp can
    // push derived metrics (cycles/hour etc.) from a periodic tick.
    String stateTopic(const std::string &address, const char *field) const;
    String commandTopic(const std::string &address, const char *field) const;
    static String safeId(const std::string &address);

    // Inbound command handling (phase 6)
    void subscribeCommands();
    void handleCommand(const String &topic, const String &payload);
    void dispatchSet(const std::string &address, const String &field, const String &payload);
};

// Compressor cycle counter. Increments on every 0→1 transition of the
// 0x8010 enum across the most-recently-seen outdoor unit. Exposed so
// the load-compensation tick can warn when its writes might be
// aggravating short-cycling. Returns count over the last 60 minutes.
int compressorCyclesLastHour();

#endif // HA_BRIDGE_H
