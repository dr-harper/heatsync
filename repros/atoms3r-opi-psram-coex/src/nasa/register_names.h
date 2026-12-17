#ifndef HEATSYNC_NASA_REGISTER_NAMES_H
#define HEATSYNC_NASA_REGISTER_NAMES_H

#include <cstdint>
#include <cstddef>

// Static lookup table of NASA msgNo → human-readable name. Populated
// from 70p4z/samsung-nasa-mqtt's nasa_messages.py — see ADR-006 for
// the source. Used by /api/sniffer/recent so the engineer view shows
// "INDOOR_OUTER_TEMP" alongside "0x420C" instead of just hex.
//
// Returns nullptr for unknown msgNos (caller falls back to hex). The
// table is sorted by msgNo for binary search; the host-test pins the
// sort property + a few representative lookups.

namespace nasa_names {

struct Entry { uint16_t msgNo; const char *name; };

// Pulled from 70p4z/samsung-nasa-mqtt; trimmed to the registers most
// relevant for EHS heat pumps (the AC-only AHU + cassette entries are
// excluded to keep flash budget tight). Sorted ascending by msgNo for
// std::lower_bound / hand-rolled binary search.
static constexpr Entry TABLE[] = {
    {0x4000, "OP_POWER"},
    {0x4001, "OP_MODE"},
    {0x4002, "OP_MODE_REAL"},
    {0x4006, "FAN_MODE"},
    {0x4011, "LOUVER_HL_SWING"},
    {0x402E, "DEFROST_STATE"},
    {0x4038, "HUMIDITY_PCT"},
    {0x4046, "QUIET_MODE"},
    {0x4060, "ALT_MODE"},
    {0x4065, "WATER_HEATER_POWER"},
    {0x4066, "WATER_HEATER_MODE"},
    {0x4067, "VALVE_3WAY"},
    {0x4068, "SOLAR_PUMP"},
    {0x406C, "BACKUP_HEATER"},
    {0x406E, "QUIET_MODE_ALT"},
    {0x4087, "BOOSTER_HEATER"},
    {0x4089, "PUMP"},
    {0x4093, "CURVE_TYPE"},
    {0x4099, "FSV_3041_DISINFECT_ENABLED"},
    {0x409A, "FSV_3042_DISINFECT_DAY"},
    {0x40C4, "PUMP_PWM"},
    {0x4111, "OP_AUTO_CLEAN"},
    {0x411E, "OP_POWER_ZONE2"},
    {0x4129, "QUIET_LEVEL"},
    {0x4201, "TEMP_TARGET"},
    {0x4202, "TEMP_DISCHARGE_REQUEST"},
    {0x4203, "TEMP_ROOM"},
    {0x4204, "MOD_CURRENT_TEMP"},
    {0x4205, "TEMP_EVA_IN"},
    {0x4206, "TEMP_EVA_OUT"},
    {0x420B, "TEMP_DISCHARGE"},
    {0x420C, "INDOOR_OUTER_TEMP"},
    {0x4211, "CAPACITY_REQUEST"},
    {0x4212, "CAPACITY_ABSOLUTE"},
    {0x4217, "EEV_VALUE_1"},
    {0x4218, "EEV_VALUE_2"},
    {0x4229, "MODEL_INFORMATION"},
    {0x4235, "TEMP_WATER_HEATER_TARGET"},
    {0x4236, "TEMP_WATER_IN"},
    {0x4237, "TEMP_WATER_TANK"},
    {0x4238, "TEMP_WATER_OUT"},
    {0x4239, "TEMP_WATER_OUT2"},
    {0x4247, "TEMP_WATER_OUTLET_TARGET"},
    {0x4248, "WATER_LAW_OFFSET"},
    {0x424A, "FSV_1011"},
    {0x424B, "FSV_1012"},
    {0x424C, "FSV_1021"},
    {0x424D, "FSV_1022"},
    {0x424E, "FSV_1031_DHW_MAX"},
    {0x424F, "FSV_1032_DHW_MIN"},
    {0x4250, "FSV_1041_HEAT_MAX"},
    {0x4251, "FSV_1042_HEAT_MIN"},
    {0x4252, "FSV_1051"},
    {0x4253, "FSV_1052"},
    {0x4254, "FSV_2011_CURVE_AMB_MAX"},
    {0x4255, "FSV_2012_CURVE_AMB_MIN"},
    {0x4256, "FSV_2021_CURVE_WL1_FLOW_MAX"},
    {0x4257, "FSV_2022_CURVE_WL1_FLOW_MIN"},
    {0x4258, "FSV_2031_CURVE_WL2_FLOW_MAX"},
    {0x4259, "FSV_2032_CURVE_WL2_FLOW_MIN"},
    {0x425A, "FSV_2051"},
    {0x425B, "FSV_2052"},
    {0x4260, "FSV_3021"},
    {0x4261, "FSV_3022"},
    {0x4262, "FSV_3023"},
    {0x4269, "FSV_3043_DISINFECT_HOUR"},
    {0x426A, "FSV_3044_DISINFECT_TARGET"},
    {0x426B, "FSV_3045_DISINFECT_DURATION"},
    {0x4273, "FSV_5011_WATEROUT_COOL"},
    {0x4274, "FSV_5012_ROOM_COOL"},
    {0x4275, "FSV_5013_WATEROUT_HEAT"},
    {0x4276, "FSV_5014_ROOM_HEAT"},
    {0x4277, "FSV_5015_COOL_WL1"},
    {0x4278, "FSV_5016_COOL_WL2"},
    {0x4279, "FSV_5017_HEAT_WL1"},
    {0x427A, "FSV_5018_HEAT_WL2"},
    {0x427B, "FSV_5019_DHW_TANK"},
    {0x427F, "WATER_LAW_TARGET"},
    {0x4284, "INDOOR_POWER_CONSUMPTION"},
    {0x4286, "FSV_4042_DELTA_T_HEAT"},
    {0x4287, "FSV_4043_DELTA_T_COOL"},
    {0x4288, "FSV_4045_MIXING_VALVE_INTERVAL"},
    {0x4289, "FSV_4046_MIXING_VALVE_RUNNING"},
    {0x428A, "FSV_4052_PUMP_DELTA_T"},
    {0x428C, "TEMP_MIXING_VALVE"},
    {0x42CE, "FSV_3046"},
    {0x42D4, "TEMP_ROOM_ZONE2"},
    {0x42D6, "TEMP_TARGET_ZONE2"},
    {0x42D7, "WATER_OUTLET_TARGET_ZONE2"},
    {0x42D8, "WATER_OUTLET_ZONE1"},
    {0x42D9, "WATER_OUTLET_ZONE2"},
    {0x42E8, "FLOW_SENSOR_VOLTAGE"},
    {0x42E9, "FLOW_SENSOR_CALC"},
    {0x42F1, "OUT_COMP_FREQ_RATE_CONTROL"},
    // Outdoor segment (10.xx.xx) — common reads we surface.
    {0x8010, "OUTDOOR_COMP_ON"},
    {0x8202, "OUTDOOR_COMP_COUNT"},
    {0x8204, "OUTDOOR_SENSOR_AIRTEMP"},
    {0x821A, "OUTDOOR_SUCTION_TEMP"},
    {0x8229, "OUTDOOR_EEV_MAIN"},
    {0x8236, "OUTDOOR_COMP_FREQ_ORDER"},
    {0x8237, "OUTDOOR_COMP_FREQ_TARGET"},
    {0x8238, "OUTDOOR_COMP_FREQ"},
    {0x823D, "OUTDOOR_FAN_RPM"},
    {0x829F, "OUTDOOR_HIGH_SAT_TEMP"},
    {0x82A0, "OUTDOOR_LOW_SAT_TEMP"},
    {0x82BC, "OUTDOOR_PROJECT_CODE"},
    {0x82E3, "OUTDOOR_CAPACITY_KW"},
};

static constexpr size_t TABLE_LEN = sizeof(TABLE) / sizeof(TABLE[0]);

// Binary-search lookup. Returns nullptr when msgNo is not in the table.
// The table MUST be sorted ascending by msgNo (verified by host test).
inline const char *messageName(uint16_t msgNo) {
    size_t lo = 0, hi = TABLE_LEN;
    while (lo < hi) {
        size_t mid = (lo + hi) / 2;
        if (TABLE[mid].msgNo == msgNo) return TABLE[mid].name;
        if (TABLE[mid].msgNo < msgNo) lo = mid + 1;
        else                          hi = mid;
    }
    return nullptr;
}

}   // namespace nasa_names

#endif   // HEATSYNC_NASA_REGISTER_NAMES_H
