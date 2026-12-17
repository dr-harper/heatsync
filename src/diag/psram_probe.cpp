#include "psram_probe.h"
#include <Arduino.h>
#include <esp_heap_caps.h>
#include <esp_cache.h>

namespace psramProbe {

namespace {

constexpr size_t PROBE_SIZE  = 128 * 1024;       // 128 KB (small, fits cache)
constexpr size_t CHUNK_BYTES = 128 * 1024;       // verify entire buffer per tick
constexpr uint32_t TICK_MS   = 1000;             // ≤ once per second

volatile uint8_t *buf = nullptr;
size_t    cursor = 0;
uint32_t  lastTickMs = 0;
uint32_t  fullSweeps = 0;
uint32_t  mismatchesTotal = 0;

// LCG-derived deterministic byte per offset. Distinct enough across
// nearby offsets that a single bit-flip is visible (no compressible runs).
inline uint8_t expectedAt(size_t i) {
    uint32_t x = (uint32_t)i * 1664525u + 1013904223u;
    return (uint8_t)(x >> 16);
}

} // namespace

void setup() {
    // 64-byte aligned so esp_cache_msync accepts the range cleanly.
    buf = (volatile uint8_t *)heap_caps_aligned_alloc(64, PROBE_SIZE, MALLOC_CAP_SPIRAM);
    if (!buf) {
        Serial.printf("[psram-probe] FAILED to allocate %u KB in PSRAM (heap_caps_malloc returned null)\n",
                      (unsigned)(PROBE_SIZE / 1024));
        return;
    }
    Serial.printf("[psram-probe] allocated %u KB at %p — filling pattern...\n",
                  (unsigned)(PROBE_SIZE / 1024), buf);
    uint32_t t0 = millis();
    // Fast test: write 0xAA to 128 KB (≥ cache size so evictions happen),
    // then read back at the first byte. If we get 0xea (= 0xAA | 0x40),
    // bit-6 set on writeback to PSRAM. If 0xAA, clean.
    for (size_t i = 0; i < PROBE_SIZE; i++) buf[i] = 0xAA;
    bool ok = (buf[0] == 0xAA) && (buf[PROBE_SIZE/2] == 0xAA);
    Serial.printf("[psram-probe] 0xAA: [0]=0x%02x [mid]=0x%02x [last]=0x%02x → %s\n",
                  buf[0], buf[PROBE_SIZE/2], buf[PROBE_SIZE-1],
                  ok ? "CLEAN" : "CORRUPT (bit-6 set on writeback)");
    // Now fill with the LCG pattern for the sweep.
    for (size_t i = 0; i < PROBE_SIZE; i++) buf[i] = expectedAt(i);
    // Force a cache writeback (C2M) so the LCG pattern lands in PSRAM
    // before we leave setup. Test whether tick() seeing "got=0xAA" is
    // a missing-writeback issue vs an actual data-line PSRAM bug.
    esp_err_t syncErr = esp_cache_msync((void *)buf, PROBE_SIZE,
                    ESP_CACHE_MSYNC_FLAG_DIR_C2M | ESP_CACHE_MSYNC_FLAG_TYPE_DATA);
    Serial.printf("[psram-probe] fill complete in %u ms (C2M sync rc=%d) — sweep starting\n",
                  (unsigned)(millis() - t0), (int)syncErr);
    cursor = 0;
    lastTickMs = 0;
}

void tick(uint32_t now_ms) {
    if (!buf) return;
    if (lastTickMs != 0 && now_ms - lastTickMs < TICK_MS) return;
    lastTickMs = now_ms;

    const size_t end = (cursor + CHUNK_BYTES > PROBE_SIZE) ? PROBE_SIZE : (cursor + CHUNK_BYTES);

    // Invalidate the cache lines for this window before reading so we
    // re-fetch from PSRAM. If cache had stale data, this catches it.
    esp_cache_msync((void *)(buf + cursor), end - cursor,
                    ESP_CACHE_MSYNC_FLAG_DIR_M2C | ESP_CACHE_MSYNC_FLAG_TYPE_DATA);

    uint32_t mismatches = 0;
    size_t   firstBadIdx = 0;
    uint8_t  firstBadGot = 0, firstBadExpected = 0;
    for (size_t i = cursor; i < end; i++) {
        const uint8_t got  = buf[i];
        const uint8_t want = expectedAt(i);
        if (got != want) {
            if (mismatches == 0) {
                firstBadIdx       = i;
                firstBadGot       = got;
                firstBadExpected  = want;
            }
            mismatches++;
            buf[i] = want;   // repair so we don't re-report the same byte every sweep
        }
    }

    if (mismatches > 0) {
        mismatchesTotal += mismatches;
        Serial.printf("[psram-probe] !!! %u byte mismatches in window [+%u, +%u): "
                      "first @ +%u (PSRAM addr %p) expected=0x%02x got=0x%02x; "
                      "running total since boot=%u\n",
                      (unsigned)mismatches, (unsigned)cursor, (unsigned)end,
                      (unsigned)firstBadIdx, (void*)(buf + firstBadIdx),
                      firstBadExpected, firstBadGot,
                      (unsigned)mismatchesTotal);
    }

    cursor = end;
    if (cursor >= PROBE_SIZE) {
        cursor = 0;
        fullSweeps++;
        // Report every 10 sweeps (~160 s) — quiet on success, noisy on failure.
        if (fullSweeps % 10 == 0) {
            Serial.printf("[psram-probe] OK · sweeps=%u  mismatches_total=%u  uptime=%lus\n",
                          (unsigned)fullSweeps, (unsigned)mismatchesTotal,
                          (unsigned long)(now_ms / 1000));
        }
    }
}

} // namespace psramProbe
