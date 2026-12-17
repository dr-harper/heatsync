#include "src/web/routes/export.h"

#include "src/web/web_helpers.h"
#include "src/backup/archive_writer.h"

namespace routes::export_ {

// GET /api/export/session
//
// HMAC-signed JSONL archive of everything currently in the on-device
// PSRAM rings. Body construction lives in src/backup/archive_writer.cpp
// so /api/backup/push shares the same code path.
//
// Response is `application/x-ndjson`. Consumers stream the response,
// parse the first line as envelope, then verify HMAC over the rest.
static void handleExport() {
    if (!requireAuth()) return;

    backup::ArchiveBuf buf;
    backup::ArchiveResult rc = backup::buildArchive(&buf);
    if (rc == backup::ARCHIVE_NO_PSRAM) {
        server.send(503, "application/json",
                    "{\"error\":\"no PSRAM available for archive buffer\"}");
        return;
    }
    if (rc == backup::ARCHIVE_CLOCK_NOT_SYNCED) {
        server.send(503, "application/json",
                    "{\"error\":\"clock not synced; export deferred until NTP\"}");
        return;
    }
    if (rc == backup::ARCHIVE_HMAC_FAILED) {
        server.send(500, "application/json",
                    "{\"error\":\"HMAC signing failed\"}");
        return;
    }
    if (rc == backup::ARCHIVE_ENCODE_FAILED) {
        server.send(500, "application/json",
                    "{\"error\":\"envelope encode failed\"}");
        return;
    }

    server.sendHeader("Cache-Control", "no-store");
    server.setContentLength(CONTENT_LENGTH_UNKNOWN);
    server.send(200, "application/x-ndjson", "");
    // Stream in 8 KB chunks so a 4 MB body doesn't monopolise a
    // single sendContent call.
    constexpr size_t CHUNK = 8192;
    for (size_t off = 0; off < buf.len; off += CHUNK) {
        size_t n = buf.len - off > CHUNK ? CHUNK : buf.len - off;
        server.sendContent(buf.jsonl + off, n);
    }
    backup::freeArchive(&buf);
}

void registerRoutes(WebServer &server) {
    server.on("/api/export/session", HTTP_GET, handleExport);
}

}   // namespace routes::export_
