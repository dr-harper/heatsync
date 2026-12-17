#ifndef HEATSYNC_WEB_ROUTES_WIZARD_H
#define HEATSYNC_WEB_ROUTES_WIZARD_H

#include <WebServer.h>

// /wizard route group — first-run onboarding flow + its JS asset.
// Phase C.1 (2026-05-29). The /api/wizard/* API handlers stay in
// web_server.cpp (they touch a lot of subsystem state).

namespace routes::wizard {

void registerRoutes(WebServer &server);

}   // namespace routes::wizard

#endif   // HEATSYNC_WEB_ROUTES_WIZARD_H
