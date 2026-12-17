// Host-runnable tests for src/nasa/util.cpp — hex/bytes conversions.
//
// Used by the sniffer page, the diagnostic dumps, and the upstream
// NASA decoder to format and parse packet bytes. A bug here either
// shows wrong bytes on the sniffer ("am I really seeing 0xa1?") or
// quietly mis-parses an injected packet during a debug session.
// All four functions are pure already — no refactor.

#include "src/nasa/util.h"

#include <cstdio>
#include <string>
#include <vector>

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

using esphome::samsung_ac::long_to_hex;
using esphome::samsung_ac::hex_to_int;
using esphome::samsung_ac::bytes_to_hex;
using esphome::samsung_ac::hex_to_bytes;

// ─── long_to_hex ─────────────────────────────────────────────────────

void test_long_to_hex_basic() {
    // Lowercase, two-digit minimum width.
    CHECK(long_to_hex(0)    == "00");
    CHECK(long_to_hex(1)    == "01");
    CHECK(long_to_hex(15)   == "0f");
    CHECK(long_to_hex(16)   == "10");
    CHECK(long_to_hex(255)  == "ff");
}

void test_long_to_hex_grows_beyond_two_chars() {
    // %02 sets a MINIMUM width of 2, doesn't truncate larger values.
    CHECK(long_to_hex(256)    == "100");
    CHECK(long_to_hex(0xabcd) == "abcd");
}

// ─── hex_to_int ──────────────────────────────────────────────────────

void test_hex_to_int_basic() {
    CHECK(hex_to_int("00")   == 0);
    CHECK(hex_to_int("0f")   == 15);
    CHECK(hex_to_int("ff")   == 255);
    CHECK(hex_to_int("100")  == 256);
    CHECK(hex_to_int("abcd") == 0xabcd);
}

void test_hex_to_int_case_insensitive() {
    // strtol(.., 16) accepts either case.
    CHECK(hex_to_int("AB")   == 0xab);
    CHECK(hex_to_int("aB")   == 0xab);
    CHECK(hex_to_int("Ff")   == 255);
}

void test_hex_to_int_invalid_returns_zero() {
    // strtol returns 0 when no conversion was performed. Documented
    // behaviour rather than throwing; callers upstream rely on this.
    CHECK(hex_to_int("")        == 0);
    CHECK(hex_to_int("garbage") == 0);
}

// ─── bytes_to_hex ────────────────────────────────────────────────────

void test_bytes_to_hex_full_vector() {
    std::vector<uint8_t> v = {0x00, 0x0f, 0xa1, 0xff};
    CHECK(bytes_to_hex(v) == "000fa1ff");
}

void test_bytes_to_hex_empty_vector() {
    std::vector<uint8_t> v;
    CHECK(bytes_to_hex(v) == "");
}

void test_bytes_to_hex_range() {
    // The (start, end) overload formats a half-open slice — useful
    // for the sniffer when only a packet's payload (not header) is
    // wanted.
    std::vector<uint8_t> v = {0x32, 0x14, 0x07, 0xa1, 0xff};
    CHECK(bytes_to_hex(v, 0, v.size()) == "321407a1ff");
    CHECK(bytes_to_hex(v, 1, 4)        == "1407a1");
    CHECK(bytes_to_hex(v, 2, 3)        == "07");
    CHECK(bytes_to_hex(v, 0, 0)        == "");
}

void test_bytes_to_hex_is_lowercase() {
    // Pin the casing — switching it (or letting a future tweak make
    // it uppercase) would break grep-based smoke tests over the
    // sniffer's output and any HA automations that watch the topic.
    std::vector<uint8_t> v = {0xab, 0xcd, 0xef};
    CHECK(bytes_to_hex(v) == "abcdef");
}

// ─── hex_to_bytes ────────────────────────────────────────────────────

void test_hex_to_bytes_round_trips_with_bytes_to_hex() {
    std::vector<uint8_t> v = {0x32, 0x14, 0x07, 0xa1, 0xff, 0x00, 0x10};
    auto round = hex_to_bytes(bytes_to_hex(v));
    CHECK(round.size() == v.size());
    for (size_t i = 0; i < v.size(); ++i) {
        CHECK(round[i] == v[i]);
    }
}

void test_hex_to_bytes_handles_uppercase() {
    auto v = hex_to_bytes("ABCDEF");
    CHECK(v.size() == 3);
    CHECK(v[0] == 0xab);
    CHECK(v[1] == 0xcd);
    CHECK(v[2] == 0xef);
}

void test_hex_to_bytes_empty_returns_empty() {
    CHECK(hex_to_bytes("").empty());
}

void test_hex_to_bytes_odd_length_drops_last_nybble_into_its_own_byte() {
    // Document the quirk: an odd-length input doesn't error — the last
    // single hex digit becomes its own byte (so "abc" → [0xab, 0x0c]).
    // Not necessarily desirable but worth pinning so a future change
    // is intentional.
    auto v = hex_to_bytes("abc");
    CHECK(v.size() == 2);
    CHECK(v[0] == 0xab);
    CHECK(v[1] == 0x0c);
}

}   // namespace

int main() {
    test_long_to_hex_basic();
    test_long_to_hex_grows_beyond_two_chars();

    test_hex_to_int_basic();
    test_hex_to_int_case_insensitive();
    test_hex_to_int_invalid_returns_zero();

    test_bytes_to_hex_full_vector();
    test_bytes_to_hex_empty_vector();
    test_bytes_to_hex_range();
    test_bytes_to_hex_is_lowercase();

    test_hex_to_bytes_round_trips_with_bytes_to_hex();
    test_hex_to_bytes_handles_uppercase();
    test_hex_to_bytes_empty_returns_empty();
    test_hex_to_bytes_odd_length_drops_last_nybble_into_its_own_byte();

    if (g_failures) {
        std::fprintf(stderr,
            "nasa_util: %d/%d checks failed\n", g_failures, g_checks);
        return 1;
    }
    std::printf("nasa_util: %d checks passed\n", g_checks);
    return 0;
}
