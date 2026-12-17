// Host-runnable tests for src/core/tariff.h.
//
// Compiled with vanilla g++ (no arduino-cli, no ESP32 toolchain) so the
// pure-logic windowing semantics are pinned by a CI gate that runs in
// ~5 seconds, instead of by manual on-device puppeteer pokes after each
// edit. Add more test_*.cpp files next to this one as more pure modules
// get extracted (dhw_scheduler, load_comp, energy_cost, json_scan…).
//
// We deliberately avoid pulling in a framework — for ~10 modules the
// noise/value ratio of plain asserts beats Catch2 / GoogleTest. If a
// future test needs parameterised cases or rich diffs that calculus
// changes; for now, clarity wins.

#include "src/core/tariff.h"

#include <cassert>
#include <cstdio>
#include <cstring>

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

// Build a config with the windows we want; all other fields stay zero-init.
HvacConfig make_cfg(int s0, int e0,
                    int s1 = 0, int e1 = 0,
                    int s2 = 0, int e2 = 0) {
    HvacConfig c{};
    c.tariffWindows[0] = {(uint8_t)s0, (uint8_t)e0};
    c.tariffWindows[1] = {(uint8_t)s1, (uint8_t)e1};
    c.tariffWindows[2] = {(uint8_t)s2, (uint8_t)e2};
    return c;
}

void test_all_disabled() {
    // Three windows, all start == end → all disabled, no hour matches.
    auto c = make_cfg(0, 0, 5, 5, 12, 12);
    for (int h = 0; h < 24; ++h) {
        CHECK(!tariff::isOffPeakHour(h, c));
    }
}

void test_simple_window() {
    // 02:00–05:00 → hours {2, 3, 4} match; everything else doesn't.
    auto c = make_cfg(2, 5);
    for (int h = 0; h < 24; ++h) {
        bool in = (h >= 2 && h < 5);
        CHECK(tariff::isOffPeakHour(h, c) == in);
    }
}

void test_boundary_exclusive_end() {
    // The interval is [start, end) — endHour must NOT match.
    auto c = make_cfg(2, 5);
    CHECK( tariff::isOffPeakHour(2, c));   // start matches
    CHECK( tariff::isOffPeakHour(4, c));   // last hour before end
    CHECK(!tariff::isOffPeakHour(5, c));   // end itself excluded
}

void test_wraps_midnight() {
    // 23:00–07:00 → hours {23, 0, 1, 2, 3, 4, 5, 6} match.
    auto c = make_cfg(23, 7);
    for (int h = 0; h < 24; ++h) {
        bool in = (h >= 23 || h < 7);
        CHECK(tariff::isOffPeakHour(h, c) == in);
    }
}

void test_multiple_windows() {
    // Two enabled windows: 02:00–05:00 plus 13:00–16:00. A hidden third
    // slot stays disabled (0,0). Hours match if ANY enabled window covers
    // them.
    auto c = make_cfg(2, 5, 13, 16);
    for (int h = 0; h < 24; ++h) {
        bool in = (h >= 2 && h < 5) || (h >= 13 && h < 16);
        CHECK(tariff::isOffPeakHour(h, c) == in);
    }
}

void test_disabled_slot_among_enabled() {
    // Disabled slot in the middle must not short-circuit later windows.
    auto c = make_cfg(2, 5, 7, 7, 13, 16);
    CHECK( tariff::isOffPeakHour(3,  c));   // matched by slot 0
    CHECK(!tariff::isOffPeakHour(7,  c));   // slot 1 disabled (s==e)
    CHECK( tariff::isOffPeakHour(14, c));   // matched by slot 2
}

void test_single_hour_window() {
    // Minimum enabled window: 04:00–05:00 covers just hour 4.
    auto c = make_cfg(4, 5);
    CHECK(!tariff::isOffPeakHour(3, c));
    CHECK( tariff::isOffPeakHour(4, c));
    CHECK(!tariff::isOffPeakHour(5, c));
}

}   // namespace

int main() {
    test_all_disabled();
    test_simple_window();
    test_boundary_exclusive_end();
    test_wraps_midnight();
    test_multiple_windows();
    test_disabled_slot_among_enabled();
    test_single_hour_window();

    if (g_failures) {
        std::fprintf(stderr,
            "tariff: %d/%d checks failed\n", g_failures, g_checks);
        return 1;
    }
    std::printf("tariff: %d checks passed\n", g_checks);
    return 0;
}
