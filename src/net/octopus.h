#ifndef OCTOPUS_H
#define OCTOPUS_H

// Octopus Energy account → tariff lookup. User-triggered (not periodic):
// they enter API key + account number on /config/data-sources, click
// "Look up", and we propose off-peak windows + rates derived from the
// live tariff. Phase 1 supports static time-of-use tariffs only —
// Cosy, Go, Flux, Saver. Agile and Tracker need half-hourly scheduling
// and land in Phase 2.

#include <Arduino.h>
#include "config.h"

namespace octopus {

constexpr uint8_t MAX_WINDOWS = TARIFF_WINDOW_MAX;  // 3

struct ProposedWindow {
    uint8_t startHour;
    uint8_t endHour;
};

struct LookupResult {
    bool    ok                         = false;
    char    tariffName[48]             = {0};   // "Octopus Cosy", "Octopus Go", ...
    char    productSlug[32]            = {0};   // "COSY-22-12-08"
    char    tariffCode[40]             = {0};   // full "E-1R-COSY-22-12-08-A"
    float   peakPence                  = 0.0f;
    float   offPeakPence               = 0.0f;
    ProposedWindow windows[MAX_WINDOWS] = {};
    uint8_t windowCount                = 0;
    bool    halfHourly                 = false; // Agile / Tracker — needs DHW mode 4
    char    errorMsg[120]              = {0};
};

// Fire two HTTPS calls (accounts + standard-unit-rates), parse the
// response, return the proposed windows + rates. Blocks for ~3-8 s.
// Caller must already have validated apiKey + accountNumber as non-empty.
LookupResult lookup(const String &apiKey, const String &accountNumber);

// Apply a successful LookupResult's windows + rates to the live
// HvacConfig. Caller is responsible for calling savePersistedConfig()
// afterwards.
void applyToConfig(HvacConfig &cfg, const LookupResult &r);

// Mask an API key for safe display: "sk_live_***...abcd". Returns the
// passed-in `out` for convenience. `out` should be at least 24 bytes.
const char *maskKey(const char *apiKey, char *out, size_t outLen);

}  // namespace octopus

#endif  // OCTOPUS_H
