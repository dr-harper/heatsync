#ifndef HEATSYNC_HA_CONTROLLER_ID_H
#define HEATSYNC_HA_CONTROLLER_ID_H

#include <string>
#include <cctype>

// Build the HA controllerId for this device.
//
// Used as the entity unique_id prefix and as the device.identifiers
// value in HA MQTT discovery payloads. The result is consumed inside
// MQTT topic segments, so the output is constrained to characters
// that are safe there: alphanumeric + underscore.
//
//   tag = nullptr/""  → "heatsync"            single-device default,
//                                              clean names
//   tag = "upstairs"  → "heatsync_upstairs"   multi-device case
//
// Bad input is sanitised rather than rejected — non-alnum, non-_
// characters are silently dropped. If every character is dropped
// (e.g. tag = "---"), no separator is added and the result is just
// "heatsync". The UI layer should also validate at input time so
// the user sees what'll be used, but this header-only helper is the
// guarantee that ha_bridge never publishes a malformed topic.

namespace ha {

inline std::string controllerIdFromTag(const char *tag) {
    std::string out = "heatsync";
    if (!tag) return out;

    std::string clean;
    for (const char *p = tag; *p; ++p) {
        unsigned char c = (unsigned char)*p;
        if (std::isalnum(c) || c == '_') clean += (char)c;
    }
    if (!clean.empty()) {
        out += '_';
        out += clean;
    }
    return out;
}

}   // namespace ha

#endif   // HEATSYNC_HA_CONTROLLER_ID_H
