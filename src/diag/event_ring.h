#pragma once
// PSRAM-backed event log — captures ALL EVT_* calls (including INFO,
// not just WARN/ERROR) into a multi-thousand-record ring so the last
// few hours of dashboard activity is available for debug.
//
// Volatile by design: PSRAM only. The smaller NVS event ring in
// hw/event_log.{h,cpp} still mirrors WARN/ERROR for cross-boot
// survival per project_wifi_recovery_misdiagnosed.md.
//
// Sizing: 8192 records × 144 bytes = 1.13 MB. At HeatSync's typical
// event rate (1-5/min steady, bursts during boot/reconfig) that's
// ~24-72 hours of history.

#include <stdint.h>
#include <stddef.h>

namespace eventRing {

// Compact event record. 144 bytes — 16-byte aligned for PSRAM
// cache friendliness; 120-byte message buffer matches the existing
// EvtEntry::msg sizing so we never truncate compared to NVS.
struct __attribute__((aligned(16))) Record {
    uint32_t  timestampMs;       // millis() at capture
    uint8_t   level;              // EvtLevel: 0=INFO 1=WARN 2=ERROR
    uint8_t   reserved[3];        // padding to 8
    char      msg[120];           // NUL-terminated
};

// Init the ring in PSRAM. Returns false if PSRAM alloc failed.
bool setup();

// Called from evtLog() in event_log.cpp. Safe to call before setup()
// (becomes a no-op) so the existing boot-time EVT_I calls don't
// crash.
void capture(uint8_t level, uint32_t tsMs, const char *msg);

// Snapshot the last N records, oldest first.
size_t snapshot(Record *out, size_t maxN);

size_t recordCount();
size_t bytesAllocated();

}  // namespace eventRing
