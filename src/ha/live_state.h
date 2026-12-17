#ifndef LIVE_STATE_H
#define LIVE_STATE_H

#include <Arduino.h>
#include <string>
#include <vector>
#include "src/nasa/protocol.h"

// Snapshot of the most recent values seen on the bus for one indoor or
// outdoor address. Populated by HaBridge as NASA messages arrive. Floats
// default to NaN — meaning "we haven't seen this yet" — and the JSON
// serialiser emits `null` for those. Integer / enum fields use explicit
// `_set` flags for the same reason.
struct LiveDeviceState {
    // Address is the std::map key in live_state.cpp; callers always have
    // it in scope when they look up a LiveDeviceState (via
    // liveStateGet(addr) / liveStateFor(addr)) so duplicating it here was
    // pure waste — ~48 B of std::string overhead per indoor + outdoor unit.

    // Indoor unit primary state
    bool    powerSet = false;
    bool    power = false;
    bool    modeSet = false;
    esphome::samsung_ac::Mode mode = esphome::samsung_ac::Mode::Unknown;
    bool    fanSet = false;
    esphome::samsung_ac::FanMode fan = esphome::samsung_ac::FanMode::Unknown;

    // Temperatures
    float   roomTemp     = NAN;
    float   targetTemp   = NAN;
    float   outdoorTemp  = NAN;
    float   evaIn        = NAN;
    float   evaOut       = NAN;

    // Heating water loop
    float   flowTarget   = NAN;     // VAR_in_temp_water_outlet_target_f (0x4247)
    float   flowActual   = NAN;     // VAR_IN_TEMP_WATER_OUT_F           (0x4238)
    float   waterInlet   = NAN;     // ~0x4236

    // Hot water / DHW
    float   tankTemp     = NAN;     // VAR_in_temp_water_tank_f          (0x4237)
    float   dhwTarget    = NAN;     // VAR_in_temp_water_heater_target_f (0x4235)
    bool    dhwPowerSet  = false;
    bool    dhwPower     = false;
    bool    dhwModeSet   = false;
    esphome::samsung_ac::WaterHeaterMode dhwMode =
        esphome::samsung_ac::WaterHeaterMode::Unknown;

    // Anti-legionella cluster (FSV3041–3046). Polled by fsvPoller, read
    // off the bus when the wired remote broadcasts. Each *Set flag
    // means "we've actually seen this value from the bus" — UI uses
    // it to distinguish "default 0" from "haven't seen yet".
    bool    disinfectionEnabledSet  = false;
    bool    disinfectionEnabled     = false;       // 0x4099
    bool    disinfectionDaySet      = false;
    int     disinfectionDay         = -1;          // 0x409A · 0=Sun..6=Sat, 7=Every
    bool    disinfectionHourSet     = false;
    int     disinfectionHour        = -1;          // 0x4269 · 0-23
    float   disinfectionTargetC     = NAN;         // 0x426A · /10
    bool    disinfectionDurationSet = false;
    int     disinfectionDurationMin = -1;          // 0x426B

    // Outdoor unit
    float   powerW       = NAN;
    float   energyKwh           = NAN;     // 0x8414 — lifetime consumed (kWh elec)
    float   energyGeneratedKwh  = NAN;     // 0x4427 — lifetime produced (kWh thermal)
    float   currentA            = NAN;
    float   voltageV            = NAN;
    // Unit identity — broadcast occasionally by the outdoor unit.
    float   productCapaKw       = NAN;     // 0x82E3 / 10  (e.g. 12.0)
    int     compCount           = -1;      // 0x8202 — number of compressors
    int     projectCode         = -1;      // 0x82BC — Samsung's internal model code
    int     oduMode      = -1;      bool oduModeSet  = false;
    int     heatCool     = -1;      bool heatCoolSet = false;

