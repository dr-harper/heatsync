// Host-runnable tests for the virtual setpoint's arithmetic
// (src/heat/virtual_setpoint_math.h).
//
// A wrong offset either overheats the house (an inflated unit target
// the controller never reaches) or leaves the reference room cold, so
// these pin the issue's worked example, the clamps, the slew and the
// fall-back to no offset.

#include "src/heat/virtual_setpoint_math.h"

#include <cmath>
#include <cstdio>

using namespace virtual_setpoint;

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

bool eq(float a, float b) { return std::fabs(a - b) < 1e-4f; }

// The issue's example: want 21, reference 18, cupboard 25 → offset +7
// → unit 28. Needs a max offset of at least 7 and enough updates.
void test_issue_example_converges() {
    float off = 0.0f;
    for (int i = 0; i < 40; ++i) off = nextOffset(off, 25.0f - 18.0f, 8.0f);
    CHECK(eq(off, 7.0f));
    CHECK(eq(unitTarget(21.0f, off), 28.0f));
}

void test_offset_clamped_to_max() {
    float off = 0.0f;
    for (int i = 0; i < 40; ++i) off = nextOffset(off, 7.0f, 5.0f);
    CHECK(eq(off, 5.0f));
    for (int i = 0; i < 40; ++i) off = nextOffset(off, -9.0f, 5.0f);
    CHECK(eq(off, -5.0f));
}

void test_max_above_limit_is_capped() {
    float off = 0.0f;
    for (int i = 0; i < 40; ++i) off = nextOffset(off, 20.0f, 50.0f);
    CHECK(eq(off, MAX_LIMIT));
}

void test_one_update_is_slew_limited() {
    // Half of a 7 °C gap is 3.5, but no update moves more than SLEW.
    CHECK(eq(nextOffset(0.0f, 7.0f, 8.0f), SLEW));
    // A small gap moves by half of it.
    CHECK(eq(nextOffset(0.0f, 1.0f, 8.0f), 0.5f));
}

void test_small_remainder_lands_exactly() {
    CHECK(eq(nextOffset(2.95f, 3.0f, 8.0f), 3.0f));
}

void test_stale_reference_eases_to_zero() {
    float off = 4.0f;
    for (int i = 0; i < 40; ++i) off = nextOffset(off, 0.0f, 5.0f);
    CHECK(eq(off, 0.0f));
}

void test_nan_inputs() {
    CHECK(eq(nextOffset(NAN, 1.0f, 5.0f), 0.5f));   // starts from 0
    CHECK(eq(nextOffset(2.0f, NAN, 5.0f), 2.0f));   // no sample: hold
    CHECK(eq(unitTarget(21.0f, NAN), 21.0f));
    CHECK(eq(desiredFromUnit(23.0f, NAN), 23.0f));
}

void test_unit_target_quantised_and_clamped() {
    CHECK(eq(unitTarget(21.0f, 1.2f), 22.0f));      // 22.2 → 22.0
    CHECK(eq(unitTarget(21.0f, 1.3f), 22.5f));      // 22.3 → 22.5
    CHECK(eq(unitTarget(30.0f, 5.0f), UNIT_MAX));
    CHECK(eq(unitTarget(16.0f, -5.0f), UNIT_MIN));
}

void test_desired_round_trip() {
    CHECK(eq(desiredFromUnit(unitTarget(20.5f, 3.0f), 3.0f), 20.5f));
    CHECK(eq(desiredFromUnit(24.0f, 2.5f), 21.5f));
}

void test_changed_elsewhere() {
    // Our write hasn't had time to echo: never "elsewhere".
    CHECK(!changedElsewhere(22.0f, 25.0f, 10000, 90000));
    // Echoed back as written.
    CHECK(!changedElsewhere(25.0f, 25.0f, 120000, 90000));
    // Someone turned the wired remote by a step.
    CHECK(changedElsewhere(25.5f, 25.0f, 120000, 90000));
    CHECK(changedElsewhere(23.0f, 25.0f, 120000, 90000));
    // Nothing known yet.
    CHECK(!changedElsewhere(NAN, 25.0f, 120000, 90000));
    CHECK(!changedElsewhere(25.0f, NAN, 120000, 90000));
}

