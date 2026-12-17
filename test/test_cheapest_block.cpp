// Host-runnable tests for octopus_agile::cheapestBlockOf.
//
// DHW schedule mode 4 (Agile) sits on top of this — every minute it
// picks the cheapest contiguous N×30-min block from the upcoming-prices
// cache and treats THAT as its preferred window. Bugs land directly on
// the user's electricity bill.
//
// The pure helper takes a slots array + count, so each test builds a
// little fixture instead of mocking out the global cache. Production
// `cheapestBlock()` is a 5-line wrapper that just forwards
// (cache.slots, cache.slotCount, ...).

#include "src/net/octopus_agile.h"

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

using octopus_agile::Slot;
using octopus_agile::cheapestBlockOf;

constexpr uint32_t HH = 1800;   // one half-hour in seconds

// Build N contiguous half-hour slots starting at `firstEpoch` with the
// supplied per-slot prices. Convenient because most fixtures want a
// dense run of slots and the caller already knows the prices.
template <int N>
struct Run {
    Slot s[N];
    Run(uint32_t firstEpoch, const float (&pence)[N]) {
        for (int i = 0; i < N; ++i) {
            s[i].epochStart = firstEpoch + (uint32_t)i * HH;
            s[i].pence      = pence[i];
        }
    }
};

// ─── Refusals (nullptr return) ───────────────────────────────────────

void test_null_slots_returns_null() {
    float avg = 1.0f;
    CHECK(cheapestBlockOf(nullptr, 10, 1000, 2, &avg) == nullptr);
    CHECK(std::isnan(avg));
}

void test_zero_slot_count_returns_null() {
    Run<4> r(10000, {10, 10, 10, 10});
    float avg = 1.0f;
    CHECK(cheapestBlockOf(r.s, 4, 10000, 0, &avg) == nullptr);
    CHECK(std::isnan(avg));
}

void test_block_larger_than_cache_returns_null() {
    // Need 4 slots but cache only has 3 → no eligible window.
    Run<3> r(10000, {5, 6, 7});
    float avg = 1.0f;
    CHECK(cheapestBlockOf(r.s, 3, 10000, 4, &avg) == nullptr);
    CHECK(std::isnan(avg));
}

void test_all_slots_in_past_returns_null() {
    Run<4> r(0, {1, 2, 3, 4});
    float avg = 1.0f;
    uint32_t now = 4 * HH + 1;   // after every slot has ended
    CHECK(cheapestBlockOf(r.s, 4, now, 2, &avg) == nullptr);
    CHECK(std::isnan(avg));
}

void test_partial_future_below_block_size_returns_null() {
    // 4 slots in cache; first 3 in the past. With a 2-slot block we
    // only have ONE future slot → not enough for one block.
    Run<4> r(0, {1, 2, 3, 4});
    float avg = 1.0f;
    uint32_t now = 3 * HH + 1;   // only slot[3] is still future-usable
    CHECK(cheapestBlockOf(r.s, 4, now, 2, &avg) == nullptr);
    CHECK(std::isnan(avg));
}

// ─── Happy-path single block ─────────────────────────────────────────

void test_single_eligible_block() {
    Run<2> r(10000, {12.5f, 7.5f});
    float avg = -1.0f;
    auto *p = cheapestBlockOf(r.s, 2, 9000, 2, &avg);
    CHECK(p == &r.s[0]);
    CHECK(std::fabs(avg - 10.0f) < 1e-4f);     // (12.5 + 7.5) / 2
}

void test_one_slot_block_picks_cheapest_slot() {
    // slotCount = 1 → pick the single cheapest future slot.
    Run<4> r(10000, {30.0f, 5.0f, 20.0f, 10.0f});
    float avg;
    auto *p = cheapestBlockOf(r.s, 4, 9000, 1, &avg);
    CHECK(p == &r.s[1]);     // 5.0 is cheapest
    CHECK(std::fabs(avg - 5.0f) < 1e-4f);
}

// ─── Multi-block selection ───────────────────────────────────────────

void test_picks_cheapest_among_multiple_windows() {
    // 6 contiguous slots. With a 2-slot block, windows are:
    //   [0,1] = 30 + 30 = 60       (15)
    //   [1,2] = 30 + 10 = 40       (10)
    //   [2,3] = 10 + 10 = 20       (5)   ← cheapest
    //   [3,4] = 10 + 30 = 40       (10)
    //   [4,5] = 30 + 30 = 60       (15)
    Run<6> r(10000, {30, 30, 10, 10, 30, 30});
    float avg;
    auto *p = cheapestBlockOf(r.s, 6, 9000, 2, &avg);
    CHECK(p == &r.s[2]);
    CHECK(std::fabs(avg - 10.0f) < 1e-4f);
}

