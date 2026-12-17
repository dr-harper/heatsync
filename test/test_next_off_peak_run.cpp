// Host-runnable tests for tariff::nextOffPeakRun.
//
// The DHW scheduler's publish() step uses this to tell Home Assistant
// "next cheap window starts at 23:00, ends at 07:00." A bug here shows
// up as wrong window times in the user's automations — they think
// they're scheduling against off-peak hours and aren't.

#include "src/core/tariff.h"

#include <cstdio>
#include <ctime>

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

HvacConfig cfg_with_window(int s0, int e0,
                           int s1 = 0, int e1 = 0,
                           int s2 = 0, int e2 = 0) {
    HvacConfig c{};
    c.tariffWindows[0] = {(uint8_t)s0, (uint8_t)e0};
    c.tariffWindows[1] = {(uint8_t)s1, (uint8_t)e1};
    c.tariffWindows[2] = {(uint8_t)s2, (uint8_t)e2};
    return c;
}

// Build a LOCAL-time epoch for "today, hour H minute M" in 2026 June.
// June 1 picked to dodge any DST transition (Europe/London is BST from
// 2026-03-29 to 2026-10-25, so June is firmly inside one tz offset).
// tm_isdst = -1 tells mktime to auto-detect — without it, the zero-init
// 0 means "definitely not DST," which would parse "03:30 June" as GMT
// when the local tz expects BST, and the round-trip hour drifts by 1.
time_t local_epoch(int hour, int minute = 30) {
    struct tm tmv{};
    tmv.tm_year  = 126;
    tmv.tm_mon   = 5;
    tmv.tm_mday  = 1;
    tmv.tm_hour  = hour;
    tmv.tm_min   = minute;
    tmv.tm_isdst = -1;
    return mktime(&tmv);
}

// Convert an epoch back to local hour for easy assertions.
int local_hour(uint32_t epoch) {
    time_t t = (time_t)epoch;
    struct tm tmv;
    localtime_r(&t, &tmv);
    return tmv.tm_hour;
}

// ─── Pre-NTP guard ───────────────────────────────────────────────────

void test_pre_ntp_returns_no_window() {
    // First 24 h of Unix epoch — clock not yet synced. Helper must
    // return {0, 0, false} so the publish() step doesn't push a
    // bogus "next window at 03:00 in 1970" value to HA.
    auto cfg = cfg_with_window(23, 7);
    auto r = tariff::nextOffPeakRun(0, cfg);
    CHECK(r.startEpoch == 0);
    CHECK(r.endEpoch   == 0);
    CHECK(r.inside     == false);
    r = tariff::nextOffPeakRun(60, cfg);
    CHECK(r.startEpoch == 0);
}

// ─── No off-peak window configured ───────────────────────────────────

void test_all_windows_disabled() {
    // Pure-peak tariff (start == end on every slot) → no run reachable.
    auto cfg = cfg_with_window(0, 0, 0, 0, 0, 0);
    auto r = tariff::nextOffPeakRun(local_epoch(14), cfg);
    CHECK(r.startEpoch == 0);
    CHECK(r.endEpoch   == 0);
    CHECK(r.inside     == false);
}

// ─── Currently inside the off-peak window ────────────────────────────

void test_inside_window_anchors_start_to_current_hour() {
    // Off-peak 23:00–07:00. Now = 03:30. We're INSIDE, so the run
    // starts at the top of THIS hour (03:00 today) and runs until
    // 07:00 today.
    auto cfg = cfg_with_window(23, 7);
    auto r = tariff::nextOffPeakRun(local_epoch(3, 30), cfg);
    CHECK(r.inside);
    CHECK(local_hour(r.startEpoch) == 3);
    CHECK(local_hour(r.endEpoch)   == 7);
    // End must be after start.
    CHECK(r.endEpoch > r.startEpoch);
}

void test_inside_at_start_of_window() {
    // Now = 23:30 — first hour of a midnight-wrapping window.
    auto cfg = cfg_with_window(23, 7);
    auto r = tariff::nextOffPeakRun(local_epoch(23, 30), cfg);
    CHECK(r.inside);
    CHECK(local_hour(r.startEpoch) == 23);
    CHECK(local_hour(r.endEpoch)   == 7);
    // Crosses midnight: end's date should be later than start's.
    CHECK(r.endEpoch > r.startEpoch);
}

// ─── Outside the window — pointing at the next opening ───────────────

