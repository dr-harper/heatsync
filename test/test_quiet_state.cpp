// Host-runnable tests for quiet_state::isActive.
//
// The dashboard pill that tap-toggles quiet mode reads this canonical
// tri-state instead of inspecting three registers separately. A bug
// here either misleads the user (UI says quiet when it isn't) or makes
// the pill un-tappable when the device is responding fine.

#include "src/ha/quiet_state.h"

#include <cstdio>
#include <optional>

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

using quiet_state::isActive;

// Convenience: explicit argument labels so the truth table reads.
auto call(bool qm, bool qmSet,
          bool qma, bool qmaSet,
          int  ql, bool qlSet) {
    return isActive(qm, qmSet, qma, qmaSet, ql, qlSet);
}

// ─── Pending (no register reported yet) ──────────────────────────────

void test_all_unset_returns_nullopt() {
    // First few seconds after boot — bus hasn't yielded any of the
    // three reads yet. Pill should show "pending", not jump to OFF
    // (which would imply "we know it's off").
    auto v = call(false, false, false, false, 0, false);
    CHECK(!v.has_value());
}

void test_default_field_values_still_count_as_unset() {
    // LiveDeviceState initialises the value fields to false/-1 and the
    // *Set companions to false. The helper must use the *Set flags to
    // tell "default false" apart from "received as false."
    auto v = call(false, false, false, false, -1, false);
    CHECK(!v.has_value());
}

// ─── ON (any register reports active) ────────────────────────────────

void test_4046_reports_on() {
    auto v = call(true, true,  false, false, 0, false);
    CHECK(v.has_value());
    CHECK(*v == true);
}

void test_406e_reports_on() {
    auto v = call(false, false, true, true, 0, false);
    CHECK(v.has_value());
    CHECK(*v == true);
}

void test_level_register_nonzero_counts_as_on() {
    auto v = call(false, false, false, false, 1, true);
    CHECK(v.has_value());
    CHECK(*v == true);
    // Higher levels still on.
    v = call(false, false, false, false, 3, true);
    CHECK(*v == true);
}

void test_all_three_report_on() {
    auto v = call(true, true, true, true, 2, true);
    CHECK(v.has_value());
    CHECK(*v == true);
}

// ─── OFF (registers heard from + all say no) ─────────────────────────

void test_only_4046_set_and_off() {
    // 406E and level never showed up; 4046 came in as off. We can
    // give the user a confident OFF state — they're not stuck pending.
    auto v = call(false, true, false, false, 0, false);
    CHECK(v.has_value());
    CHECK(*v == false);
}

void test_all_three_set_and_off() {
    auto v = call(false, true, false, true, 0, true);
    CHECK(v.has_value());
    CHECK(*v == false);
}

// ─── Disagreement: any-on wins ───────────────────────────────────────

void test_4046_on_406e_off_disagreement_resolves_to_on() {
    // Some firmwares only update 0x4046, others only 0x406E. The
    // safer-UX choice when they disagree is to trust whichever says
    // ON — that way a forced-quiet write (which lands on 4046) lights
    // the pill even if the wired remote's 406E stays cold.
    auto v = call(true, true, false, true, 0, true);
    CHECK(v.has_value());
    CHECK(*v == true);
}

void test_406e_on_4046_off_disagreement_resolves_to_on() {
    // Mirror case — wired remote toggled (406E flips) but 4046 still
    // says off because this firmware only writes 4046 on forced quiet.
    // Same any-on resolution.
    auto v = call(false, true, true, true, 0, true);
    CHECK(v.has_value());
    CHECK(*v == true);
}

void test_level_zero_does_not_force_on() {
    // Level reports zero (meaning "no quiet level selected"). Helper
    // must NOT treat a zero level as on — otherwise the pill stays
    // stuck ON whenever this register has been seen at all.
    auto v = call(false, true, false, true, 0, true);
    CHECK(*v == false);
}

// ─── Defensive: bad sentinels shouldn't make us nullopt ──────────────

void test_level_negative_sentinel_with_qlSet_false() {
    // The init sentinel for quietLevel is -1, and the *Set companion is
    // false. We test the (-1, false) pair: it must count as "not set"
    // even though -1 isn't 0. The other two registers determine state.
    auto v = call(true, true, false, false, -1, false);
    CHECK(v.has_value());
    CHECK(*v == true);
}

}   // namespace

int main() {
    test_all_unset_returns_nullopt();
    test_default_field_values_still_count_as_unset();

    test_4046_reports_on();
    test_406e_reports_on();
    test_level_register_nonzero_counts_as_on();
    test_all_three_report_on();

    test_only_4046_set_and_off();
    test_all_three_set_and_off();

    test_4046_on_406e_off_disagreement_resolves_to_on();
    test_406e_on_4046_off_disagreement_resolves_to_on();
    test_level_zero_does_not_force_on();

    test_level_negative_sentinel_with_qlSet_false();

    if (g_failures) {
        std::fprintf(stderr,
            "quiet_state: %d/%d checks failed\n", g_failures, g_checks);
        return 1;
    }
    std::printf("quiet_state: %d checks passed\n", g_checks);
    return 0;
}
