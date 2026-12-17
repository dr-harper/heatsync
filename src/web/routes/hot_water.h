#ifndef HEATSYNC_WEB_ROUTES_HOT_WATER_H
#define HEATSYNC_WEB_ROUTES_HOT_WATER_H

#include <WebServer.h>

// /hot-water route group — DHW detail page + its sibling JS asset.
//
// Extracted from web_server.cpp as part of the Phase C.1 architecture
// pass (2026-05-29). Each page group owns the HTML literal, the
// PAGE_JS literal, and the routes that serve them. Page-specific API
// handlers (e.g. /api/dhw-schedule/status) stay in web_server.cpp
// for now — they're shared with the dashboard's strip and the cost
// page's deeplinks, so the right home for them is its own commit.

namespace routes::hot_water {

void registerRoutes(WebServer &server);

}   // namespace routes::hot_water

#endif   // HEATSYNC_WEB_ROUTES_HOT_WATER_H