void test_picks_cheapest_three_slot_block() {
    // 6 slots, 3-slot block. Lowest sum is positions [2,3,4] = 5+5+5.
    Run<6> r(10000, {30, 20, 5, 5, 5, 20});
    float avg;
    auto *p = cheapestBlockOf(r.s, 6, 9000, 3, &avg);
    CHECK(p == &r.s[2]);
    CHECK(std::fabs(avg - 5.0f) < 1e-4f);
}

void test_ties_pick_first_seen() {
    // The sliding update only swaps in a new bestIdx on STRICT less-
    // than, so ties go to whichever block we found first (lower idx).
    // Block sums all equal 30: prefers idx 0.
    Run<4> r(10000, {15, 15, 15, 15});
    float avg;
    auto *p = cheapestBlockOf(r.s, 4, 9000, 2, &avg);
    CHECK(p == &r.s[0]);
    CHECK(std::fabs(avg - 15.0f) < 1e-4f);
}

// ─── Slot in progress ────────────────────────────────────────────────

void test_in_progress_slot_still_counts() {
    // Slot [0] is in progress — it started before now but hasn't ended
    // yet (now < epochStart + 1800). It should still be eligible.
    Run<3> r(10000, {5, 10, 10});
    float avg;
    auto *p = cheapestBlockOf(r.s, 3, 10500, 2, &avg);   // 500 s into slot 0
    CHECK(p == &r.s[0]);
    CHECK(std::fabs(avg - 7.5f) < 1e-4f);
}

void test_just_ended_slot_skipped() {
    // Slot [0] ends at 10000 + 1800 = 11800. now == 11800 means the
    // slot has just ended (the condition is `+ 1800 <= now`).
    // Best block must start at slot [1].
    Run<3> r(10000, {1, 10, 10});
    float avg;
    auto *p = cheapestBlockOf(r.s, 3, 11800, 2, &avg);
    CHECK(p == &r.s[1]);
    CHECK(std::fabs(avg - 10.0f) < 1e-4f);
}

// ─── Negative prices (Agile reality) ─────────────────────────────────

void test_negative_prices_handled() {
    // Agile occasionally goes negative — the helper should keep right
    // on adding them up and pick the most-negative block as cheapest.
    Run<4> r(10000, {10.0f, -5.0f, -5.0f, 10.0f});
    float avg;
    auto *p = cheapestBlockOf(r.s, 4, 9000, 2, &avg);
    CHECK(p == &r.s[1]);
    CHECK(std::fabs(avg + 5.0f) < 1e-4f);
}

// ─── Gap handling ────────────────────────────────────────────────────
// Slots not exactly 30 min apart shouldn't be combined into one block.

void test_block_spanning_gap_rejected() {
    // 4 slots, but slot [2] is delayed (gap of 2 hours): epochs are
    // 10000, 11800, 18000, 19800. A 2-slot window over [1,2] spans
    // 18000 - 11800 = 6200 ≠ 2*1800; should NOT be considered.
    Slot slots[4];
    slots[0] = {10000, 100.0f};
    slots[1] = {11800, 1.0f};
    slots[2] = {18000, 1.0f};    // 6200 s after [1] — gap of 1 h 13 m
    slots[3] = {19800, 100.0f};

    float avg;
    auto *p = cheapestBlockOf(slots, 4, 9000, 2, &avg);

    // Window [0,1] = 101 → not it. Window [1,2] would be 2 but spans
    // the gap → skipped. Window [2,3] = 101. So whichever of [0,1] or
    // [2,3] is found first wins (ties → first), giving idx 0.
    CHECK(p == &slots[0]);
    CHECK(std::fabs(avg - 50.5f) < 1e-4f);   // (100 + 1) / 2
}

// ─── outAvgPence may be null ─────────────────────────────────────────

void test_null_out_pointer_tolerated() {
    Run<2> r(10000, {5, 5});
    auto *p = cheapestBlockOf(r.s, 2, 9000, 2, nullptr);
    CHECK(p == &r.s[0]);
}

}   // namespace

int main() {
    test_null_slots_returns_null();
    test_zero_slot_count_returns_null();
    test_block_larger_than_cache_returns_null();
    test_all_slots_in_past_returns_null();
    test_partial_future_below_block_size_returns_null();

    test_single_eligible_block();
    test_one_slot_block_picks_cheapest_slot();

    test_picks_cheapest_among_multiple_windows();
    test_picks_cheapest_three_slot_block();
    test_ties_pick_first_seen();

    test_in_progress_slot_still_counts();
    test_just_ended_slot_skipped();

    test_negative_prices_handled();

    test_block_spanning_gap_rejected();

    test_null_out_pointer_tolerated();

    if (g_failures) {
        std::fprintf(stderr,
            "cheapest_block: %d/%d checks failed\n", g_failures, g_checks);
        return 1;
    }
    std::printf("cheapest_block: %d checks passed\n", g_checks);
    return 0;
}