void test_outside_window_points_to_next_start() {
    // Off-peak 23:00–07:00. Now = 14:30 → outside. Next opening is
    // 23:00 TODAY. End is 07:00 TOMORROW (window crosses midnight).
    auto cfg = cfg_with_window(23, 7);
    auto r = tariff::nextOffPeakRun(local_epoch(14, 30), cfg);
    CHECK(!r.inside);
    CHECK(local_hour(r.startEpoch) == 23);
    CHECK(local_hour(r.endEpoch)   == 7);
    CHECK(r.startEpoch > (uint32_t)local_epoch(14, 30));
    CHECK(r.endEpoch   > r.startEpoch);
}

void test_outside_window_no_midnight_wrap() {
    // Off-peak 02:00–05:00 (simple non-wrapping). Now = 06:30 →
    // outside, but today's run is over. Next start is 02:00 TOMORROW.
    auto cfg = cfg_with_window(2, 5);
    auto r = tariff::nextOffPeakRun(local_epoch(6, 30), cfg);
    CHECK(!r.inside);
    CHECK(local_hour(r.startEpoch) == 2);
    CHECK(local_hour(r.endEpoch)   == 5);
    CHECK(r.startEpoch > (uint32_t)local_epoch(6, 30));
}

// ─── Multiple windows in a day ───────────────────────────────────────

void test_two_windows_picks_the_next_one() {
    // Off-peak 02:00–05:00 AND 13:00–16:00. Now = 08:00 → next is the
    // 13:00 run, not tomorrow's 02:00.
    auto cfg = cfg_with_window(2, 5, 13, 16);
    auto r = tariff::nextOffPeakRun(local_epoch(8, 0), cfg);
    CHECK(!r.inside);
    CHECK(local_hour(r.startEpoch) == 13);
    CHECK(local_hour(r.endEpoch)   == 16);
}

void test_inside_first_window_doesnt_jump_to_second() {
    // Now = 03:00 — inside the 02:00–05:00 window. Run end should be
    // 05:00 (this window's end), NOT 16:00 (the next window's end).
    auto cfg = cfg_with_window(2, 5, 13, 16);
    auto r = tariff::nextOffPeakRun(local_epoch(3, 0), cfg);
    CHECK(r.inside);
    CHECK(local_hour(r.startEpoch) == 3);
    CHECK(local_hour(r.endEpoch)   == 5);
}

// ─── Adjacent windows merge into one contiguous run ──────────────────

void test_adjacent_windows_merge() {
    // Off-peak 02:00–05:00 AND 05:00–08:00 (touching). Now = 04:00 →
    // we're in the merged 02–08 stretch. End should walk through the
    // adjacency to 08:00, not stop at 05:00.
    auto cfg = cfg_with_window(2, 5, 5, 8);
    auto r = tariff::nextOffPeakRun(local_epoch(4, 0), cfg);
    CHECK(r.inside);
    CHECK(local_hour(r.startEpoch) == 4);
    CHECK(local_hour(r.endEpoch)   == 8);
}

// ─── 24-hour cap ─────────────────────────────────────────────────────

void test_all_day_off_peak_terminates() {
    // Pathological: a window covering 00:00–24:00 (all day off-peak).
    // The while loop has a `< startOff + 24` cap so it terminates.
    // We're not asserting WHEN it ends, just that it does and the
    // result is a sane epoch (not 0, not later than 24 h ahead).
    auto cfg = cfg_with_window(0, 23, 23, 24);
    auto now = local_epoch(12, 0);
    auto r = tariff::nextOffPeakRun(now, cfg);
    CHECK(r.inside);
    CHECK(r.startEpoch != 0);
    CHECK(r.endEpoch   != 0);
    CHECK(r.endEpoch <= (uint32_t)now + 24 * 3600);
}

}   // namespace

int main() {
    test_pre_ntp_returns_no_window();
    test_all_windows_disabled();

    test_inside_window_anchors_start_to_current_hour();
    test_inside_at_start_of_window();

    test_outside_window_points_to_next_start();
    test_outside_window_no_midnight_wrap();

    test_two_windows_picks_the_next_one();
    test_inside_first_window_doesnt_jump_to_second();

    test_adjacent_windows_merge();

    test_all_day_off_peak_terminates();

    if (g_failures) {
        std::fprintf(stderr,
            "next_off_peak_run: %d/%d checks failed\n", g_failures, g_checks);
        return 1;
    }
    std::printf("next_off_peak_run: %d checks passed\n", g_checks);
    return 0;
}
