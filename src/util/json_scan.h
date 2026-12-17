#ifndef HEATSYNC_UTIL_JSON_SCAN_H
#define HEATSYNC_UTIL_JSON_SCAN_H

#include <Arduino.h>
#include <stdint.h>
#include <cmath>   // NAN — the default fallback for floatField() below

// Tiny JSON scan helpers shared by the net/* modules.
//
// These exist because pulling in ArduinoJson just to read a handful of
// known keys from a small JSON response costs ~30 KB of code + heap
// allocations for the parsed node tree — we'd be reintroducing the
// very heap pressure the net_resource refactor is fighting against.
// Instead, every net module hand-scans the body for the keys it needs.
//
// Until 2026-05-29 each module had its own 3-5 helper functions doing
// this. They were near-identical in intent but drifted apart in
// signature (some took quoted keys, some unquoted; some returned NaN
// on miss, some took an explicit fallback; some supported a startAt
// offset, some didn't). This module is the canonical version.
//
// Convention: ALWAYS pass the BARE key — `"version"`, not
// `"\"version\""`. The helpers wrap the key in double-quotes and search
// for the resulting `"version"` pattern, then look for the `:` that
// separates key from value.

namespace json_scan {

// Locate `"key"` in `body` starting at `startAt`. Returns the index of
// the opening quote, or -1 if the key is absent. Used as a building
// block; callers usually want one of the typed helpers below.
int findKey(const String &body, const char *key, int startAt = 0);

// Return the string value following the next occurrence of `"key"`.
// Returns "" if the key is missing or the value isn't a JSON string.
String stringField(const String &body, const char *key, int startAt = 0);

// Return the float value following `"key"`. Returns `fallback` if the
// key is missing or the value isn't parseable as a number.
float floatField(const String &body, const char *key,
                 float fallback = NAN, int startAt = 0);

// Return the integer value following `"key"`. Returns `fallback` if
// missing or unparseable. Use the same function for both signed and
// unsigned uses — caller casts the result.
int32_t intField(const String &body, const char *key,
                 int32_t fallback = -1, int startAt = 0);

// Return the substring INSIDE the `[…]` array that follows `"key"`.
// Bounded by `maxLen` to keep the parse cheap and avoid runaway scans
// on malformed JSON. Returns "" if no array is found within bounds.
String arrayBody(const String &body, const char *key,
                 int maxLen = 2048, int startAt = 0);

}   // namespace json_scan

#endif   // HEATSYNC_UTIL_JSON_SCAN_H
