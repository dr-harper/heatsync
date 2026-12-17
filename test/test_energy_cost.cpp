// Host-runnable tests for energy_cost's two pure helpers.
//
// dailyPence:   peak/off-peak kWh × matching rate → total pence.
// rateAtEpoch:  current tariff rate given an absolute epoch and the
//               configured windows, with the safety rule that pre-NTP
//               boots return the PEAK rate so cost-now never under-
//               reports.

#include "src/energy/cost.h"

#include <cmath>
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

bool eq(float a, float b) { return std::fabs(a - b) < 1e-3f; }

// Build a config with the given tariff rates + windows.
HvacConfig cfg_with_rates_and_window(float peak, float offPeak,
                                     int s0, int e0) {
    HvacConfig c{};
    c.tariffPeakPence    = peak;
    c.tariffOffPeakPence = offPeak;
    c.tariffWindows[0]   = {(uint8_t)s0, (uint8_t)e0};
    // Other windows stay zero-init (disabled).
    return c;
}

// Build a LOCAL-time epoch for "today, hour H" in 2026 June so
// localtime_r is on well-formed input. June 1 dodges DST transitions
// (Europe/London BST runs 2026-03-29 to 2026-10-25). tm_isdst = -1 lets
// mktime auto-detect — without it the zero-init 0 means "not DST" and
// the round-trip hour drifts by 1 inside BST.
time_t epoch_at_hour(int hour) {
    struct tm tmv{};
    tmv.tm_year  = 126;       // 2026 − 1900
    tmv.tm_mon   = 5;         // June (0-indexed)
    tmv.tm_mday  = 1;
    tmv.tm_hour  = hour;
    tmv.tm_isdst = -1;
    return mktime(&tmv);
}

// ─── dailyPence ──────────────────────────────────────────────────────

void test_zero_kwh_zero_pence() {
    CHECK(eq(energy_cost::dailyPence(0, 0, 30.0f, 8.0f), 0.0f));
}

void test_peak_only() {
    // 5 kWh × 30 p = 150 p. No off-peak draw.
    CHECK(eq(energy_cost::dailyPence(5.0, 0, 30.0f, 8.0f), 150.0f));
}

void test_off_peak_only() {
    // 5 kWh × 8 p = 40 p.
    CHECK(eq(energy_cost::dailyPence(0, 5.0, 30.0f, 8.0f), 40.0f));
}

void test_both_buckets() {
    // 3 × 30 + 7 × 8 = 90 + 56 = 146 p.
    CHECK(eq(energy_cost::dailyPence(3.0, 7.0, 30.0f, 8.0f), 146.0f));
}

void test_realistic_winter_day() {
    // Heating-heavy winter day on Economy 7. ~20 kWh through 7 h off-
    // peak, ~10 kWh during peak. 10×30 + 20×8 = 300 + 160 = 460 p.
    CHECK(eq(energy_cost::dailyPence(10.0, 20.0, 30.0f, 8.0f), 460.0f));
}

// ─── rateAtEpoch — pre-NTP safety ────────────────────────────────────

void test_pre_ntp_returns_peak_rate() {
    // epoch in the first 24 h since 1970 → NTP not yet synced. Must
    // return PEAK (the safer-to-overreport choice).
    auto cfg = cfg_with_rates_and_window(30.0f, 8.0f, 23, 7);
    CHECK(eq(energy_cost::rateAtEpoch(0,       cfg), 30.0f));
    CHECK(eq(energy_cost::rateAtEpoch(60,      cfg), 30.0f));
    CHECK(eq(energy_cost::rateAtEpoch(24 * 3600 - 1, cfg), 30.0f));
}

void test_post_ntp_threshold_picks_real_window() {
    // At/above the 24-h threshold we trust the clock and consult
    // tariff windows. We can't easily assert "which rate" for
    // epoch == 24*3600 because that's still 1970 → no off-peak unless
    // the window happens to cover it. The check below pins that as
    // SOON as we cross the threshold, we no longer hard-code peak.
    auto cfg = cfg_with_rates_and_window(30.0f, 8.0f, 0, 24);   // all hours off-peak
    CHECK(eq(energy_cost::rateAtEpoch(24 * 3600,     cfg), 8.0f));
}

// ─── rateAtEpoch — window matching ───────────────────────────────────

void test_inside_off_peak_window() {
    // Off-peak window 23:00–07:00. At 03:00 local time → off-peak rate.
    auto cfg = cfg_with_rates_and_window(30.0f, 8.0f, 23, 7);
    CHECK(eq(energy_cost::rateAtEpoch(epoch_at_hour(3), cfg), 8.0f));
}

void test_outside_off_peak_window() {
    // Same window, but 14:00 local → peak rate.
    auto cfg = cfg_with_rates_and_window(30.0f, 8.0f, 23, 7);
    CHECK(eq(energy_cost::rateAtEpoch(epoch_at_hour(14), cfg), 30.0f));
}

void test_boundary_start_inclusive_end_exclusive() {
    // tariff::isOffPeakHour treats the window as [start, end). 23:00
    // matches (start), 07:00 does NOT (end-exclusive).
    auto cfg = cfg_with_rates_and_window(30.0f, 8.0f, 23, 7);
    CHECK(eq(energy_cost::rateAtEpoch(epoch_at_hour(23), cfg), 8.0f));
    CHECK(eq(energy_cost::rateAtEpoch(epoch_at_hour(7),  cfg), 30.0f));
}

void test_no_off_peak_windows() {
    // All tariff windows disabled (start == end) → every hour is peak.
    auto cfg = cfg_with_rates_and_window(30.0f, 8.0f, 0, 0);
    CHECK(eq(energy_cost::rateAtEpoch(epoch_at_hour(3),  cfg), 30.0f));
    CHECK(eq(energy_cost::rateAtEpoch(epoch_at_hour(14), cfg), 30.0f));
}

}   // namespace

int main() {
    test_zero_kwh_zero_pence();
    test_peak_only();
    test_off_peak_only();
    test_both_buckets();
    test_realistic_winter_day();

    test_pre_ntp_returns_peak_rate();
    test_post_ntp_threshold_picks_real_window();

    test_inside_off_peak_window();
    test_outside_off_peak_window();
    test_boundary_start_inclusive_end_exclusive();
    test_no_off_peak_windows();

    if (g_failures) {
        std::fprintf(stderr,
            "energy_cost: %d/%d checks failed\n", g_failures, g_checks);
        return 1;
    }
    std::printf("energy_cost: %d checks passed\n", g_checks);
    return 0;
}
