#ifndef BUS_SNIFFER_H
#define BUS_SNIFFER_H

#include <Arduino.h>
#include <cstdlib>
#include <esp_heap_caps.h>
#include <string>
#include <vector>

// Tracks every decoded NASA variable observed on the bus, indexed by
// (bus, source address, message number). Per-tuple state is:
//   • current value (last seen)
//   • previous value (one before)
//   • sample count
//   • change count (how many times the value moved)
//   • lastSeenMs / lastChangedMs
//
// Used by the /sniffer page to highlight values that just changed — handy
// for hunting an unknown register by twiddling the wired remote and
// watching which row lights up.
//
// Bounded: we cap the unique-tuple set at MAX_TUPLES; further unique pairs
// drop the oldest-touched entry. Memory ≈ 32 bytes × MAX_TUPLES (~6 KB).
//
// The `bus` discriminator was added 2026-05-30 when the second RS485
// transceiver was wired to F3/F4. F1/F2 frames (indoor↔outdoor on UART2)
// and F3/F4 frames (wired remote ↔ indoor on UART1) both flow into the
// same cache; the tag lets the UI surface "what's on each wire".
//
// THREAD/RE-ENTRANCY INVARIANT: sniffRecord() is only called from the
// main FreeRTOS task — by both `loopBus()` and `loopBusF3F4()` which
// run sequentially from `loop()`, never overlapping. The map mutation
// and the snapshot reader are therefore safe without locking. If the
// bridge module (ADR-007 Phase 3) ever moves bus RX onto a dedicated
// task, this assumption breaks — guard the map with a portMUX or
// queue records onto a thread-safe ring buffer instead.

enum class SnifferBus : uint8_t {
    F1F2 = 0,   // Indoor↔outdoor backbone (RS485 #1, UART2)
    F3F4 = 1,   // Wired-remote bus (RS485 #2, UART1) — listen-only for now
};

// SnifferEntry is now POD: char[12] holds "xx.xx.xx\0" with slack for
// any future widening (real NASA addresses cap at 8 chars + null). The
// old std::string field allocated ~48 B overhead from internal SRAM
// per entry — at 256 entries that's ~12 KB of pure waste, *and* every
// std::string copy during sniffSnapshot() built it landed in the
// multi-heap fallback path that the TWDT crashes trace back to
// (esp_psram_check_ptr_addr → multi_heap_internal_lock contention).
// Trading flexibility for PSRAM-eligibility is the right call here.
struct SnifferEntry {
    SnifferBus  bus;
    char        source[12];
    uint16_t    msgNo;
    float       value;
    float       prevValue;
    uint32_t    samples;
    uint32_t    changes;
    uint32_t    lastSeenMs;
    uint32_t    lastChangedMs;
};

// Pushes the underlying buffer of std::vector<SnifferEntry> into
// PSRAM via heap_caps_malloc. Bypasses the multi-heap fallback that
// spinlocks on TLSF when internal SRAM is exhausted (~26 KB free in
// steady state). sniffSnapshot can legitimately want up to 256 ×
// 36 B = 9 KB per request — landing that on the small internal pool
// is what the audit identified as the dominant TWDT trigger.
template <typename T>
struct PsramAllocator {
    using value_type = T;
    PsramAllocator() = default;
    template <typename U> PsramAllocator(const PsramAllocator<U>&) noexcept {}
    T* allocate(size_t n) {
        void *p = heap_caps_malloc(n * sizeof(T), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        // Exceptions are disabled in Arduino-ESP32 builds — bad_alloc
        // would compile but never throw. abort() matches what the
        // default new operator does on alloc failure and yields a
        // clean coredump pinned to this site rather than UB.
        if (!p) abort();
        return static_cast<T*>(p);
    }
    void deallocate(T *p, size_t) noexcept { heap_caps_free(p); }
};
template <typename T, typename U>
bool operator==(const PsramAllocator<T>&, const PsramAllocator<U>&) noexcept { return true; }
template <typename T, typename U>
bool operator!=(const PsramAllocator<T>&, const PsramAllocator<U>&) noexcept { return false; }

using SnifferSnapshot = std::vector<SnifferEntry, PsramAllocator<SnifferEntry>>;

void setupBusSniffer();

// Called from MessageTarget::set_custom_sensor — every decoded variable
// flows through this firehose. The bus tag carries through to the entry.
// Existing F1/F2 call sites can use the legacy overload (bus defaults to
// F1F2); the F3/F4 sniff target passes SnifferBus::F3F4 explicitly.
void sniffRecord(SnifferBus bus, const std::string &source, uint16_t msgNo, float value);
void sniffRecord(const std::string &source, uint16_t msgNo, float value);   // legacy → F1F2

SnifferSnapshot sniffSnapshot();   // copy of current state, buffer in PSRAM
uint32_t        sniffTotalSamples();
size_t          sniffTupleCount();

// True if msgNo is one our parser maps to a dedicated MessageTarget
// callback — used by the UI to grey out "boring" rows.
bool isWellKnownMessage(uint16_t msgNo);

#endif // BUS_SNIFFER_H
