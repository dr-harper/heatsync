#ifndef HEATSYNC_WEB_ROUTES_HEATING_H
#define HEATSYNC_WEB_ROUTES_HEATING_H

#include <WebServer.h>

// /heating route group — per-hero detail page + its sibling JS asset.
//
// Extracted from web_server.cpp as part of Phase C.1 (2026-05-29).
// The page-specific API handlers (/api/control/heating-target,
// /api/control/heating-boost, /api/control/heating-curve,
// /api/schedule/heating) stay in web_server.cpp for now — they're
// shared with the dashboard's strip and the schedule index page.

namespace routes::heating {

void registerRoutes(WebServer &server);

}   // namespace routes::heating

#endif   // HEATSYNC_WEB_ROUTES_HEATING_H
