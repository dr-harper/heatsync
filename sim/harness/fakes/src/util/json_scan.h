#ifndef HEATSYNC_SIM_JSON_SCAN_H
#define HEATSYNC_SIM_JSON_SCAN_H
#include <Arduino.h>
#include <cmath>
#include <string>
namespace json_scan {
// Enough of the real helper for {"temperature": 20.5}.
inline float floatField(const String &body, const char *key, float fallback = NAN) {
    std::string b = body.c_str();
    size_t k = b.find(std::string("\"") + key + "\"");
    if (k == std::string::npos) return fallback;
    size_t c = b.find(':', k);
    if (c == std::string::npos) return fallback;
    const char *start = b.c_str() + c + 1;
    char *end = nullptr;
    float v = std::strtof(start, &end);
    return end == start ? fallback : v;
}
}
#endif
