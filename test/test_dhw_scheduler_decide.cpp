// Host-runnable tests for dhw_scheduler::decide.
//
// The three-case schedule decision (charge / top-up / stand down) is the
// thing the rest of the scheduler is wrapped around — every mode
// (tariff, carbon, efficiency, combo, agile) eventually computes a
// `preferred` bool and feeds it through this function. A bug here is a
// bug in every mode.
//
// The headline regression these tests pin: case 3 (outside window, tank
// warm) used to return without writing anything; the heat pump kept
// reheating to whatever the last window-open tick set (typically Full
// at 55 °C), which defeated the entire schedule. The fix was the
// explicit `wantPower = false` write — test_stand_down_writes_power_off
// is the canary.

#include "src/dhw/decide.h"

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

using dhw_scheduler::Decision;
using dhw_scheduler::decide;

// Build the scheduler config slice we actually consult (everything else
// stays zero-init). Full default = 55, Mid = 45, HardLimit = 40 mirrors
// the firmware's first-boot defaults so the cases below read naturally.
HvacConfig sched_cfg(float full = 55.0f,
                     float mid  = 45.0f,
                     float hard = 40.0f) {
    HvacConfig c{};
    c.dhwSchedFullTarget = full;
    c.dhwSchedMidTarget  = mid;
    c.dhwSchedHardLimit  = hard;
    return c;
}

// ─── Case 1: preferred window → charge to Full ───────────────────────

void test_preferred_window_charges_to_full() {
    auto cfg = sched_cfg();
    auto d = decide(/*preferred*/true, /*tank*/30.0f, cfg);
    CHECK(d.action == Decision::ChargeToFull);
    CHECK(d.writeTarget == true);
    CHECK(d.wantTarget  == 55.0f);
    CHECK(d.wantPower   == true);
}

void test_preferred_overrides_warm_tank() {
    // "Tank is already warmer than Full" is a real situation (user just
    // ran a manual boost). The window is the boss — keep charging to
    // Full, the heat pump's own setpoint logic decides whether to fire.
    auto cfg = sched_cfg();
    auto d = decide(/*preferred*/true, /*tank*/60.0f, cfg);
    CHECK(d.action == Decision::ChargeToFull);
    CHECK(d.wantPower == true);
}

void test_preferred_overrides_cold_tank() {
    // Tank below hard limit but window is open → still ChargeToFull,
    // not EmergencyTopUp. Otherwise we'd never reach Full in cold-snap
    // mornings, defeating the schedule.
    auto cfg = sched_cfg();
    auto d = decide(/*preferred*/true, /*tank*/20.0f, cfg);
    CHECK(d.action == Decision::ChargeToFull);
    CHECK(d.wantTarget == 55.0f);
}

void test_preferred_picks_up_user_full_target() {
    // Config-driven, not constant.
    auto cfg = sched_cfg(/*full*/65.0f, /*mid*/50.0f, /*hard*/35.0f);
    auto d = decide(/*preferred*/true, /*tank*/30.0f, cfg);
    CHECK(d.wantTarget == 65.0f);
}

// ─── Case 2: outside window, tank cold → emergency top-up ────────────

void test_cold_tank_outside_window_tops_up_to_mid() {
    auto cfg = sched_cfg();
    auto d = decide(/*preferred*/false, /*tank*/35.0f, cfg);
    CHECK(d.action == Decision::EmergencyTopUp);
    CHECK(d.writeTarget == true);
    CHECK(d.wantTarget  == 45.0f);
    CHECK(d.wantPower   == true);
}

void test_cold_tank_picks_up_user_mid_target() {
    auto cfg = sched_cfg(/*full*/65.0f, /*mid*/50.0f, /*hard*/35.0f);
    auto d = decide(/*preferred*/false, /*tank*/30.0f, cfg);
    CHECK(d.wantTarget == 50.0f);
}

void test_top_up_threshold_is_strict_less_than() {
    // hardLimit = 40 — tank exactly at 40 should NOT trigger top-up
    // (otherwise the schedule fires on the borderline every cycle and
    // the boundary becomes hysteresis-unstable).
    auto cfg = sched_cfg();
    auto d = decide(/*preferred*/false, /*tank*/40.0f, cfg);
    CHECK(d.action == Decision::StandDown);
}

void test_top_up_just_below_threshold() {
    auto cfg = sched_cfg();
    auto d = decide(/*preferred*/false, /*tank*/39.9f, cfg);
    CHECK(d.action == Decision::EmergencyTopUp);
}

// ─── Case 3: outside window, tank warm → stand down ──────────────────
// THIS IS THE REGRESSION CANARY — see file header.

void test_stand_down_writes_power_off() {
    // Outside window, tank still warm — production MUST signal "power
    // off" so the existing target value doesn't keep the heat pump
    // grinding. writeTarget=false means we leave the existing setpoint
    // alone (it'll be revisited when the window opens), but wantPower
    // MUST be false so an explicit power-off write goes on the wire.
    auto cfg = sched_cfg();
    auto d = decide(/*preferred*/false, /*tank*/50.0f, cfg);
    CHECK(d.action == Decision::StandDown);
    CHECK(d.writeTarget == false);
    CHECK(d.wantPower   == false);
}

void test_stand_down_leaves_target_alone() {
    // wantTarget when writeTarget=false should be NaN — both the
    // contract ("don't read this") AND a load-bearing signal in tick()
    // that no DHW target write is queued onto the bus.
    auto cfg = sched_cfg();
    auto d = decide(/*preferred*/false, /*tank*/55.0f, cfg);
    CHECK(d.writeTarget == false);
    CHECK(std::isnan(d.wantTarget));
}

// ─── Edge cases ──────────────────────────────────────────────────────

void test_nan_tank_falls_to_stand_down() {
    // Defensive: tick() guards against !tank() before calling decide(),
    // but if a future caller forgets the guard, NaN must NOT register
    // as "cold" (NaN < hardLimit is false) and trigger an unnecessary
    // top-up. Pin StandDown so the failure mode is conservative.
    auto cfg = sched_cfg();
    auto d = decide(/*preferred*/false, NAN, cfg);
    CHECK(d.action == Decision::StandDown);
    CHECK(d.wantPower == false);
}

void test_zero_hard_limit_disables_top_up() {
    // Some users set hardLimit = 0 to disable the safety reheat —
    // they're happy to let the tank coast all day outside off-peak.
    // Any positive tank reading should StandDown.
    auto cfg = sched_cfg(/*full*/55.0f, /*mid*/45.0f, /*hard*/0.0f);
    CHECK(decide(false, 1.0f,  cfg).action == Decision::StandDown);
    CHECK(decide(false, 30.0f, cfg).action == Decision::StandDown);
}

}   // namespace

int main() {
    test_preferred_window_charges_to_full();
    test_preferred_overrides_warm_tank();
    test_preferred_overrides_cold_tank();
    test_preferred_picks_up_user_full_target();

    test_cold_tank_outside_window_tops_up_to_mid();
    test_cold_tank_picks_up_user_mid_target();
    test_top_up_threshold_is_strict_less_than();
    test_top_up_just_below_threshold();

    test_stand_down_writes_power_off();
    test_stand_down_leaves_target_alone();

    test_nan_tank_falls_to_stand_down();
    test_zero_hard_limit_disables_top_up();

    if (g_failures) {
        std::fprintf(stderr,
            "dhw_scheduler_decide: %d/%d checks failed\n", g_failures, g_checks);
        return 1;
    }
    std::printf("dhw_scheduler_decide: %d checks passed\n", g_checks);
    return 0;
}