void test_lost_write_is_not_the_remote() {
    // Unit still on 20 after we wrote 22: lost.
    CHECK(writeWasLost(20.0f, 22.0f, 20.0f));
    // Unit on a third value: someone changed it.
    CHECK(!writeWasLost(23.0f, 22.0f, 20.0f));
    // Applied.
    CHECK(!writeWasLost(22.0f, 22.0f, 20.0f));
    // A rewrite of the same value can't be told apart from the remote.
    CHECK(!writeWasLost(20.0f, 20.0f, 20.0f));
    CHECK(!writeWasLost(20.0f, 22.0f, NAN));
}

void test_offset_step() {
    const unsigned long grace = 900000;
    // Boot, nothing heard yet: the recovered offset stays.
    CHECK(offsetStep(false, false, true, 1000, grace) == OffsetStep::AwaitReference);
    CHECK(offsetStep(false, true, true, grace - 1, grace) == OffsetStep::AwaitReference);
    // Still nothing after the window: really gone.
    CHECK(offsetStep(false, true, true, grace, grace) == OffsetStep::Ease);
    CHECK(offsetStep(true, true, true, 1000, grace) == OffsetStep::Sample);
    CHECK(offsetStep(true, false, true, 1000, grace) == OffsetStep::Hold);
    CHECK(offsetStep(true, true, false, 1000, grace) == OffsetStep::Hold);
}

void test_idle_since() {
    CHECK(idleSince(0, true, 5000) == 5000);
    CHECK(idleSince(5000, true, 9000) == 5000);
    CHECK(idleSince(5000, false, 9000) == 0);
    CHECK(idleSince(0, true, 0) == 1);
}

void test_parse_number() {
    float v = -1.0f;
    CHECK(parseNumber("20.5", v) && eq(v, 20.5f));
    CHECK(parseNumber("  -3 \n", v) && eq(v, -3.0f));
    CHECK(parseNumber("0", v) && eq(v, 0.0f));
    v = 99.0f;
    CHECK(!parseNumber("unavailable", v));
    CHECK(!parseNumber("unknown", v));
    CHECK(!parseNumber("", v));
    CHECK(!parseNumber("   ", v));
    CHECK(!parseNumber("-", v));
    CHECK(!parseNumber(".", v));
    CHECK(!parseNumber("e", v));
    CHECK(!parseNumber("20.5C", v));
    CHECK(!parseNumber("20 21", v));
    CHECK(!parseNumber("nan", v));
    CHECK(!parseNumber("inf", v));
    CHECK(!parseNumber("0x10", v));
    CHECK(!parseNumber("1e99", v));
    CHECK(!parseNumber(nullptr, v));
    CHECK(eq(v, 99.0f));     // a refused reading leaves it alone
}

void test_valid_topic() {
    CHECK(validReferenceTopic(""));
    CHECK(validReferenceTopic("zigbee2mqtt/lounge sensor"));
    CHECK(!validReferenceTopic("a/+/b"));
    CHECK(!validReferenceTopic("a/#"));
    CHECK(!validReferenceTopic("a\"b"));
    CHECK(!validReferenceTopic("a\\b"));
    CHECK(!validReferenceTopic("a\nb"));
    CHECK(!validReferenceTopic(nullptr));
}

}   // namespace

int main() {
    test_issue_example_converges();
    test_offset_clamped_to_max();
    test_max_above_limit_is_capped();
    test_one_update_is_slew_limited();
    test_small_remainder_lands_exactly();
    test_stale_reference_eases_to_zero();
    test_nan_inputs();
    test_unit_target_quantised_and_clamped();
    test_desired_round_trip();
    test_changed_elsewhere();
    test_lost_write_is_not_the_remote();
    test_offset_step();
    test_idle_since();
    test_parse_number();
    test_valid_topic();
    std::printf("  %d checks, %d failed\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
