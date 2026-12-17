// Host-runnable tests for load_comp::computeOffset.
//
// computeOffset is the single owner of the water-law-offset register
// value — every other writer (night uplift, tariff boost, manual
// override) feeds it as one of the four additive terms. A bug here
// either underwrites the offset (heating too cold during off-peak,
// no actual boost) or overwrites it (system runs flat-out at the
// upper rail, defeating the proportional loop).
//
// The constants on the contract — SLEW (1 °C/tick), [-5, +5] hard
// clamp, 0.5 °C quantum — are part of the header so anyone reasoning
// about the controller's authority can see them. These tests pin both
// the formula and those constants.

#include "src/heat/load_comp.h"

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

// FP-tolerant equality for half-degree quantised outputs.
bool eq(float a, float b) { return std::fabs(a - b) < 1e-4f; }

// ─── Additive shape ──────────────────────────────────────────────────

void test_zero_terms_returns_zero() {
    // Cold-start state: no proportional or derivative input, no boost.
    CHECK(eq(load_comp::computeOffset(0, 0, 0, 0, 0.0f), 0.0f));
}

void test_terms_sum_additively() {
    // raw = pTerm − dTerm + tariffBoost + nightTerm.
    // (1.0 − 0.3 + 0.5 + 0.4) = 1.6 → quantises to 1.5 (nearest 0.5
    // with banker-style roundf: 1.6 rounds to 1.5? No — roundf goes to
    // 2.0 at 1.75. 1.6/0.5 = 3.2, round(3.2)=3, ×0.5 = 1.5).
    auto v = load_comp::computeOffset(1.0f, 0.3f, 0.5f, 0.4f, /*prev*/0.0f);
    // Slew limits raw to prev ± 1 = [-1, +1], so 1.6 clamps to 1.0
    // BEFORE quantise. Result: 1.0.
    CHECK(eq(v, 1.0f));
}

void test_negative_d_term_subtracts() {
    // dTerm is subtracted — a positive dTerm should drive the offset
    // DOWN, the opposite of pTerm. (pTerm − dTerm) where both are 1.0
    // → 0 raw, no other terms → 0.
    CHECK(eq(load_comp::computeOffset(1.0f, 1.0f, 0, 0, 0.0f), 0.0f));
}

// ─── Slew limit ──────────────────────────────────────────────────────

void test_slew_limits_to_prev_plus_one() {
    // prev = 0, demand way up (raw = 10) → must clamp to prev + 1 = 1.
    auto v = load_comp::computeOffset(10.0f, 0, 0, 0, 0.0f);
    CHECK(eq(v, 1.0f));
}

void test_slew_limits_to_prev_minus_one() {
    // prev = 3, demand crashes (raw = -10) → clamp to prev - 1 = 2.
    auto v = load_comp::computeOffset(-10.0f, 0, 0, 0, 3.0f);
    CHECK(eq(v, 2.0f));
}

void test_within_slew_passes_through() {
    // prev = 0, demand = 0.5 — inside ±1 — should reach the output
    // unchanged (after quantise to half-step).
    auto v = load_comp::computeOffset(0.5f, 0, 0, 0, 0.0f);
    CHECK(eq(v, 0.5f));
}

// ─── Hard clamp ──────────────────────────────────────────────────────

void test_hard_clamp_upper_rail() {
    // Walk the previous tick up to the rail to defeat the slew limit:
    // prev = 4.5, demand = +5.5. Slew allows [3.5, 5.5], then hard
    // clamp pulls down to OFFSET_MAX (5.0).
    auto v = load_comp::computeOffset(5.5f, 0, 0, 0, 4.5f);
    CHECK(eq(v, load_comp::OFFSET_MAX));
}

void test_hard_clamp_lower_rail() {
    // Symmetric — prev = -4.5, demand = -5.5 → -5.0.
    auto v = load_comp::computeOffset(-5.5f, 0, 0, 0, -4.5f);
    CHECK(eq(v, load_comp::OFFSET_MIN));
}

