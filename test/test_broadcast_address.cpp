// Host-runnable tests for ha::isBroadcastAddress.
//
// Gate that decides whether HaBridge::maybePublishDiscovery treats an
// address as a real device or a phantom. A regression in either
// direction is user-visible:
//   - matches too eagerly → real devices get filtered out, HA loses
//     the climate / water_heater entities for them
//   - matches too loosely → broadcast packets register as devices,
//     creating "Unavailable" ghost duplicates (this is the bug class
//     that prompted the original filter — see 29fc5bd).
// Pin both directions with explicit truth-table coverage.

#include "src/ha/broadcast_address.h"

#include <cstdio>
#include <string>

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

using ha::isBroadcastAddress;

// ─── Real device addresses → must NOT match ─────────────────────────

void test_real_indoor_addresses_pass_through() {
    CHECK(!isBroadcastAddress("20.00.00"));   // first indoor unit
    CHECK(!isBroadcastAddress("20.00.01"));   // second indoor in cascade
    CHECK(!isBroadcastAddress("20.00.10"));
}

void test_real_outdoor_addresses_pass_through() {
    CHECK(!isBroadcastAddress("10.00.00"));   // first outdoor unit
    CHECK(!isBroadcastAddress("10.00.01"));
}

void test_address_ending_in_single_ff_does_not_match() {
    // A 2-byte address ending in .ff (not .ff.ff) isn't the NASA
    // segment-broadcast pattern — different protocol layer. Don't
    // filter these. Real NASA addresses are 3-byte, but be defensive.
    CHECK(!isBroadcastAddress("20.ff"));
    CHECK(!isBroadcastAddress("ff.ff"));     // bare ff.ff with no segment
}

// ─── Broadcast addresses → must match ───────────────────────────────

void test_indoor_segment_broadcast_matches() {
    CHECK(isBroadcastAddress("20.ff.ff"));   // all indoor units
}

void test_outdoor_segment_broadcast_matches() {
    CHECK(isBroadcastAddress("10.ff.ff"));   // all outdoor units
}

void test_any_prefix_with_ff_ff_suffix_matches() {
    // Defensive: any prefix that ends in .ff.ff should match — we
    // don't want to enumerate every legal segment byte (could change).
    CHECK(isBroadcastAddress("00.ff.ff"));
    CHECK(isBroadcastAddress("30.ff.ff"));
    CHECK(isBroadcastAddress("c0.ff.ff"));
    CHECK(isBroadcastAddress("ff.ff.ff"));   // global broadcast
}

// ─── Edge cases ─────────────────────────────────────────────────────

void test_short_strings_handled_safely() {
    // No false-positive on tiny strings — the .compare(size-5, 5, ...)
    // path needs size >= 5 to avoid reading past the start of the
    // string. Pin that the guard is in place.
    CHECK(!isBroadcastAddress(""));
    CHECK(!isBroadcastAddress("f"));
    CHECK(!isBroadcastAddress("ff"));
    CHECK(!isBroadcastAddress("ff.ff"));     // exactly 5 chars but no segment prefix
    CHECK(!isBroadcastAddress(".ff.f"));     // 5 chars but wrong shape
}

void test_minimum_matching_length() {
    // Six-char "X.ff.ff" — the smallest input the filter would catch
    // if the first char weren't required to be part of a segment.
    // Verify what we ACTUALLY catch so future tweaks are intentional:
    // "X.ff.ff" is 7 chars; the last 5 are "ff.ff" → matches.
    CHECK(isBroadcastAddress("0.ff.ff"));
}

void test_case_must_be_lowercase() {
    // NASA addresses are formatted lowercase hex elsewhere in the
    // codebase. Pin that the filter is case-sensitive — if anyone
    // ever upper-cases the format string, this test reminds them
    // to also update the filter (or normalise upstream).
    CHECK(!isBroadcastAddress("20.FF.FF"));
    CHECK(!isBroadcastAddress("20.Ff.fF"));
}

void test_suffix_anywhere_else_does_not_match() {
    // The pattern must be at the END. A "ff.ff" appearing mid-string
    // shouldn't trip the filter.
    CHECK(!isBroadcastAddress("ff.ff.20"));
    CHECK(!isBroadcastAddress("ff.ff.aa.bb"));
}

}   // namespace

int main() {
    test_real_indoor_addresses_pass_through();
    test_real_outdoor_addresses_pass_through();
    test_address_ending_in_single_ff_does_not_match();

    test_indoor_segment_broadcast_matches();
    test_outdoor_segment_broadcast_matches();
    test_any_prefix_with_ff_ff_suffix_matches();

    test_short_strings_handled_safely();
    test_minimum_matching_length();
    test_case_must_be_lowercase();
    test_suffix_anywhere_else_does_not_match();

    if (g_failures) {
        std::fprintf(stderr,
            "broadcast_address: %d/%d checks failed\n", g_failures, g_checks);
        return 1;
    }
    std::printf("broadcast_address: %d checks passed\n", g_checks);
    return 0;
}
