// Host-runnable tests for dhw_model::reheatMinForVolume.
//
// The DHW scheduler uses this to size its "preferred" window — under
// EFFICIENCY/COMBO/AGILE modes the window must be wide enough to fully
// reheat the tank from Mid → Full, or the schedule is useless. A bug
// here either oversizes the window (wasting off-peak hours) or
// undersizes it (tank doesn't reach Full → user notices cold showers).
//
// The function is a header-only inline (no src/ .cpp link needed). The
// stateful version, bestReheatMin(), wraps this with a bestVolumeL()
// read — that's tested via on-device flow, not here.

#include "src/analysis/dhw_model.h"

#include <cmath>
#include <cstdio>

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

void test_nan_volume_returns_zero() {
    // Production contract: caller (bestReheatMin) feeds NaN when no
    // volume estimate is available; helper must signal "I don't know"
    // by returning 0 so the scheduler falls back to its 60-min default.
    CHECK(dhw_model::reheatMinForVolume(NAN, 55.0f, 45.0f) == 0);
}

void test_typical_180l_tank() {
    // 180 L tank, 10 °C rise (Mid 45 → Full 55), 8 kW assumed thermal:
    //   minutes = (180 × 4186 × 10) / (8000 × 60) ≈ 15.7
    // Clamped up to the 20-minute floor.
    auto m = dhw_model::reheatMinForVolume(180.0f, 55.0f, 45.0f);
    CHECK(m == 20);
}

void test_dt_floor_at_5C() {
    // If the user sets Full == Mid (or Full < Mid), the maths would
    // collapse to 0 or negative. The floor keeps a positive window.
    // 180 L × 4186 × 5 / 480000 ≈ 7.85 min → clamps to 20 min floor.
    CHECK(dhw_model::reheatMinForVolume(180.0f, 50.0f, 50.0f) == 20);
    CHECK(dhw_model::reheatMinForVolume(180.0f, 45.0f, 55.0f) == 20);   // inverted
}

void test_realistic_300l_tank_unclamped_region() {
    // 300 L × 10 °C → minutes ≈ 26.16 — past the 20-min floor but well
    // below the 180-min cap, so this is the only "unclamped" arithmetic
    // test. If anyone tweaks the constants (4186 or ASSUMED_W) without
    // looking, this assertion is the canary.
    auto m = dhw_model::reheatMinForVolume(300.0f, 55.0f, 45.0f);
    CHECK(m == 26);
}

void test_huge_tank_caps_at_180() {
    // A 5,000 L commercial tank would predict ~436 min — well past the
    // 3-hour cap. The cap is there so a misconfigured volume doesn't
    // turn the off-peak window into a 24-hour all-day preference.
    auto m = dhw_model::reheatMinForVolume(5000.0f, 55.0f, 45.0f);
    CHECK(m == 180);
}

void test_zero_volume_yields_floor() {
    // 0 L volume isn't reachable in production (bestVolumeL returns NaN
    // or positive) but if a future caller passes 0, the formula gives 0
    // minutes, which then clamps UP to the 20-min floor. Documented so
    // a future "don't clamp zero" change can be considered intentionally.
    CHECK(dhw_model::reheatMinForVolume(0.0f, 55.0f, 45.0f) == 20);
}

void test_large_delta_t_scales_linearly() {
    // Δt doubles → minutes double (up to the cap). 180 L:
    //   Δt = 10 → 15.7 min, clamps to 20
    //   Δt = 30 → 47.1 min, no clamp
    //   Δt = 60 → 94.2 min, no clamp
    auto m30 = dhw_model::reheatMinForVolume(180.0f, 60.0f, 30.0f);
    auto m60 = dhw_model::reheatMinForVolume(180.0f, 90.0f, 30.0f);
    CHECK(m30 == 47);
    CHECK(m60 == 94);
}

}   // namespace

int main() {
    test_nan_volume_returns_zero();
    test_typical_180l_tank();
    test_dt_floor_at_5C();
    test_realistic_300l_tank_unclamped_region();
    test_huge_tank_caps_at_180();
    test_zero_volume_yields_floor();
    test_large_delta_t_scales_linearly();

    if (g_failures) {
        std::fprintf(stderr,
            "reheat_minutes: %d/%d checks failed\n", g_failures, g_checks);
        return 1;
    }
    std::printf("reheat_minutes: %d checks passed\n", g_checks);
    return 0;
}