    // Health — the last error code seen from the outdoor unit.
    // errorPrevCode + errorActiveSinceSec + errorClearedTodayCount
    // support the fault entity's json_attributes payload so HA
    // automations can distinguish "just cleared" from "long-standing"
    // and count noisy repeated clears (a symptom of intermittent
    // sensor issues).
    int      errorCode              = 0;
    bool     errorSet               = false;
    int      errorPrevCode          = 0;    // last code seen before the current one
    uint32_t errorActiveSinceSec    = 0;    // seconds-since-boot the current code went active; 0 if OK
    uint32_t errorClearedTodayCount = 0;    // count of 0↔nonzero transitions within the current UTC day
    uint32_t errorClearedTodayDay   = 0;    // UTC day-of-year for the counter's current window

    // A/C-ish callbacks that some Samsung units still send (heat-pump variants
    // rarely fire these but plumbing is cheap and lets the UI surface them
    // when they're non-trivial).
    float   humidity     = NAN;     // ENUM_in_state_humidity_percent (0x4038)
    int     altMode      = -1;      bool altModeSet      = false;
    bool    swingV       = false;   bool swingVSet       = false;
    bool    swingH       = false;   bool swingHSet       = false;

    // Water-law (heating curve) — the offset the wired remote presents as
    // a ±5 °C dial, identified via 70p4z/samsung-nasa-mqtt.
    float   waterLawOffset = NAN;   // 0x4248 — signed, /10, range ±5.0 °C
    float   waterLawTarget = NAN;   // 0x427F — read-only, what the curve currently computes

    // Quiet / silence mode cluster. Samsung's catalog has two on/off enums
    // and a level — they may map to different sub-features (forced quiet
    // vs scheduled vs level-based). We capture all three so we can
    // disambiguate empirically per firmware.
    bool    quietMode       = false; bool quietModeSet      = false;  // 0x4046 (ENUM_in_silence)
    bool    quietModeAlt    = false; bool quietModeAltSet   = false;  // 0x406E ("in quiet mode")
    int     quietLevel      = -1;    bool quietLevelSet     = false;  // 0x4129 (silence level)

    // Calorimetric thermal output, derived from flow rate × ΔT × Cp.
    // For pure water (no glycol) the heat capacity constant is 4186 J/(kg·K)
    // and density ~990 kg/m³ near 40 °C, so Q (W) ≈ flow_L_per_min × ΔT × 69.77.
    // Recomputed whenever any of flowRate, flowActual, waterInlet updates;
    // independent of Samsung's lifetime kWh counter (cross-check).
    float   thermalW        = NAN;  // derived — instantaneous W

    // Heating-curve shape (FSV2011/2012/2021/2022/2031/2032/2041). Polled
    // by fsvPoller. The four flow-temp bounds are signed × 10 °C, the
    // ambient bounds are signed × 10 °C, FSV2041 is an enum (1=WL1 floor,
    // 2=WL2 rads). Used by /heating's curve editor to seed live inputs.
    int     curveType         = -1;  bool curveTypeSet = false;  // 0x4093
    float   curveAmbMax       = NAN;                             // 0x4254 (FSV2011) — coldest outdoor
    float   curveAmbMin       = NAN;                             // 0x4255 (FSV2012) — warmest outdoor
    float   curveWl1FlowMax   = NAN;                             // 0x4256 (FSV2021) — UFH max flow
    float   curveWl1FlowMin   = NAN;                             // 0x4257 (FSV2022) — UFH min flow
    float   curveWl2FlowMax   = NAN;                             // 0x4258 (FSV2031) — rads max flow
    float   curveWl2FlowMin   = NAN;                             // 0x4259 (FSV2032) — rads min flow