// ─── Quantise ────────────────────────────────────────────────────────

void test_quantise_to_half_step() {
    // The NASA register only accepts 0.5 °C steps. 0.4 and 0.6 must
    // both land on 0.5. (We feed prev = 0 to keep slew out of the way.)
    CHECK(eq(load_comp::computeOffset(0.4f, 0, 0, 0, 0.0f), 0.5f));
    CHECK(eq(load_comp::computeOffset(0.6f, 0, 0, 0, 0.0f), 0.5f));
    // 0.2 rounds to 0.0; 0.3 sits on the rounding boundary (0.3/0.5=
    // 0.6, round=1, ×0.5=0.5).
    CHECK(eq(load_comp::computeOffset(0.2f, 0, 0, 0, 0.0f), 0.0f));
    CHECK(eq(load_comp::computeOffset(0.3f, 0, 0, 0, 0.0f), 0.5f));
}

void test_negative_quantise() {
    // Same rule, opposite sign.
    CHECK(eq(load_comp::computeOffset(-0.4f, 0, 0, 0, 0.0f), -0.5f));
    CHECK(eq(load_comp::computeOffset(-0.2f, 0, 0, 0, 0.0f), 0.0f));
}

// ─── Realistic combined scenarios ────────────────────────────────────

void test_off_peak_boost_from_zero() {
    // Off-peak window opens: tariffBoost = +5 (the user's setting).
    // No proportional input yet (room at target). prev = 0.
    //   raw = 0 − 0 + 5 + 0 = 5
    //   slew → [-1, +1] → 1
    // Should ramp up gradually over multiple ticks, not jump.
    auto v = load_comp::computeOffset(0, 0, 5.0f, 0, 0.0f);
    CHECK(eq(v, 1.0f));
}

void test_full_charge_already_at_rail() {
    // Five ticks later the controller has walked to the upper rail.
    // Boost stays active, no proportional drift. prev = 5.
    //   raw = 0 + 0 + 5 + 0 = 5, slew [4, 6], clamp [-5, 5] → 5.
    auto v = load_comp::computeOffset(0, 0, 5.0f, 0, 5.0f);
    CHECK(eq(v, 5.0f));
}

void test_off_peak_ending_walks_back() {
    // Boost ends (tariffBoost = 0), room is at target. Previous tick
    // had us at +5; we must slew back, not snap.
    auto v = load_comp::computeOffset(0, 0, 0, 0, 5.0f);
    CHECK(eq(v, 4.0f));   // 5 - SLEW
}

// ─── Constants on the contract ───────────────────────────────────────

void test_documented_constants() {
    // These four numbers anchor reasoning about the controller's
    // authority over the wave-law system. If anyone tweaks them in the
    // header without owning the consequences, this test rings the bell.
    CHECK(eq(load_comp::SLEW,       1.0f));
    CHECK(eq(load_comp::OFFSET_MIN, -5.0f));
    CHECK(eq(load_comp::OFFSET_MAX, +5.0f));
    CHECK(eq(load_comp::QUANTUM,    0.5f));
}

}   // namespace

int main() {
    test_zero_terms_returns_zero();
    test_terms_sum_additively();
    test_negative_d_term_subtracts();

    test_slew_limits_to_prev_plus_one();
    test_slew_limits_to_prev_minus_one();
    test_within_slew_passes_through();

    test_hard_clamp_upper_rail();
    test_hard_clamp_lower_rail();

    test_quantise_to_half_step();
    test_negative_quantise();

    test_off_peak_boost_from_zero();
    test_full_charge_already_at_rail();
    test_off_peak_ending_walks_back();

    test_documented_constants();

    if (g_failures) {
        std::fprintf(stderr,
            "load_comp_offset: %d/%d checks failed\n", g_failures, g_checks);
        return 1;
    }
    std::printf("load_comp_offset: %d checks passed\n", g_checks);
    return 0;
}
