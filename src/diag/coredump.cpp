#include "src/diag/coredump.h"
#include "src/hw/event_log.h"

#include <esp_core_dump.h>
#include <esp_partition.h>

namespace {

const esp_partition_t *coredumpPartition() {
    static const esp_partition_t *cached = nullptr;
    if (cached) return cached;
    cached = esp_partition_find_first(
        ESP_PARTITION_TYPE_DATA,
        ESP_PARTITION_SUBTYPE_DATA_COREDUMP,
        nullptr);
    return cached;
}

// Cache the result of esp_core_dump_image_check() so the boot-time
// "is there a dump?" probe + the web request don't double-CRC the
// whole partition. The check walks the ELF and verifies CRC32 —
// cheap but not free, and the result doesn't change at runtime
// unless we explicitly erase.
struct DumpInfoCache {
    bool     valid;       // a CRC-checked dump exists
    size_t   addr;        // flash offset
    size_t   size;        // bytes
    bool     probed;
};
DumpInfoCache s_cache = {false, 0, 0, false};

void probeDump() {
    s_cache.probed = true;
    s_cache.valid  = false;
    s_cache.addr   = 0;
    s_cache.size   = 0;

    if (!coredumpPartition()) return;

    esp_err_t err = esp_core_dump_image_check();
    if (err != ESP_OK) return;

    size_t addr = 0, size = 0;
    err = esp_core_dump_image_get(&addr, &size);
    if (err != ESP_OK) return;
    if (size == 0) return;

    s_cache.valid = true;
    s_cache.addr  = addr;
    s_cache.size  = size;
}

}   // namespace

bool coredumpHasDump() {
    if (!s_cache.probed) probeDump();
    return s_cache.valid;
}

uint32_t coredumpDumpSize() {
    if (!s_cache.probed) probeDump();
    return s_cache.valid ? (uint32_t)s_cache.size : 0;
}

size_t coredumpRead(uint8_t *buf, size_t bufSize) {
    if (!buf || bufSize == 0) return 0;
    if (!coredumpHasDump()) return 0;
    if (bufSize < s_cache.size) return 0;

    // Read directly from the partition. esp_core_dump_image_get gives
    // us a flash address; esp_partition_read translates partition-
    // relative offsets, so we compute the offset within the partition
    // by subtracting the partition's base address.
    const esp_partition_t *p = coredumpPartition();
    if (!p) return 0;
    if (s_cache.addr < p->address) return 0;
    const size_t partOffset = s_cache.addr - p->address;

    esp_err_t err = esp_partition_read(p, partOffset, buf, s_cache.size);
    if (err != ESP_OK) {
        EVT_E("coredump · read err=%d offset=%u size=%u",
              (int)err, (unsigned)partOffset, (unsigned)s_cache.size);
        return 0;
    }
    return s_cache.size;
}

size_t coredumpReadChunk(uint8_t *buf, size_t offset, size_t len) {
    if (!buf || len == 0) return 0;
    if (!coredumpHasDump()) return 0;
    if (offset >= s_cache.size) return 0;

    const esp_partition_t *p = coredumpPartition();
    if (!p) return 0;
    if (s_cache.addr < p->address) return 0;

    // Clip the request to what's actually in the dump.
    const size_t available = s_cache.size - offset;
    const size_t take      = (len < available) ? len : available;

    const size_t partOffset = (s_cache.addr - p->address) + offset;
    esp_err_t err = esp_partition_read(p, partOffset, buf, take);
    if (err != ESP_OK) {
        EVT_E("coredump · chunk read err=%d offset=%u len=%u",
              (int)err, (unsigned)partOffset, (unsigned)take);
        return 0;
    }
    return take;
}

bool coredumpErase() {
    if (!coredumpPartition()) return false;
    esp_err_t err = esp_core_dump_image_erase();
    if (err == ESP_OK) {
        // Invalidate cache so the next has-dump probe sees the
        // erased state. Without this, /api/coredump would still
        // claim a dump exists until reboot.
        s_cache.valid  = false;
        s_cache.size   = 0;
        s_cache.addr   = 0;
        s_cache.probed = true;   // we know the state now: empty
        EVT_I("coredump · erased");
        return true;
    }
    EVT_E("coredump · erase err=%d", (int)err);
    return false;
}

void coredumpLogPresenceAtBoot() {
    if (!coredumpPartition()) {
        // Partition layout from before the 2026-06-05 update —
        // operator on an OTA'd device, no dump capability. Log at
        // INFO so it's visible if someone goes looking.
        EVT_I("coredump · no partition (USB reflash to enable)");
        return;
    }
    if (coredumpHasDump()) {
        EVT_W("coredump · present (%u bytes) — fetch from "
              "/api/coredump before next crash overwrites",
              (unsigned)coredumpDumpSize());
    }
    // No dump + partition exists = healthy normal state; quiet.
}
