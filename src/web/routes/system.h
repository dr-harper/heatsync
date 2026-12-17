#ifndef HEATSYNC_WEB_ROUTES_SYSTEM_H
#define HEATSYNC_WEB_ROUTES_SYSTEM_H

#include <WebServer.h>

// /config/device-info route group — owns SYSTEM_HTML + SYSTEM_PAGE_JS
// (legacy names — the page is mounted under /config/device-info after
// the v0.9.0 settings IA rename; the old "/system" URL is still a 302
// redirect mounted in web_server.cpp).
// Phase C.1 (2026-05-29).

namespace routes::system {

void registerRoutes(WebServer &server);

}   // namespace routes::system

#endif   // HEATSYNC_WEB_ROUTES_SYSTEM_H
