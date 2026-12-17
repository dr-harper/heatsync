#ifndef OCTOPUS_AGILE_H
#define OCTOPUS_AGILE_H

// Octopus Agile (and Tracker — same half-hourly machinery) price cache.
//
// Background fetcher that calls api.octopus.energy every 30 min for
// the upcoming half-hour rates of the user's tariff. Cache lives in
// RAM only; rebuilt from boot. Powers DHW schedule mode 4 (Agile).
//
// Cache size is 96 slots (48 h × 2 half-hours) so we can see
// tomorrow's prices once Octopus publishes them at 16:00 today.

#include <Arduino.h>
#include "config.h"
#include <cmath>   // NAN used by the inline cheapestBlockOf below

namespace octopus_agile {

constexpr uint16_t MAX_SLOTS = 96;

struct Slot {
    uint32_t epochStart;   // seconds since 1970 UTC, half-hour boundary
    float    pence;        // value_inc_vat, pence/kWh (can be negative)
};

struct Cache {
    bool     valid           = false;
    uint16_t slotCount       = 0;
    Slot     slots[MAX_SLOTS];
    uint32_t lastFetchEpoch  = 0;
    char     lastError[80]   = {0};
};

// Read-only accessor. Returned pointer remains valid until the next
// refresh — callers can keep a reference for the duration of a single
// scheduling decision.
const Cache *get();

// Tick from the main loop. Internally throttled (30-min cadence with
// retry-on-fail at 5 min). Reads cfgPtr->octopusTariffCode +
// octopusHalfHourly to decide whether to fetch at all.
void tick(HvacConfig *cfgPtr);

// Find the cheapest contiguous N-slot block starting at or after
// `nowEpoch`. Returns the starting Slot pointer + average pence into
// `outAvgPence`. Returns nullptr if not enough future slots in the
// cache. `slotCount` is in half-hours (e.g. 2 = one hour, 3 = 90 min).
const Slot *cheapestBlock(uint32_t nowEpoch, uint8_t slotCount, float *outAvgPence);

// Pure helper — the same algorithm, but operating on a caller-supplied
// slots array instead of the module's private cache. Extracted so the
// sliding-window + contiguity logic can be unit-tested without a real
// Octopus fetch. cheapestBlock() above is a thin wrapper around this.
//
// Slots are assumed to be in ascending epochStart order. Half-hour
// boundaries (1800-second steps) define what "contiguous" means; any
// candidate block whose first and last slots are NOT exactly
// slotCount*1800 apart is skipped, so a gap in the cache can never
// produce a false "cheapest 3-h block straddling tomorrow afternoon."
inline const Slot *cheapestBlockOf(const Slot *slots, uint16_t count,
                                   uint32_t nowEpoch, uint8_t slotCount,
                                   float *outAvgPence) {
    if (!slots || count < slotCount || slotCount == 0) {
        if (outAvgPence) *outAvgPence = NAN;
        return nullptr;
    }
    // Skip slots whose half-hour has already ended (a slot in
    // progress is still usable for the remainder it covers).
    uint16_t firstIdx = 0;
    while (firstIdx < count &&
           slots[firstIdx].epochStart + 1800 <= nowEpoch) {
        firstIdx++;
    }
    if (firstIdx + slotCount > count) {
        if (outAvgPence) *outAvgPence = NAN;
        return nullptr;
    }
    // Sliding window — minimum sum over `slotCount` contiguous slots.
    float bestSum = 1e9f;
    uint16_t bestIdx = firstIdx;
    float sum = 0;
    for (uint16_t i = firstIdx; i < firstIdx + slotCount; i++) {
        sum += slots[i].pence;
    }
    bestSum = sum;
    for (uint16_t i = firstIdx + slotCount; i < count; i++) {
        sum += slots[i].pence - slots[i - slotCount].pence;
        // Skip blocks that span a gap in the cache.
        if (slots[i].epochStart - slots[i - slotCount].epochStart
            != (uint32_t)slotCount * 1800) {
            continue;
        }
        if (sum < bestSum) {
            bestSum = sum;
            bestIdx = i - slotCount + 1;
        }
    }
    if (outAvgPence) *outAvgPence = bestSum / slotCount;
    return &slots[bestIdx];
}

// Force-refresh on the next tick (used by /api/octopus/agile/refresh
// for diagnostics).
void requestRefresh();

}  // namespace octopus_agile

#endif  // OCTOPUS_AGILE_H
