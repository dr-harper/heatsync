#ifndef HEATSYNC_WEB_ROUTES_DASHBOARD_H
#define HEATSYNC_WEB_ROUTES_DASHBOARD_H

#include <WebServer.h>

// /dashboard route group — DASHBOARD_HTML literal + /dashboard.js asset.
//
// The "/" route stays mounted in web_server.cpp because its handler
// (handleDashboard) has redirect-to-wizard logic that touches cfgPtr,
// and we don't want to leak that global out of web_server.cpp just
// for this move. registerRoutes() here only owns the JS asset; the
// HTML literal lives here so the captive-portal can find it via the
// existing `extern const char DASHBOARD_HTML[] PROGMEM;` declaration.

namespace routes::dashboard {

void registerRoutes(WebServer &server);

}   // namespace routes::dashboard

#endif   // HEATSYNC_WEB_ROUTES_DASHBOARD_H
