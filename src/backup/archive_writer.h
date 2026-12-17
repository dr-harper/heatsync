#ifndef BACKUP_ARCHIVE_WRITER_H
#define BACKUP_ARCHIVE_WRITER_H

// Assembles a full HeatSync archive (envelope + JSONL records)
// into a PSRAM buffer. One consumer today:
//   • src/web/routes/export.cpp — GET /api/export/session streams
//     the buffer straight to an HTTP response.
//
// Wire format matches shared/schemas/*.json 1:1. HMAC signed with
// the device identity key from src/security/device_identity.h.
//
// PSRAM is required — the archive buffer is up to 4 MB; internal
// RAM won't fit it. Callers should check the return value and
// treat failures as "export unavailable" (log + skip).

#include <stdint.h>
#include <stddef.h>

namespace backup {

// Result codes from buildArchive(). Kept small so callers can
// switch on them cleanly.
enum ArchiveResult : uint8_t {
    ARCHIVE_OK = 0,
    ARCHIVE_NO_PSRAM,           // heap_caps_malloc failed
    ARCHIVE_CLOCK_NOT_SYNCED,   // time(nullptr) too small
    ARCHIVE_HMAC_FAILED,        // signHex returned false
    ARCHIVE_ENCODE_FAILED,      // envelope encoding overran its buffer
};

// Filled by buildArchive(). Owns the underlying PSRAM allocation;
// caller must call freeArchive() when done.
struct ArchiveBuf {
    char *jsonl;              // Full body: envelope + '\n' + records.
    size_t len;               // Length of jsonl in bytes (no trailing NUL).
    void *raw_alloc;          // Backing heap_caps allocation to free.
    size_t record_count;      // Number of record lines (samples + events).
    uint32_t window_start;    // Envelope's window_start (Unix seconds).
    uint32_t window_end;      // Envelope's window_end (Unix seconds).
};

// Build an archive of everything currently in the PSRAM telemetry
// rings + state_timeline ring. Returns ARCHIVE_OK on success and
// fills `out` with an owned buffer.
//
// On non-OK return, `out` is untouched — no free needed.
ArchiveResult buildArchive(ArchiveBuf *out);

// Release the buffer built by buildArchive(). Safe to call on a
// zeroed struct (no-op if raw_alloc is nullptr).
void freeArchive(ArchiveBuf *buf);

}   // namespace backup

#endif   // BACKUP_ARCHIVE_WRITER_H
