#ifndef SECURITY_TLS_MEM_H
#define SECURITY_TLS_MEM_H

// PSRAM-backed mbedtls heap — routes large TLS allocations (record
// buffers, cert chain parsing) to PSRAM via a custom calloc/free
// pair installed at boot. Retires the 35 KB largest-contiguous-block
// gate that every HTTPS caller currently has to skip.
//
// Rationale + measurements: workflow output wpy1glghv from 2026-07-04
// + docs/architecture/ADR-011 status block (heap posture wall).
// Setter mbedtls_platform_set_calloc_free() is confirmed exported by
// stock libmbedcrypto.a in Arduino-ESP32 3.3.9 (verified via
// xtensa-esp32s3-elf-nm on the shipped .a file).
//
// Blind spot to be careful about: AES-DMA into PSRAM was the
// Crash-A-class corruption path bisected in ADR-008 phase 3b. To
// avoid: keep the threshold high enough that AES contexts (small,
// hot, ~1-2 KB) always land in internal RAM. The 4 KB threshold
// here keeps every AES/bignum/scratch alloc internal; only the
// two ~16 KB TLS record buffers + cert chain (multi-KB) go to
// PSRAM.

#include <stdint.h>
#include <stddef.h>

namespace security::tls_mem {

// Allocations >= this size go to PSRAM. Below this stays in
// internal SRAM. 4 KB is aggressive enough to catch cert-chain
// structures but leaves AES contexts + bignum scratch internal.
constexpr size_t PSRAM_THRESHOLD_BYTES = 4096;

// Install the calloc/free hook. Idempotent — safe to call more
// than once (only the last install wins).
//
// Must run BEFORE any WiFi / HTTPS activity. Call from the top
// of setup() in the sketch.
//
// Returns 0 on success, non-zero if PSRAM is absent OR the setter
// itself failed. On failure the default mbedtls allocator stays
// in place — no fatal error.
int install();

// One-line revert: restore mbedtls's default allocator. Used if
// the hook triggers a crash class we don't want in production;
// paired with the coredump auto-fetch tooling for the soak.
void uninstall();

// Runtime stats — used by /api/diagnose to prove the hook is
// actually seeing traffic + how much PSRAM it consumes at peak.
struct Stats {
    uint32_t total_calls;         // every calloc call routed through us
    uint32_t psram_calls;         // subset that landed in PSRAM
    uint32_t internal_calls;      // fell under threshold OR PSRAM full
    uint32_t currently_live_psram;   // running total: alloc − free (bytes in flight)
    uint32_t peak_live_psram;     // largest amount of PSRAM in flight at once
    uint32_t total_bytes_psram;   // cumulative bytes routed to PSRAM
    uint32_t largest_single_psram_alloc;
    bool     installed;           // was install() successful?
};

Stats snapshot();

}   // namespace security::tls_mem

#endif   // SECURITY_TLS_MEM_H
