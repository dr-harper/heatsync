// Host-runnable tests for nasa_names::messageName + the TABLE
// sort invariant.
//
// The table is a sorted-ascending list of (msgNo, name) so the
// inline binary search returns in O(log n). Out-of-order entries
// silently break lookups (the search overshoots); pin the invariant
// here so any future addition that breaks sort order fails CI.

#include "src/nasa/register_names.h"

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

using nasa_names::messageName;
using nasa_names::TABLE;
using nasa_names::TABLE_LEN;

// ─── Sort invariant — load-bearing for the binary search ─────────────

void test_table_is_sorted_ascending() {
    for (size_t i = 1; i < TABLE_LEN; ++i) {
        if (TABLE[i].msgNo <= TABLE[i-1].msgNo) {
            std::fprintf(stderr,
                "  FAIL  TABLE not sorted at index %zu: 0x%04x then 0x%04x\n",
                i, TABLE[i-1].msgNo, TABLE[i].msgNo);
            ++g_failures;
        }
        ++g_checks;
    }
}

void test_table_has_no_duplicate_msgnos() {
    for (size_t i = 1; i < TABLE_LEN; ++i) {
        CHECK(TABLE[i].msgNo != TABLE[i-1].msgNo);
    }
}

// ─── Known lookups — representative spread across the table ─────────

void test_known_registers_resolve() {
    CHECK(std::strcmp(messageName(0x4000), "OP_POWER") == 0);
    CHECK(std::strcmp(messageName(0x4046), "QUIET_MODE") == 0);
    CHECK(std::strcmp(messageName(0x420C), "INDOOR_OUTER_TEMP") == 0);
    CHECK(std::strcmp(messageName(0x4248), "WATER_LAW_OFFSET") == 0);
    CHECK(std::strcmp(messageName(0x4254), "FSV_2011_CURVE_AMB_MAX") == 0);
    CHECK(std::strcmp(messageName(0x42E9), "FLOW_SENSOR_CALC") == 0);
    CHECK(std::strcmp(messageName(0x82E3), "OUTDOOR_CAPACITY_KW") == 0);
}

void test_first_and_last_table_entries_resolve() {
    // Pin the table's edges — easy to break if anyone re-orders.
    CHECK(messageName(TABLE[0].msgNo) != nullptr);
    CHECK(messageName(TABLE[TABLE_LEN - 1].msgNo) != nullptr);
}

void test_every_table_entry_round_trips() {
    // Every entry in the table must be findable by its own msgNo —
    // catches any case where the binary search would skip a row due
    // to a subtle sort/key bug.
    for (size_t i = 0; i < TABLE_LEN; ++i) {
        const char *name = messageName(TABLE[i].msgNo);
        if (name != TABLE[i].name) {
            std::fprintf(stderr,
                "  FAIL  round-trip at index %zu (0x%04x): expected %s, got %s\n",
                i, TABLE[i].msgNo, TABLE[i].name, name ? name : "(null)");
            ++g_failures;
        }
        ++g_checks;
    }
}

// ─── Unknown msgNos return nullptr ──────────────────────────────────

void test_unknown_registers_return_null() {
    CHECK(messageName(0x0000) == nullptr);    // below any entry
    CHECK(messageName(0xFFFF) == nullptr);    // above any entry
    CHECK(messageName(0x40FE) == nullptr);    // between known entries
    CHECK(messageName(0x4444) == nullptr);    // somewhere unmapped
}

void test_boundary_misses_dont_match_nearby_entries() {
    // Defensive — make sure the binary search doesn't accidentally
    // return the nearest neighbour. messageName(0x4001) is known,
    // messageName(0x4003) is not — the latter must NOT echo back
    // the former's name.
    const char *known = messageName(0x4001);
    CHECK(known != nullptr);
    CHECK(messageName(0x4003) == nullptr);
    CHECK(messageName(0x4004) == nullptr);
    // Above the last 0x4xxx entry but below the first 0x8xxx
    CHECK(messageName(0x5000) == nullptr);
}

}   // namespace

int main() {
    test_table_is_sorted_ascending();
    test_table_has_no_duplicate_msgnos();

    test_known_registers_resolve();
    test_first_and_last_table_entries_resolve();
    test_every_table_entry_round_trips();

    test_unknown_registers_return_null();
    test_boundary_misses_dont_match_nearby_entries();

    if (g_failures) {
        std::fprintf(stderr,
            "register_names: %d/%d checks failed\n", g_failures, g_checks);
        return 1;
    }
    std::printf("register_names: %d checks passed\n", g_checks);
    return 0;
}
