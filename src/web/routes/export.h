#ifndef ROUTES_EXPORT_H
#define ROUTES_EXPORT_H

#include <WebServer.h>

namespace routes::export_ {

// Registers GET /api/export/session — HMAC-signed gzip-friendly
// JSONL archive of everything currently in the PSRAM telemetry
// rings + state_timeline ring. First line is the envelope
// (see ../../shared/schemas/archive-envelope-v1.json); subsequent
// lines are samples + events. Consumers verify the envelope's
// HMAC against the concatenated body before persisting.
//
// Purely local — no cloud dependency. Pipe the response into
// whatever storage you like (HA, a cron job, local disk).
void registerRoutes(WebServer &server);

}   // namespace routes::export_

#endif   // ROUTES_EXPORT_H