    // Heat-pump deep diagnostics — sourced via set_custom_sensor from the
    // wider NASA register set (see live_state.cpp for the full mapping).
    // Discovered via cross-referencing betaphi/NASAKit's register table.
    bool    pumpOn       = false;   bool pumpOnSet       = false;   // 0x4089
    int     pumpPwm      = -1;      bool pumpPwmSet      = false;   // 0x40C4
    float   flowRate     = NAN;                                     // 0x42E9 L/min
    float   flowSensorV  = NAN;                                     // 0x42E8 raw V
    int     valve3Way    = -1;      bool valve3WaySet    = false;   // 0x4067
    int     defrostState = -1;      bool defrostSet      = false;   // 0x402E
    float   compFreq     = NAN;                                     // 0x8238 Hz
    float   compFreqTarget = NAN;                                   // 0x8237
    float   compFreqOrder  = NAN;                                   // 0x8236
    bool    compOn       = false;   bool compOnSet       = false;   // 0x8010
    int     fanRpm       = -1;      bool fanRpmSet       = false;   // 0x823D
    int     eevMain      = -1;      bool eevMainSet      = false;   // 0x8229
    int     eevIndoor    = -1;      bool eevIndoorSet    = false;   // 0x4217
    float   dischargeTemp = NAN;                                    // 0x420B
    float   suctionTemp   = NAN;                                    // 0x821A
    float   highSatTemp   = NAN;                                    // 0x829F
    float   lowSatTemp    = NAN;                                    // 0x82A0

    // Compressor dome temperature — VAR_out_sensor_top1 (0x8280).
    // Textbook end-of-life signal for scroll compressors: sustained
    // >105 °C indicates the internal thermal reflux stage, meaning
    // the compressor is being asked to modulate outside its
    // ambient/load envelope. Repeated exposure ages the bearing surface
    // and shortens compressor life; catching it early lets an owner
    // recalibrate the curve or an engineer diagnose the cause before
    // the unit hard-fails.
    float    compDomeTemp        = NAN;                             // 0x8280 / 10
    uint32_t domeOverTempSinceMs = 0;    // 0 = not in alert
    bool     domeOverTempActive  = false;

    // Electric resistance heaters — answer "why did power jump?"
    // when the heat pump can't reach DHW target alone or when the
    // outdoor air is too cold for space heating.
    //   backupHeater   — inline (BUH), assists space-heating in
    //                    cold weather (configurable via FSV3031/3041)
    //   boosterHeater  — DHW tank immersion (BU2), supplements
    //                    DHW above a configurable threshold (FSV4011/
    //                    4012) and for legionella cycles
    bool    backupHeater   = false;  bool backupHeaterSet   = false;  // 0x406C
    bool    boosterHeater  = false;  bool boosterHeaterSet  = false;  // 0x4087

    // Backup + booster resistance-heater accumulators. On each 0→1
    // edge, backupOnSinceMs / boosterOnSinceMs is stamped with
    // millis(). Elapsed time × nameplate kW is added to the session
    // totals below on OFF edges and on the 30-s periodic tick (so
    // long "always on" spells don't lose their heat). lastAccumMs
    // is the marker for how much of the current on-spell has already
    // been folded into the totals — resets to millis() on each
    // 0→1 edge and each periodic tick.
    //
    // Not persisted across reboots (RAM-only). HA sensors are
    // published with state_class=total_increasing so a reboot-reset
    // to 0 is treated as a total_increasing reset event rather than
    // a data spike, but a user watching the Energy dashboard will
    // see a gap. Persistence via a new NVS blob is a documented
    // follow-up (see project_backup_heater_accumulator memory).
    uint32_t backupLastAccumMs   = 0;
    uint32_t boosterLastAccumMs  = 0;
    float    backupSessionKwh    = 0;
    float    boosterSessionKwh   = 0;
    uint32_t backupSessionSec    = 0;
    uint32_t boosterSessionSec   = 0;

    // Indoor-side "outer" temperature — separate sensor from the outdoor
    // unit's 0x8204. On NASA EHS systems the indoor unit holds its own
    // outer-air thermistor (often the wired-remote's external probe).
    // Active register: changes ~once per second on a settled system.
    float   indoorOuterTemp     = NAN;  bool indoorOuterTempSet     = false;  // 0x420C / 10

