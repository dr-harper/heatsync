#include "src/security/tls_mem.h"

#include <string.h>
#include <esp_heap_caps.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <mbedtls/platform.h>

#include "src/hw/event_log.h"

namespace security::tls_mem {

// State: shared across all mbedtls threads. Protected by
// a spinlock-equivalent (portMUX) since the stats increments are
// hot paths — a mutex would be too much overhead for a per-alloc
// counter.
static portMUX_TYPE g_lock = portMUX_INITIALIZER_UNLOCKED;
static Stats g_stats = {};

// mbedtls's canonical default allocator, kept so uninstall() can
// restore it. Signatures per mbedtls/platform.h.
static void *(*g_orig_calloc)(size_t, size_t) = nullptr;
static void  (*g_orig_free)(void *)           = nullptr;

// Header attached to every block we allocate so free() can identify
// PSRAM vs internal blocks and update live-bytes stats. Adds 8 bytes
// per allocation; negligible against multi-KB TLS structures. The
// magic value guards against a caller freeing pointers we didn't
// allocate — if the magic mismatches we forward straight to
// heap_caps_free without touching stats.
struct BlockHeader {
    uint32_t magic;         // 0x484d5453 = "HMTS" — HeatSync mbedTLS
    uint32_t size;          // Payload bytes (excluding this header).
};

static constexpr uint32_t MAGIC = 0x484d5453;
static constexpr size_t HEADER_SIZE = sizeof(BlockHeader);
static_assert(HEADER_SIZE == 8, "BlockHeader must be 8 bytes for align");

static void *tls_calloc(size_t nmemb, size_t size) {
    size_t total = nmemb * size;
    if (total == 0) return nullptr;

    // Overflow check — nmemb * size can wrap.
    if (nmemb != 0 && total / nmemb != size) return nullptr;

    // Route large allocs to PSRAM, small ones to internal SRAM.
    // Threshold keeps AES contexts + bignum scratch internal, so
    // AES-DMA over PSRAM (ADR-008 Crash-A) can't be triggered.
    uint32_t caps;
    bool goPsram = (total >= PSRAM_THRESHOLD_BYTES);
    if (goPsram) {
        caps = MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT;
    } else {
        caps = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;
    }

    // heap_caps_calloc zeros the payload, matching the calloc(3)
    // contract mbedtls relies on. We only need to zero our own
    // header explicitly since heap_caps_calloc already zeroed the
    // whole block; the header is a fixed shape we overwrite.
    uint8_t *raw = (uint8_t *)heap_caps_calloc(1, HEADER_SIZE + total, caps);
    if (!raw && goPsram) {
        // PSRAM alloc failed — fall back to internal so mbedtls
        // doesn't get a null. If internal also fails we return
        // null; caller handles.
        raw = (uint8_t *)heap_caps_calloc(1, HEADER_SIZE + total,
                                          MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
        goPsram = false;
    }
    if (!raw) {
        // Both regions full — return null. mbedtls handles this by
        // returning MBEDTLS_ERR_*_ALLOC_FAILED; the caller's usual
        // net_resource retry path picks it up.
        portENTER_CRITICAL(&g_lock);
        g_stats.total_calls++;
        portEXIT_CRITICAL(&g_lock);
        return nullptr;
    }
    BlockHeader *hdr = (BlockHeader *)raw;
    hdr->magic = MAGIC;
    hdr->size = (uint32_t)total;

    portENTER_CRITICAL(&g_lock);
    g_stats.total_calls++;
    if (goPsram) {
        g_stats.psram_calls++;
        g_stats.total_bytes_psram += total;
        g_stats.currently_live_psram += total;
        if (g_stats.currently_live_psram > g_stats.peak_live_psram) {
            g_stats.peak_live_psram = g_stats.currently_live_psram;
        }
        if (total > g_stats.largest_single_psram_alloc) {
            g_stats.largest_single_psram_alloc = total;
        }
    } else {
        g_stats.internal_calls++;
    }
    portEXIT_CRITICAL(&g_lock);

    return raw + HEADER_SIZE;
}

static void tls_free(void *ptr) {
    if (!ptr) return;
    uint8_t *raw = (uint8_t *)ptr - HEADER_SIZE;
    BlockHeader *hdr = (BlockHeader *)raw;
    if (hdr->magic == MAGIC) {
        // Ours — update live-bytes counter if it was a PSRAM alloc.
        uint32_t caps = heap_caps_get_allocated_size(raw);
        (void)caps;   // only used for accounting; unused today.
        // We can't reliably tell PSRAM-vs-internal from the payload
        // pointer alone. But we tracked `currently_live_psram` on
        // alloc; subtract on free ONLY if the raw pointer is in
        // PSRAM (heap_caps_get_allocated_size doesn't give us
        // region; heap_caps_check_ptr does).
        bool inPsram = heap_caps_check_integrity_addr((intptr_t)raw, false)
                       && ((uintptr_t)raw >= 0x3f800000
                           && (uintptr_t)raw < 0x40000000);
        // ESP32-S3 PSRAM lives in the 0x3f800000-0x3fbfffff virtual
        // range depending on cache config. The safer path is to
        // check via heap_caps_get_allocated_size against the SPIRAM
        // region — but that call may be unreliable across regions.
        // Approximation is fine for a diagnostic counter.
        portENTER_CRITICAL(&g_lock);
        if (inPsram && hdr->size <= g_stats.currently_live_psram) {
            g_stats.currently_live_psram -= hdr->size;
        }
        portEXIT_CRITICAL(&g_lock);
        // Poison the magic before freeing so a use-after-free ends
        // up in the "not ours" path on the next free.
        hdr->magic = 0xdeadbeef;
        heap_caps_free(raw);
        return;
    }
    // Not ours — probably a legacy pointer allocated before install()
    // ran, or from some other subsystem passing through by mistake.
    // heap_caps_free auto-detects region, so this is safe.
    heap_caps_free(ptr);
}

int install() {
    if (heap_caps_get_free_size(MALLOC_CAP_SPIRAM) < 128 * 1024) {
        EVT_W("tls_mem · PSRAM absent or nearly full; hook NOT installed");
        return -1;
    }
    // Snapshot the current mbedtls defaults so uninstall() can undo.
    // Only done once — a second install() picks up whatever's live
    // as the "original" which is wrong on repeat calls.
    if (g_orig_calloc == nullptr) {
        g_orig_calloc = calloc;    // libc default
        g_orig_free   = free;
    }
    int rc = mbedtls_platform_set_calloc_free(tls_calloc, tls_free);
    if (rc == 0) {
        g_stats.installed = true;
        EVT_I("tls_mem · installed PSRAM hook for allocs >= %u bytes",
              (unsigned)PSRAM_THRESHOLD_BYTES);
    } else {
        EVT_E("tls_mem · install failed rc=%d", rc);
    }
    return rc;
}

void uninstall() {
    if (!g_stats.installed) return;
    if (g_orig_calloc && g_orig_free) {
        mbedtls_platform_set_calloc_free(g_orig_calloc, g_orig_free);
    }
    g_stats.installed = false;
    EVT_W("tls_mem · hook uninstalled — mbedtls back to internal-only");
}

Stats snapshot() {
    Stats copy;
    portENTER_CRITICAL(&g_lock);
    copy = g_stats;
    portEXIT_CRITICAL(&g_lock);
    return copy;
}

}   // namespace security::tls_mem
