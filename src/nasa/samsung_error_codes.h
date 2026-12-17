#ifndef SAMSUNG_ERROR_CODES_H
#define SAMSUNG_ERROR_CODES_H

#include <cstddef>
#include <cstdint>

// Samsung EHS / DVM-S NASA fault code → plain-English description.
//
// Codes are the raw integers reported on NASA register 0x8235
// (ENUM_out_error_code) or equivalent, matching the E-XXX numbers on
// the outdoor unit's PCB LED display. Coverage focuses on codes we've
// observed on E-series (E5xx/E6xx family) plus the "always-seen"
// commonly-reported set from the Samsung service manual for
// AE080/AE120 domestic units.
//
// Returns:
//   Pointer to a PROGMEM'd C string owned by the lookup — safe to hold
//   for the lifetime of the sketch but do NOT modify. NULL if no
//   description is known for the code (caller should fall back to
//   the raw number in that case).
//
// PROGMEM footprint: ~2.5 KB. Kept in flash so no runtime heap cost.
const char *samsungErrorDescription(int code);

// Total number of entries in the internal table — useful for tests.
size_t samsungErrorTableSize();

#endif   // SAMSUNG_ERROR_CODES_H
