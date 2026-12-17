#ifndef CARBON_H
#define CARBON_H

#include <Arduino.h>
#include "config.h"

// UK National Grid carbon-intensity tracker. Fetches half-hourly
// gCO₂/kWh from carbonintensity.org.uk, regional to the user's
// postcode (resolved once from their weather lat/lon via postcodes.io
// and cached in NVS).
//
// Discipline:
//   • Off by default. Toggle in /config.
//   • Poll every 30 minutes when enabled.
//   • One regional API call per cycle returns current + 48 future
//     half-hour slots (24 h forecast).
//   • Read-only this phase — scheduling integration is Phase 2.

#define CARBON_HOURLY_SLOTS  48     // 24 h × 2 = 48 half-hour windows

struct CarbonCache {
    bool     valid;
    bool     enabled;                    // mirror of cfg.carbonEnabled
    char     postcode[8];                // outward code e.g. "SO51"
    char     regionShortname[24];        // e.g. "South England"
    uint16_t currentG;                   // current gCO₂/kWh
    uint16_t forecastG[CARBON_HOURLY_SLOTS]; // next 48 half-hour slots
    uint8_t  forecastCount;
    uint32_t firstSlotEpoch;             // unix epoch of forecastG[0]
    uint32_t lastFetchEpoch;
    uint32_t lastAttemptMs;
    char     lastError[80];
};

void setupCarbon(HvacConfig &cfg);
void carbonTick();
void carbonForceRefresh();

// Resolve a lat/lon to a UK outward postcode via postcodes.io. Used
// once when the user saves their weather location. Returns true and
// fills `outPostcode` (up to outSize bytes) on success.
bool carbonResolvePostcode(float lat, float lon, char *outPostcode, size_t outSize);

const CarbonCache *carbonGet();

// Decision helpers for Phase-2 scheduling. Both treat the cached
// forecast as the source of truth — they return sensible defaults
// (false / 0) when no forecast is yet available, so callers don't
// over-heat on a cold-boot device with empty cache.

// True if `now` (unix epoch) falls within the daily-greenest
// `windowSlots` × 30 min window of the forecast. `windowSlots` of 6
// is a 3-hour window; pass 4 for a 2-hour window.
bool carbonNowInGreenestWindow(uint32_t now, uint8_t windowSlots);

// Returns the mean intensity (gCO₂/kWh) of the lowest-mean
// `windowSlots`-slot window in the cached forecast, plus the start
// epoch via *outStart. Useful for UI ("next green window starts at
// 02:30") and for the DHW status string. Returns 0 with outStart=0
// if no valid forecast cached.
uint16_t carbonGreenestWindow(uint8_t windowSlots, uint32_t *outStart);

#endif // CARBON_H
