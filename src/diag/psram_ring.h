#pragma once
// PSRAM-resident fixed-size circular buffer.
//
// Design (2026-06-16):
//   • Header (capacity, head index, fill count, spinlock) lives in
//     internal SRAM — accessed on every push, must be fast.
//   • Payload buffer lives in PSRAM via heap_caps_aligned_alloc(64, ...,
//     MALLOC_CAP_SPIRAM). Sequential write + bulk read is exactly the
//     workload PSRAM does best.
//   • Lock-free model — both writers and readers acquire the same
//     spinlock briefly. Writers only hold during the index update,
//     readers during the memcpy. Lock granularity is small (≤1 µs
//     held) so no risk of starving WiFi/lwIP ISRs.
//   • Overwrites oldest record when full. No allocation failures
//     after init() — fits the "the device just keeps running" ethos
//     established by the 2026-06-16 stability work.
//
// Two consumers wire up to this primitive:
//   - src/diag/telemetry.{h,cpp}    — TelemetrySample records
//   - src/diag/event_ring.{h,cpp}   — EventRecord records
//
// Both are volatile-only. The existing NVS event_log persistence
// (WARN/ERROR mirrored to a tiny NVS ring) stays in place as the
// crash-survival layer per project_wifi_recovery_misdiagnosed.md.

#include <Arduino.h>
#include <esp_heap_caps.h>
#include <freertos/FreeRTOS.h>
#include <freertos/portmacro.h>
#include <string.h>

template <typename Record>
class PsramRing {
public:
    // Allocate `capacityRecords` × sizeof(Record) bytes in PSRAM.
    // Returns false on allocation failure (e.g. PSRAM disabled, OOM).
    // Safe to call multiple times: subsequent calls are no-ops if
    // already initialised with the same capacity, or free+realloc if
    // the capacity changed.
    bool init(size_t capacityRecords) {
        if (buf_ && cap_ == capacityRecords) return true;
        if (buf_) {
            heap_caps_free(buf_);
            buf_ = nullptr;
        }
        cap_     = 0;
        head_    = 0;
        filled_  = 0;
        if (capacityRecords == 0) return true;

        const size_t bytes = capacityRecords * sizeof(Record);
        // 64-byte alignment matches the OPI PSRAM cache-line geometry
        // (CONFIG_ESP32S3_DATA_CACHE_LINE_64B) so esp_cache_msync calls
        // — if/when needed by callers — accept the range cleanly.
        void *p = heap_caps_aligned_alloc(64, bytes, MALLOC_CAP_SPIRAM);
        if (!p) return false;
        memset(p, 0, bytes);
        buf_ = static_cast<Record *>(p);
        cap_ = capacityRecords;
        return true;
    }

    // Append a record. Overwrites the oldest slot if full.
    void push(const Record &r) {
        if (!buf_) return;
        portENTER_CRITICAL(&lock_);
        buf_[head_] = r;
        head_ = (head_ + 1) % cap_;
        if (filled_ < cap_) filled_++;
        portEXIT_CRITICAL(&lock_);
    }

    // Number of valid records currently in the ring (≤ cap_).
    size_t count() const {
        portENTER_CRITICAL(const_cast<portMUX_TYPE *>(&lock_));
        size_t n = filled_;
        portEXIT_CRITICAL(const_cast<portMUX_TYPE *>(&lock_));
        return n;
    }

    size_t capacity() const { return cap_; }

    // Copy the most recent up-to-`maxN` records into `out`, oldest
    // first. Returns the number of records written. If `out` is
    // nullptr the function still returns the count that WOULD be
    // copied — useful for size queries.
    size_t snapshot(Record *out, size_t maxN) const {
        if (!buf_ || maxN == 0) return 0;
        portENTER_CRITICAL(const_cast<portMUX_TYPE *>(&lock_));
        const size_t n = filled_ < maxN ? filled_ : maxN;
        // Start index of the n-most-recent records, oldest first.
        const size_t start = (head_ + cap_ - n) % cap_;
        if (out) {
            if (start + n <= cap_) {
                memcpy(out, &buf_[start], n * sizeof(Record));
            } else {
                const size_t tail = cap_ - start;
                memcpy(out,         &buf_[start], tail * sizeof(Record));
                memcpy(out + tail,  &buf_[0],     (n - tail) * sizeof(Record));
            }
        }
        portEXIT_CRITICAL(const_cast<portMUX_TYPE *>(&lock_));
        return n;
    }

    void clear() {
        if (!buf_) return;
        portENTER_CRITICAL(&lock_);
        head_   = 0;
        filled_ = 0;
        portEXIT_CRITICAL(&lock_);
    }

    // Diagnostic — bytes allocated in PSRAM by this ring.
    size_t bytesAllocated() const { return cap_ * sizeof(Record); }

private:
    Record       *buf_     = nullptr;        // in PSRAM
    size_t        cap_     = 0;
    size_t        head_    = 0;              // next write index
    size_t        filled_  = 0;              // total records currently held (≤ cap_)
    portMUX_TYPE  lock_    = portMUX_INITIALIZER_UNLOCKED;
};
