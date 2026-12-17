// Host-runnable tests for the Samsung NASA enum ↔ string conversions.
//
// These map between Samsung's protocol enums and the strings that go
// out over MQTT into Home Assistant. A typo here ("heat" vs "Heat",
// "Power" vs "power") silently breaks the HA integration — the user's
// climate card stops reflecting state, or rejects writes that the
// firmware thinks should work. Cheap to test, real bug class.

#include "src/nasa/conversions.h"

#include <cstdio>
#include <string>

namespace {

int g_failures = 0;
int g_checks   = 0;

#define CHECK(cond)                                                    \
    do {                                                               \
        ++g_checks;                                                    \
        if (!(cond)) {                                                 \
            ++g_failures;                                              \
            std::fprintf(stderr,                                       \
                "  FAIL  %s:%d: %s\n", __FILE__, __LINE__, #cond);     \
        }                                                              \
    } while (0)

using esphome::samsung_ac::Mode;
using esphome::samsung_ac::WaterHeaterMode;
using esphome::samsung_ac::FanMode;
using esphome::samsung_ac::str_to_mode;
using esphome::samsung_ac::mode_to_str;
using esphome::samsung_ac::str_to_water_heater_mode;
using esphome::samsung_ac::water_heater_mode_to_str;
using esphome::samsung_ac::fanmode_to_custom_climatefanmode;
using esphome::samsung_ac::customfanmode_to_fanmode;

// ─── Mode round-trip ─────────────────────────────────────────────────

void test_mode_round_trip_all_known() {
    // Every named Mode value round-trips through its string label.
    // Anchors the strings exactly — HA's climate card cares about
    // case ("Heat" not "heat") and exact spelling.
    Mode all[] = { Mode::Auto, Mode::Cool, Mode::Dry, Mode::Fan, Mode::Heat };
    for (Mode m : all) {
        CHECK(str_to_mode(mode_to_str(m)) == m);
    }
}

void test_mode_strings_are_capitalised() {
    // Pin the exact wire shape so HA-side automation rules don't
    // silently break if anyone reformats the conversion table.
    CHECK(mode_to_str(Mode::Auto) == "Auto");
    CHECK(mode_to_str(Mode::Cool) == "Cool");
    CHECK(mode_to_str(Mode::Dry)  == "Dry");
    CHECK(mode_to_str(Mode::Fan)  == "Fan");
    CHECK(mode_to_str(Mode::Heat) == "Heat");
}

void test_mode_unknown_maps_to_unknown_string() {
    CHECK(mode_to_str(Mode::Unknown) == "Unknown");
    // ...and the sentinel value beyond the named enums also falls
    // through the default branch. Cast through int to dodge the
    // strong-typing of `enum class`.
    Mode bogus = (Mode)42;
    CHECK(mode_to_str(bogus) == "Unknown");
}

void test_mode_unrecognised_string_maps_to_unknown() {
    CHECK(str_to_mode("")          == Mode::Unknown);
    CHECK(str_to_mode("auto")      == Mode::Unknown);   // case-sensitive
    CHECK(str_to_mode("HEAT")      == Mode::Unknown);
    CHECK(str_to_mode("Off")       == Mode::Unknown);
    CHECK(str_to_mode("garbage")   == Mode::Unknown);
}

// ─── WaterHeaterMode round-trip ──────────────────────────────────────

void test_water_heater_mode_round_trip_all_known() {
    WaterHeaterMode all[] = {
        WaterHeaterMode::Eco,
        WaterHeaterMode::Standard,
        WaterHeaterMode::Power,
        WaterHeaterMode::Force,
    };
    for (auto m : all) {
        CHECK(str_to_water_heater_mode(water_heater_mode_to_str(m)) == m);
    }
}

void test_water_heater_mode_strings_pinned() {
    CHECK(water_heater_mode_to_str(WaterHeaterMode::Eco)      == "Eco");
    CHECK(water_heater_mode_to_str(WaterHeaterMode::Standard) == "Standard");
    CHECK(water_heater_mode_to_str(WaterHeaterMode::Power)    == "Power");
    CHECK(water_heater_mode_to_str(WaterHeaterMode::Force)    == "Force");
}

void test_water_heater_mode_unknown_paths() {
    CHECK(water_heater_mode_to_str(WaterHeaterMode::Unknown) == "Unknown");
    CHECK(str_to_water_heater_mode("")          == WaterHeaterMode::Unknown);
    CHECK(str_to_water_heater_mode("eco")       == WaterHeaterMode::Unknown);
    CHECK(str_to_water_heater_mode("standard")  == WaterHeaterMode::Unknown);
    CHECK(str_to_water_heater_mode("ECO")       == WaterHeaterMode::Unknown);
}

// ─── FanMode (asymmetric — only Turbo is custom-named) ───────────────
// These two are NOT symmetric round-trips like the others; the upstream
// code only mints a custom name for Turbo, and customfanmode_to_fanmode
// only recognises "Turbo" and defaults everything else to Auto. Pin
// both shapes so a future "make this symmetric" change is intentional.

void test_fanmode_only_turbo_gets_custom_string() {
    CHECK(fanmode_to_custom_climatefanmode(FanMode::Turbo) == "Turbo");
    // Every other FanMode maps to "" (empty string).
    CHECK(fanmode_to_custom_climatefanmode(FanMode::Auto)    == "");
    CHECK(fanmode_to_custom_climatefanmode(FanMode::Low)     == "");
    CHECK(fanmode_to_custom_climatefanmode(FanMode::Mid)     == "");
    CHECK(fanmode_to_custom_climatefanmode(FanMode::High)    == "");
    CHECK(fanmode_to_custom_climatefanmode(FanMode::Off)     == "");
    CHECK(fanmode_to_custom_climatefanmode(FanMode::Unknown) == "");
}

void test_customfanmode_only_turbo_round_trips_others_become_auto() {
    CHECK(customfanmode_to_fanmode("Turbo") == FanMode::Turbo);
    // Every other input — known FanMode labels, empty, garbage —
    // falls through to FanMode::Auto, NOT Unknown. Bug-class
    // documentation: a stray "Off" sent from HA becomes Auto here.
    CHECK(customfanmode_to_fanmode("")        == FanMode::Auto);
    CHECK(customfanmode_to_fanmode("Auto")    == FanMode::Auto);
    CHECK(customfanmode_to_fanmode("Low")     == FanMode::Auto);
    CHECK(customfanmode_to_fanmode("Off")     == FanMode::Auto);
    CHECK(customfanmode_to_fanmode("turbo")   == FanMode::Auto);   // case
    CHECK(customfanmode_to_fanmode("garbage") == FanMode::Auto);
}

}   // namespace

int main() {
    test_mode_round_trip_all_known();
    test_mode_strings_are_capitalised();
    test_mode_unknown_maps_to_unknown_string();
    test_mode_unrecognised_string_maps_to_unknown();

    test_water_heater_mode_round_trip_all_known();
    test_water_heater_mode_strings_pinned();
    test_water_heater_mode_unknown_paths();

    test_fanmode_only_turbo_gets_custom_string();
    test_customfanmode_only_turbo_round_trips_others_become_auto();

    if (g_failures) {
        std::fprintf(stderr,
            "nasa_conversions: %d/%d checks failed\n", g_failures, g_checks);
        return 1;
    }
    std::printf("nasa_conversions: %d checks passed\n", g_checks);
    return 0;
}
