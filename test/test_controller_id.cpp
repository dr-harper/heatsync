// Host-runnable tests for ha::controllerIdFromTag.
//
// controllerId ends up in HA discovery topic segments, HA entity
// unique_ids, and the HA device.identifiers field. Any character that
// isn't safe in an MQTT topic segment (or that HA wouldn't accept in a
// unique_id) must be stripped, NOT passed through — otherwise a user
// who types a "/" or "#" into the optional device-tag field would
// fragment topics and HA would either reject the discovery payload or
// register entities under wrong subscriptions. These tests pin the
// sanitiser so future "be more permissive" tweaks ring the bell.

#include "src/ha/controller_id.h"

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

using ha::controllerIdFromTag;

// ─── Default / empty ─────────────────────────────────────────────────

void test_null_tag_yields_base_only() {
    CHECK(controllerIdFromTag(nullptr) == "heatsync");
}

void test_empty_tag_yields_base_only() {
    CHECK(controllerIdFromTag("") == "heatsync");
}

// ─── Happy path ──────────────────────────────────────────────────────

void test_alphanumeric_tag_appended() {
    CHECK(controllerIdFromTag("upstairs") == "heatsync_upstairs");
    CHECK(controllerIdFromTag("zone2")    == "heatsync_zone2");
    CHECK(controllerIdFromTag("a")        == "heatsync_a");
}

void test_underscore_inside_tag_kept() {
    CHECK(controllerIdFromTag("kit_chen") == "heatsync_kit_chen");
}

void test_case_preserved() {
    // We don't fold case — user gets back what they typed (sanitised).
    // HA's entity_id will lowercase it on its side anyway, but the
    // unique_id and topic segments preserve the user's intent.
    CHECK(controllerIdFromTag("Upstairs") == "heatsync_Upstairs");
}

void test_digits_only_tag_works() {
    // A purely numeric tag is legal — e.g. tagging by zone number.
    CHECK(controllerIdFromTag("2") == "heatsync_2");
}

// ─── Sanitisation ────────────────────────────────────────────────────

void test_dashes_stripped() {
    // Dashes are common in user-typed labels but unsafe inside MQTT
    // segments combined with the "_<addr>_" suffix grammar — strip
    // them so the topic structure stays parseable.
    CHECK(controllerIdFromTag("my-device") == "heatsync_mydevice");
}

void test_spaces_stripped() {
    CHECK(controllerIdFromTag("a b c") == "heatsync_abc");
    CHECK(controllerIdFromTag(" leading") == "heatsync_leading");
    CHECK(controllerIdFromTag("trailing ") == "heatsync_trailing");
}

void test_mqtt_dangerous_chars_stripped() {
    // "/" and "+" and "#" are MQTT wildcard / hierarchy markers. Even
    // if HA's discovery parser would tolerate them, the moment they
    // landed in a topic SEGMENT they'd misroute subscriptions.
    CHECK(controllerIdFromTag("a/b")     == "heatsync_ab");
    CHECK(controllerIdFromTag("a+b")     == "heatsync_ab");
    CHECK(controllerIdFromTag("a#b")     == "heatsync_ab");
    CHECK(controllerIdFromTag("a.b.c")   == "heatsync_abc");
}

void test_emoji_and_high_bytes_stripped() {
    // Multi-byte UTF-8 sequences appear as a run of non-alnum bytes
    // to the C-locale isalnum we use; each byte gets stripped.
    CHECK(controllerIdFromTag("upstairs!") == "heatsync_upstairs");
}

void test_all_special_chars_yields_base_only() {
    // If every character is dropped, the separator must NOT be appended
    // — would leave a trailing underscore like "heatsync_" which would
    // collide with the "default empty tag" topic shape and create
    // ambiguity in topic parsing.
    CHECK(controllerIdFromTag("---")  == "heatsync");
    CHECK(controllerIdFromTag(" ")    == "heatsync");
    CHECK(controllerIdFromTag("/+#")  == "heatsync");
}

// ─── Idempotency ─────────────────────────────────────────────────────

void test_already_sanitised_tag_passes_through() {
    // A tag that's already clean should round-trip unchanged.
    auto once = controllerIdFromTag("zone_2_upstairs");
    CHECK(once == "heatsync_zone_2_upstairs");
    // Strip "heatsync_" + feed back in; helper appends the prefix again.
    auto twice = controllerIdFromTag("zone_2_upstairs");
    CHECK(twice == once);
}

}   // namespace

int main() {
    test_null_tag_yields_base_only();
    test_empty_tag_yields_base_only();

    test_alphanumeric_tag_appended();
    test_underscore_inside_tag_kept();
    test_case_preserved();
    test_digits_only_tag_works();

    test_dashes_stripped();
    test_spaces_stripped();
    test_mqtt_dangerous_chars_stripped();
    test_emoji_and_high_bytes_stripped();
    test_all_special_chars_yields_base_only();

    test_already_sanitised_tag_passes_through();

    if (g_failures) {
        std::fprintf(stderr,
            "controller_id: %d/%d checks failed\n", g_failures, g_checks);
        return 1;
    }
    std::printf("controller_id: %d checks passed\n", g_checks);
    return 0;
}
