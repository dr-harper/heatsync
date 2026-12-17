// Host-runnable tests for src/util/json_scan.cpp.
//
// json_scan is what every net/* module uses to pull keys out of bodies
// returned by carbon-intensity / weather / Octopus / HA. Off-by-one bugs
// in here silently corrupt readings on the dashboard — exactly the
// failure class unit tests are good at catching. We pull in the real
// .cpp (see test/Makefile EXTRA_SRCS_test_json_scan) so a regression in
// the production parser fails CI, not just in the test fixture.

#include "src/util/json_scan.h"

#include <cassert>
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

// ─── findKey ─────────────────────────────────────────────────────────

void test_find_key_basic() {
    String body = R"({"foo":1,"bar":2})";
    CHECK(json_scan::findKey(body, "foo") == 1);   // opening quote of "foo"
    CHECK(json_scan::findKey(body, "bar") == 9);
    CHECK(json_scan::findKey(body, "missing") == -1);
}

void test_find_key_respects_start() {
    // Two occurrences of the same key — startAt skips past the first.
    String body = R"({"x":1,"y":{"x":2}})";
    int first = json_scan::findKey(body, "x");
    CHECK(first == 1);
    int second = json_scan::findKey(body, "x", first + 1);
    CHECK(second > first);
    CHECK(second == 12);
}

void test_find_key_unquoted_value_string_no_false_match() {
    // "foo" must not match the bare characters foo inside a value string.
    String body = R"({"name":"foobar","real":1})";
    CHECK(json_scan::findKey(body, "real") > 0);
    // A search for "real" should land on the actual key, not earlier.
    int realIdx = json_scan::findKey(body, "real");
    CHECK(body.substring(realIdx, realIdx + 6) == String("\"real\""));
}

// ─── stringField ─────────────────────────────────────────────────────

void test_string_field_basic() {
    String body = R"({"id":"abc-123","mode":"heat"})";
    CHECK(json_scan::stringField(body, "id")   == String("abc-123"));
    CHECK(json_scan::stringField(body, "mode") == String("heat"));
    CHECK(json_scan::stringField(body, "ghost") == String(""));
}

void test_string_field_whitespace_around_colon() {
    // Real APIs pretty-print. The parser must tolerate spaces between
    // `"key"` and `:` and the value.
    String body = R"({ "a" : "spaced" , "b":"tight" })";
    CHECK(json_scan::stringField(body, "a") == String("spaced"));
    CHECK(json_scan::stringField(body, "b") == String("tight"));
}

void test_string_field_skips_if_value_is_not_a_string() {
    // "mode" exists but its value is a number, not a string → return "".
    String body = R"({"mode":3,"label":"ok"})";
    CHECK(json_scan::stringField(body, "mode")  == String(""));
    CHECK(json_scan::stringField(body, "label") == String("ok"));
}

// ─── floatField ──────────────────────────────────────────────────────

void test_float_field_basic() {
    String body = R"({"t":21.5,"i":42,"neg":-3.25})";
    CHECK(std::fabs(json_scan::floatField(body, "t")   - 21.5f)  < 1e-4);
    CHECK(std::fabs(json_scan::floatField(body, "i")   - 42.0f)  < 1e-4);
    CHECK(std::fabs(json_scan::floatField(body, "neg") + 3.25f) < 1e-4);
}

void test_float_field_fallback_on_miss() {
    String body = R"({"t":21.5})";
    CHECK(std::isnan(json_scan::floatField(body, "missing")));   // default NAN
    CHECK(json_scan::floatField(body, "missing", -1.0f) == -1.0f);
}

void test_float_field_fallback_on_unparseable_value() {
    // Value is a string, not a number — must fall back.
    String body = R"({"t":"twenty-one"})";
    CHECK(json_scan::floatField(body, "t", -9.0f) == -9.0f);
}

void test_float_field_with_explicit_plus_sign() {
    String body = R"({"x":+3.5})";
    CHECK(std::fabs(json_scan::floatField(body, "x") - 3.5f) < 1e-4);
}

// ─── intField ────────────────────────────────────────────────────────

void test_int_field_basic() {
    String body = R"({"n":42,"neg":-7})";
    CHECK(json_scan::intField(body, "n")   == 42);
    CHECK(json_scan::intField(body, "neg") == -7);
}

void test_int_field_truncates_floats() {
    // Caller asked for int, value is a float — we cast, matching the
    // existing production behaviour (no error, lose the fraction).
    String body = R"({"n":3.9})";
    CHECK(json_scan::intField(body, "n") == 3);
}

void test_int_field_fallback() {
    String body = R"({"n":42})";
    CHECK(json_scan::intField(body, "missing")          == -1);   // default
    CHECK(json_scan::intField(body, "missing", 99)      == 99);
}

// ─── arrayBody ───────────────────────────────────────────────────────

void test_array_body_basic() {
    String body = R"({"vals":[1,2,3],"empty":[]})";
    CHECK(json_scan::arrayBody(body, "vals")  == String("1,2,3"));
    CHECK(json_scan::arrayBody(body, "empty") == String(""));
    // Missing key → empty.
    CHECK(json_scan::arrayBody(body, "ghost") == String(""));
}

void test_array_body_respects_max_len() {
    // The maxLen guard exists to prevent runaway scans on malformed
    // JSON. Cap below the array's actual content length → return "".
    String body = R"({"vals":[1,2,3,4,5,6,7,8,9]})";
    CHECK(json_scan::arrayBody(body, "vals", 100) == String("1,2,3,4,5,6,7,8,9"));
    CHECK(json_scan::arrayBody(body, "vals", 5)   == String(""));
}

void test_array_body_returns_empty_when_value_is_not_array() {
    // "vals" is an object, not an array → empty.
    String body = R"({"vals":{"a":1}})";
    CHECK(json_scan::arrayBody(body, "vals") == String(""));
}

// ─── Realistic payload smoke ─────────────────────────────────────────

void test_carbon_like_payload() {
    // Trimmed shape of the carbon-intensity body we actually parse.
    String body = R"({"data":[{"from":"2026-05-29T14:00Z","intensity":{"forecast":120,"index":"low"}}]})";
    CHECK(json_scan::intField(body, "forecast")    == 120);
    CHECK(json_scan::stringField(body, "index")    == String("low"));
    CHECK(json_scan::stringField(body, "from")     == String("2026-05-29T14:00Z"));
}

}   // namespace

int main() {
    test_find_key_basic();
    test_find_key_respects_start();
    test_find_key_unquoted_value_string_no_false_match();

    test_string_field_basic();
    test_string_field_whitespace_around_colon();
    test_string_field_skips_if_value_is_not_a_string();

    test_float_field_basic();
    test_float_field_fallback_on_miss();
    test_float_field_fallback_on_unparseable_value();
    test_float_field_with_explicit_plus_sign();

    test_int_field_basic();
    test_int_field_truncates_floats();
    test_int_field_fallback();

    test_array_body_basic();
    test_array_body_respects_max_len();
    test_array_body_returns_empty_when_value_is_not_array();

    test_carbon_like_payload();

    if (g_failures) {
        std::fprintf(stderr,
            "json_scan: %d/%d checks failed\n", g_failures, g_checks);
        return 1;
    }
    std::printf("json_scan: %d checks passed\n", g_checks);
    return 0;
}
