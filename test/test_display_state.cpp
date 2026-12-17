// Host-runnable tests for display::state pure logic.
//
// Exercises the page-cycle / override-priority / auto-revert decision
// in src/ui/display_state_logic.h plus the time-compare helper in
// src/util/time_compare.h. These are the building blocks of the
// display state machine extracted so they can be tested without
// linking M5GFX / FreeRTOS / Arduino.
//
// The auto-revert tests cover the exact unsigned-underflow bug we
// shipped on 2026-06-07 (ef7db67 fix): when s_lastButtonMs is
// slightly newer than `now` because setPage was called from a
// WebServer handler that captured millis() fresh, the naive
// (now - lastButtonMs) >= threshold check fires immediately and
// the page reverts to Glance milliseconds after a button press.

#include "src/ui/display_state_logic.h"
#include "src/util/time_compare.h"

#include <cstdio>
#include <cstdint>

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

using display::state::Page;
using display::state::Override;
using display::state::nextEnabledPage;
using display::state::resolveOverridePure;
using display::state::shouldAutoRevert;
using heatsync::time_compare::elapsedAtLeast;
using heatsync::time_compare::stillWithin;

// ─── time_compare helpers ───────────────────────────────────────────

void test_elapsedAtLeast_normal_case() {
    // now > then, gap big enough — fires.
    CHECK( elapsedAtLeast(/*now=*/30000, /*then=*/0, /*thr=*/29000));
    // gap smaller than threshold — does not fire.
    CHECK(!elapsedAtLeast(/*now=*/30000, /*then=*/0, /*thr=*/30001));
    // exactly the threshold — fires (>=, not >).
    CHECK( elapsedAtLeast(/*now=*/30000, /*then=*/0, /*thr=*/30000));
}

void test_elapsedAtLeast_underflow_case() {
    // The 2026-06-07 bug: `then` is slightly NEWER than `now` because
    // a web handler called millis() AFTER `now` was captured at the
    // top of loop(). Unsigned subtraction would underflow to a huge
    // number that trivially passes the >= threshold check; the signed
    // cast in the helper reads it as a negative delta and correctly
    // returns false.
    CHECK(!elapsedAtLeast(/*now=*/9000, /*then=*/9050, /*thr=*/30000));
    CHECK(!elapsedAtLeast(/*now=*/100,  /*then=*/200,  /*thr=*/1));
    CHECK(!elapsedAtLeast(/*now=*/0,    /*then=*/1,    /*thr=*/0));
}

void test_stillWithin_normal_case() {
    CHECK( stillWithin(/*now=*/500, /*then=*/0, /*thr=*/1000));   // 500 < 1000
    CHECK(!stillWithin(/*now=*/1500, /*then=*/0, /*thr=*/1000));  // 1500 >= 1000
}

void test_stillWithin_underflow_case() {
    // Same defensive contract as elapsedAtLeast — `then > now` reads
    // as a negative delta which IS < threshold, so stillWithin
    // returns true (we're treating the underflow as "we just ticked,
    // back off"). Either behaviour is defensible; this one ensures
    // we don't accidentally hammer through a rate-limit gate when
    // clocks race.
    CHECK( stillWithin(/*now=*/100, /*then=*/200, /*thr=*/50));
}

// ─── nextEnabledPage ────────────────────────────────────────────────

void test_nextEnabledPage_all_enabled_cycles_in_order() {
    const bool en[4] = {true, true, true, true};
    CHECK(nextEnabledPage(Page::Glance, en) == Page::Dhw);
    CHECK(nextEnabledPage(Page::Dhw,    en) == Page::Energy);
    CHECK(nextEnabledPage(Page::Energy, en) == Page::System);
    CHECK(nextEnabledPage(Page::System, en) == Page::Glance);   // wraps
}

void test_nextEnabledPage_skips_disabled() {
    // User disabled DHW + Energy → Glance should hop straight to System.
    const bool en[4] = {true, false, false, true};
    CHECK(nextEnabledPage(Page::Glance, en) == Page::System);
    CHECK(nextEnabledPage(Page::System, en) == Page::Glance);
}

void test_nextEnabledPage_only_one_enabled_stays_put() {
    // Only Glance enabled — pressing the button cycles back to itself
    // (after walking all four slots looking for an enabled one).
    const bool en[4] = {true, false, false, false};
    CHECK(nextEnabledPage(Page::Glance, en) == Page::Glance);
}

void test_nextEnabledPage_all_disabled_returns_current() {
    // Every page disabled — defensive edge case. Function bails out
    // after walking all four slots and leaves `current` unchanged.
    const bool en[4] = {false, false, false, false};
    CHECK(nextEnabledPage(Page::Glance, en) == Page::Glance);
    CHECK(nextEnabledPage(Page::Dhw,    en) == Page::Dhw);
}

void test_nextEnabledPage_starting_from_disabled_page() {
    // User disabled DHW while sitting on it (unlikely but possible
    // via the API). Next press should advance to the next enabled
    // one, not loop infinitely.
    const bool en[4] = {true, false, true, true};
    CHECK(nextEnabledPage(Page::Dhw, en) == Page::Energy);
}

// ─── resolveOverridePure ────────────────────────────────────────────

void test_resolveOverride_no_conditions_returns_none() {
    CHECK(resolveOverridePure(false, false, false, false) == Override::None);
}

void test_resolveOverride_ota_highest_priority() {
    // All four flags on — OTA wins per ADR-009 §"Priority queue".
    CHECK(resolveOverridePure(true, true, true, true) == Override::OtaInstall);
}

