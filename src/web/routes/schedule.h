#ifndef HEATSYNC_WEB_ROUTES_SCHEDULE_H
#define HEATSYNC_WEB_ROUTES_SCHEDULE_H

#include <WebServer.h>

// /schedule route group — weekly heating schedule editor + its JS asset.
//
// Phase C.1 (2026-05-29). The /api/schedule/* handlers stay in
// web_server.cpp (shared with /heating's inline editor card).

namespace routes::schedule {

void registerRoutes(WebServer &server);

}   // namespace routes::schedule

#endif   // HEATSYNC_WEB_ROUTES_SCHEDULE_H