    // Rated capacity in kW broadcast by the indoor unit (separate from
    // the outdoor's 0x82E3 productCapaKw — useful when only one is
    // available). The dashboard's app-bar "X kW NASA HP" line can pull
    // from here instead of a hardcoded constant.
    float   indoorCapacityKw    = NAN;  bool indoorCapacityKwSet    = false;  // 0x4212 / 10

    // Indoor model identifier — a raw integer Samsung's catalogue uses
    // to disambiguate AE060/AE080/AE120/etc. variants. Decoder lives at
    // the UI layer; here we just persist the code.
    int     indoorModelCode     = -1;   bool indoorModelCodeSet     = false;  // 0x4229 raw int

    // Modulation demand — how much of nameplate capacity the outdoor
    // unit is currently being asked for. Broadcast by the outdoor unit
    // (address 20.xx.xx) roughly every 15s on a running system, 0 at
    // idle. Raw value observed as 0-100, treated as a percentage.
    // Enables downstream reliability tracking (capacity requested vs
    // delivered, short-cycle detection, modulation deadband analysis).
    float   capacityRequestPct  = NAN;  bool capacityRequestPctSet  = false;  // 0x4211 raw %

    // Instantaneous electrical power drawn by the indoor unit itself
    // (controller PCB + circulation pump + any always-on aux). Adds to
    // the outdoor powerW to give whole-system COP rather than
    // ODU-only. Not broadcast on Samsung EHS E-series firmware
    // variants (E600A/E700A observed silent — see ADR-006). Reads as
    // NaN on those units; consumers must degrade gracefully.
    float   indoorPowerW        = NAN;  bool indoorPowerWSet        = false;  // 0x4284 raw W

    // Setpoint bounds the firmware reports as legal (FSV_1xxx family).
    // Used to auto-bound dashboard sliders so a user can't request a
    // value the unit will silently reject. Min/max per mode (room temp
    // for heating + cooling, DHW target). Values × 10 °C.
    float   fsvHeatTargetMax    = NAN;  bool fsvHeatTargetMaxSet    = false;  // 0x4250 (FSV_1041)
    float   fsvHeatTargetMin    = NAN;  bool fsvHeatTargetMinSet    = false;  // 0x4251 (FSV_1042)
    float   fsvDhwTargetMax     = NAN;  bool fsvDhwTargetMaxSet     = false;  // 0x424E (FSV_1031)
    float   fsvDhwTargetMin     = NAN;  bool fsvDhwTargetMinSet     = false;  // 0x424F (FSV_1032)
    // Snapshot of "were all four FSV bounds known at discovery
    // publication time?". Used by ha_bridge to re-emit HA discovery
    // once when bounds arrive after the initial publish, so
    // climate/water_heater sliders auto-bound to the firmware's
    // legal range (16..30 / 30..65 defaults otherwise).
    bool    fsvBoundsAllKnownAtDiscovery = false;

    // Zone 2 cluster — for multi-zone EHS installs. NaN on single-zone
    // (our test unit reports 65036 == 0xFE0C sentinel for "unused").
    // Populating these requires no UI work right now; future commits
    // can render a Zone 2 hero on the dashboard when these aren't NaN.
    float   tempRoomZone2       = NAN;  bool tempRoomZone2Set       = false;  // 0x42D4 / 10
    float   tempTargetZone2     = NAN;  bool tempTargetZone2Set     = false;  // 0x42D6 / 10
    float   tempWaterOutletTargetZone2 = NAN; bool tempWaterOutletTargetZone2Set = false;  // 0x42D7 / 10
    float   tempWaterOutletZone1 = NAN;  bool tempWaterOutletZone1Set = false;  // 0x42D8 / 10
    float   tempWaterOutletZone2 = NAN;  bool tempWaterOutletZone2Set = false;  // 0x42D9 / 10

    uint32_t lastUpdateMs = 0;
};

// Mutators called from HaBridge.
LiveDeviceState &liveStateFor(const std::string &address);
void touchLiveState(const std::string &address);

// Read-only access
std::vector<std::string> liveAddresses();
const LiveDeviceState   *liveStateGet(const std::string &address);

#endif // LIVE_STATE_H