void test_resolveOverride_setup_beats_safemode_and_fault() {
    CHECK(resolveOverridePure(false, true, true, true) == Override::Setup);
}

void test_resolveOverride_safemode_beats_fault() {
    CHECK(resolveOverridePure(false, false, true, true) == Override::SafeMode);
}

void test_resolveOverride_fault_only() {
    CHECK(resolveOverridePure(false, false, false, true) == Override::Fault);
}

// ─── shouldAutoRevert ───────────────────────────────────────────────

void test_shouldAutoRevert_below_threshold_does_not_revert() {
    // Button was pressed 5 s ago, threshold 30 s — not yet.
    CHECK(!shouldAutoRevert(Page::System, Override::None,
                            /*pressed=*/true,
                            /*now=*/35000, /*lastBtn=*/30000,
                            /*thr=*/30000));
}

void test_shouldAutoRevert_above_threshold_reverts() {
    // Button was pressed 31 s ago — revert.
    CHECK( shouldAutoRevert(Page::System, Override::None,
                            /*pressed=*/true,
                            /*now=*/61000, /*lastBtn=*/30000,
                            /*thr=*/30000));
}

void test_shouldAutoRevert_glance_never_reverts() {
    // Already on Glance — no-op even after the threshold.
    CHECK(!shouldAutoRevert(Page::Glance, Override::None,
                            /*pressed=*/true,
                            /*now=*/61000, /*lastBtn=*/30000,
                            /*thr=*/30000));
}

void test_shouldAutoRevert_button_never_pressed_does_not_revert() {
    // Fresh boot — the auto-revert timer shouldn't fire until the
    // user has actually navigated away from Glance via a press.
    CHECK(!shouldAutoRevert(Page::System, Override::None,
                            /*pressed=*/false,
                            /*now=*/120000, /*lastBtn=*/0,
                            /*thr=*/30000));
}

void test_shouldAutoRevert_override_active_blocks_revert() {
    // Safe-mode banner is up — even if we're past the threshold,
    // the page underneath shouldn't revert (the override owns the
    // screen).
    CHECK(!shouldAutoRevert(Page::System, Override::SafeMode,
                            /*pressed=*/true,
                            /*now=*/120000, /*lastBtn=*/30000,
                            /*thr=*/30000));
    CHECK(!shouldAutoRevert(Page::System, Override::OtaInstall,
                            /*pressed=*/true,
                            /*now=*/120000, /*lastBtn=*/30000,
                            /*thr=*/30000));
}

void test_shouldAutoRevert_underflow_does_not_falsely_revert() {
    // *** THE 2026-06-07 BUG ***
    //
    // Scenario: button (or setPage) fired from a WebServer handler
    // mid-loop. `lastBtn` was updated to a value slightly NEWER
    // than the outer `now` captured at the top of loop(). Naive
    // unsigned (now - lastBtn) >= threshold underflows to ~4
    // billion ms and fires the revert immediately. The signed-delta
    // helper inside shouldAutoRevert reads the negative gap and
    // correctly returns false.
    CHECK(!shouldAutoRevert(Page::System, Override::None,
                            /*pressed=*/true,
                            /*now=*/12050, /*lastBtn=*/12100,
                            /*thr=*/30000));
    // 1-ms newer: still no revert.
    CHECK(!shouldAutoRevert(Page::System, Override::None,
                            /*pressed=*/true,
                            /*now=*/12099, /*lastBtn=*/12100,
                            /*thr=*/30000));
    // Equal: zero elapsed, not >= 30000.
    CHECK(!shouldAutoRevert(Page::System, Override::None,
                            /*pressed=*/true,
                            /*now=*/12100, /*lastBtn=*/12100,
                            /*thr=*/30000));
}

// ─── runner ─────────────────────────────────────────────────────────

#define RUN(t) do { std::fprintf(stderr, "  · %s\n", #t); t(); } while(0)

int run_all() {
    RUN(test_elapsedAtLeast_normal_case);
    RUN(test_elapsedAtLeast_underflow_case);
    RUN(test_stillWithin_normal_case);
    RUN(test_stillWithin_underflow_case);

    RUN(test_nextEnabledPage_all_enabled_cycles_in_order);
    RUN(test_nextEnabledPage_skips_disabled);
    RUN(test_nextEnabledPage_only_one_enabled_stays_put);
    RUN(test_nextEnabledPage_all_disabled_returns_current);
    RUN(test_nextEnabledPage_starting_from_disabled_page);

    RUN(test_resolveOverride_no_conditions_returns_none);
    RUN(test_resolveOverride_ota_highest_priority);
    RUN(test_resolveOverride_setup_beats_safemode_and_fault);
    RUN(test_resolveOverride_safemode_beats_fault);
    RUN(test_resolveOverride_fault_only);

    RUN(test_shouldAutoRevert_below_threshold_does_not_revert);
    RUN(test_shouldAutoRevert_above_threshold_reverts);
    RUN(test_shouldAutoRevert_glance_never_reverts);
    RUN(test_shouldAutoRevert_button_never_pressed_does_not_revert);
    RUN(test_shouldAutoRevert_override_active_blocks_revert);
    RUN(test_shouldAutoRevert_underflow_does_not_falsely_revert);

    std::fprintf(stderr, "  %d checks, %d failures\n",
                 g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}

}   // namespace

int main() {
    return run_all();
}
