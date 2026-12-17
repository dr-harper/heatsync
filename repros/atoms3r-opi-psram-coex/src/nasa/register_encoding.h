#ifndef HEATSYNC_NASA_REGISTER_ENCODING_H
#define HEATSYNC_NASA_REGISTER_ENCODING_H

#include <cstdint>
#include <cstring>

// Encode a float `value` into the int32 a NASA register expects, given
// the encoding tag the caller supplied. Pure, host-testable; used by
// the /api/bus/probe handler to translate a user-friendly form-value
// (e.g. -5.0 °C) into the on-wire integer (e.g. -50 for `int16x10`).
//
// Tags:
//   "int16x10"  value × 10 (signed temp VARs, e.g. 0x4248 water-law,
//                 0x4254 ambient setpoint, 0x426A disinfection target)
//   "bool"      0 or 1 (true if value != 0)
//   "int16"     signed int cast
//   "u8" | "u16" unsigned int cast (encoded as int32 — caller's
//                 responsibility that the value is in range)
//   "raw"       cast as-is
//
// Unknown tag returns false with `*out` unchanged; caller surfaces a
// 400 to the user.

namespace nasa_reg {

inline bool encodeForRegister(float value, const char *encoding, int32_t *out) {
    if (!encoding || !out) return false;
    if (std::strcmp(encoding, "int16x10") == 0) {
        *out = (int32_t)(value * 10.0f);
        return true;
    }
    if (std::strcmp(encoding, "bool") == 0) {
        *out = value != 0.0f ? 1 : 0;
        return true;
    }
    if (std::strcmp(encoding, "raw")   == 0 ||
        std::strcmp(encoding, "int16") == 0 ||
        std::strcmp(encoding, "u8")    == 0 ||
        std::strcmp(encoding, "u16")   == 0) {
        *out = (int32_t)value;
        return true;
    }
    return false;
}

}   // namespace nasa_reg

#endif   // HEATSYNC_NASA_REGISTER_ENCODING_H
