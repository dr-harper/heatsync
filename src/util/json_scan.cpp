#include "src/util/json_scan.h"

#include <cmath>

namespace json_scan {

int findKey(const String &body, const char *key, int startAt) {
    String pat;
    pat.reserve(strlen(key) + 2);
    pat = "\"";
    pat += key;
    pat += "\"";
    return body.indexOf(pat, startAt);
}

// Skip whitespace, then a single ':' separator, then more whitespace.
// Returns the index of the first non-whitespace, non-colon character
// after `from`, or -1 if we ran off the end or the colon was missing.
static int skipColon(const String &body, int from) {
    int i = from;
    int n = (int)body.length();
    while (i < n && (body[i] == ' ' || body[i] == '\t' ||
                     body[i] == '\r' || body[i] == '\n')) i++;
    if (i >= n || body[i] != ':') return -1;
    i++;
    while (i < n && (body[i] == ' ' || body[i] == '\t' ||
                     body[i] == '\r' || body[i] == '\n')) i++;
    return i;
}

String stringField(const String &body, const char *key, int startAt) {
    int k = findKey(body, key, startAt);
    if (k < 0) return "";
    // Skip past the key's closing quote — findKey returned the index
    // of the opening quote, so we add the bare key length + 2.
    int after = k + (int)strlen(key) + 2;
    int valStart = skipColon(body, after);
    if (valStart < 0) return "";
    if (valStart >= (int)body.length() || body[valStart] != '"') return "";
    int valEnd = body.indexOf('"', valStart + 1);
    if (valEnd < 0) return "";
    return body.substring(valStart + 1, valEnd);
}

// Internal helper: parse a numeric value starting at `pos` in body.
// Sets `outNew` to one-past-last-digit so callers can chain. Returns
// true on success.
static bool parseNumberAt(const String &body, int pos, double *outVal, int *outNew) {
    int n = (int)body.length();
    int i = pos;
    bool neg = false;
    if (i < n && (body[i] == '-' || body[i] == '+')) {
        neg = (body[i] == '-');
        i++;
    }
    int start = i;
    while (i < n && body[i] >= '0' && body[i] <= '9') i++;
    bool hadDigit = (i > start);
    if (i < n && body[i] == '.') {
        i++;
        while (i < n && body[i] >= '0' && body[i] <= '9') { i++; hadDigit = true; }
    }
    if (!hadDigit) return false;
    String s = body.substring(start, i);
    double v = s.toDouble();
    *outVal = neg ? -v : v;
    *outNew = i;
    return true;
}

float floatField(const String &body, const char *key,
                 float fallback, int startAt) {
    int k = findKey(body, key, startAt);
    if (k < 0) return fallback;
    int after = k + (int)strlen(key) + 2;
    int valStart = skipColon(body, after);
    if (valStart < 0) return fallback;
    double v;
    int newPos;
    if (!parseNumberAt(body, valStart, &v, &newPos)) return fallback;
    return (float)v;
}

int32_t intField(const String &body, const char *key,
                 int32_t fallback, int startAt) {
    int k = findKey(body, key, startAt);
    if (k < 0) return fallback;
    int after = k + (int)strlen(key) + 2;
    int valStart = skipColon(body, after);
    if (valStart < 0) return fallback;
    double v;
    int newPos;
    if (!parseNumberAt(body, valStart, &v, &newPos)) return fallback;
    return (int32_t)v;
}

String arrayBody(const String &body, const char *key,
                 int maxLen, int startAt) {
    int k = findKey(body, key, startAt);
    if (k < 0) return "";
    int after = k + (int)strlen(key) + 2;
    int valStart = skipColon(body, after);
    if (valStart < 0) return "";
    if (valStart >= (int)body.length() || body[valStart] != '[') return "";
    int valEnd = body.indexOf(']', valStart + 1);
    if (valEnd < 0) return "";
    if (valEnd - (valStart + 1) > maxLen) return "";
    return body.substring(valStart + 1, valEnd);
}

}   // namespace json_scan
