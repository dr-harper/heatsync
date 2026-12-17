// Host-runnable tests for nasa_reg::encodeForRegister.
//
// Translates a float (what the user types) into the int32 a NASA
// register expects on the wire (what `publish_raw_write` sends).
// Used by /api/bus/probe. Bugs here mean every probed write lands on
// the wrong value — silent corruption with no error returned. Pin
// each encoding tag with explicit truth-table coverage.

#include "src/nasa/register_encoding.h"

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

using nasa_reg::encodeForRegister;

// ─── int16x10 — the most common temperature encoding ────────────────

void test_int16x10_simple_positive() {
    int32_t out = 0;
    CHECK(encodeForRegister(2.5f, "int16x10", &out));
    CHECK(out == 25);
}

void test_int16x10_simple_negative() {
    int32_t out = 0;
    CHECK(encodeForRegister(-5.0f, "int16x10", &out));
    CHECK(out == -50);
}

void test_int16x10_zero() {
    int32_t out = 99;
    CHECK(encodeForRegister(0.0f, "int16x10", &out));
    CHECK(out == 0);
}

void test_int16x10_typical_water_law_dial() {
    // The user's water-law offset slider has 0.5 °C steps. Verify each
    // produces the expected on-wire integer.
    int32_t out;
    encodeForRegister(0.5f,  "int16x10", &out); CHECK(out == 5);
    encodeForRegister(1.0f,  "int16x10", &out); CHECK(out == 10);
    encodeForRegister(2.5f,  "int16x10", &out); CHECK(out == 25);
    encodeForRegister(-2.5f, "int16x10", &out); CHECK(out == -25);
    encodeForRegister(5.0f,  "int16x10", &out); CHECK(out == 50);
    encodeForRegister(-5.0f, "int16x10", &out); CHECK(out == -50);
}

void test_int16x10_fractional_rounded_toward_zero() {
    // The cast truncates — not a bug, but pinned so a future "round to
    // nearest" change is intentional. 0.34 → 3.4 → 3.
    int32_t out;
    encodeForRegister(0.34f, "int16x10", &out); CHECK(out == 3);
    encodeForRegister(-0.34f, "int16x10", &out); CHECK(out == -3);
}

// ─── bool ───────────────────────────────────────────────────────────

void test_bool_truthy_falsy() {
    int32_t out;
    encodeForRegister(0.0f,  "bool", &out); CHECK(out == 0);
    encodeForRegister(1.0f,  "bool", &out); CHECK(out == 1);
    encodeForRegister(-1.0f, "bool", &out); CHECK(out == 1);
    encodeForRegister(0.5f,  "bool", &out); CHECK(out == 1);
}

// ─── int16 / u8 / u16 / raw — all signed-cast equivalent ────────────

void test_integer_casts_truncate() {
    int32_t out;
    encodeForRegister(42.7f, "int16", &out); CHECK(out == 42);
    encodeForRegister(255.0f, "u8",   &out); CHECK(out == 255);
    encodeForRegister(60000.0f, "u16", &out); CHECK(out == 60000);
    encodeForRegister(-1.0f, "raw",   &out); CHECK(out == -1);
}

void test_integer_overflow_clamps_per_int32() {
    // We deliberately don't bounds-check inside the encoder — the
    // caller is responsible for not asking for u8=300. But verify the
    // cast doesn't silently produce something pathological — int32
    // cast of 300.0f is just 300, fits.
    int32_t out;
    encodeForRegister(300.0f, "u8", &out); CHECK(out == 300);
}

// ─── Error path ─────────────────────────────────────────────────────

void test_unknown_encoding_returns_false() {
    int32_t out = 99;
    CHECK(!encodeForRegister(1.0f, "garbage", &out));
    // `out` left untouched per the documented contract.
    CHECK(out == 99);
}

void test_null_inputs_handled_safely() {
    int32_t out = 99;
    CHECK(!encodeForRegister(1.0f, nullptr, &out));
    CHECK(!encodeForRegister(1.0f, "int16x10", nullptr));
    // Neither call should crash; both return false.
}

void test_empty_encoding_string_is_not_a_match() {
    int32_t out = 99;
    CHECK(!encodeForRegister(1.0f, "", &out));
    CHECK(out == 99);
}

// ─── Round-trip with real register values from production code ──────

void test_real_register_values_from_production() {
    // These are the actual values our protocol_nasa.cpp encodes for
    // production writes — verify the helper produces identical int32s.
    int32_t out;
    // 0x4248 water-law offset: value * 10
    encodeForRegister(0.5f, "int16x10", &out); CHECK(out == 5);     // matches publish_request line 566
    // 0x426A disinfection target (FSV3044): value * 10
    encodeForRegister(65.0f, "int16x10", &out); CHECK(out == 650);  // line 607
    // 0x4099 disinfection enabled (FSV3041): bool → 1
    encodeForRegister(1.0f, "bool", &out); CHECK(out == 1);         // line 588
    // 0x4254 heating-curve ambient max (FSV2011): value * 10
    encodeForRegister(-15.0f, "int16x10", &out); CHECK(out == -150);// line 622
}

}   // namespace

int main() {
    test_int16x10_simple_positive();
    test_int16x10_simple_negative();
    test_int16x10_zero();
    test_int16x10_typical_water_law_dial();
    test_int16x10_fractional_rounded_toward_zero();

    test_bool_truthy_falsy();

    test_integer_casts_truncate();
    test_integer_overflow_clamps_per_int32();

    test_unknown_encoding_returns_false();
    test_null_inputs_handled_safely();
    test_empty_encoding_string_is_not_a_match();

    test_real_register_values_from_production();

    if (g_failures) {
        std::fprintf(stderr,
            "register_encoding: %d/%d checks failed\n", g_failures, g_checks);
        return 1;
    }
    std::printf("register_encoding: %d checks passed\n", g_checks);
    return 0;
}
