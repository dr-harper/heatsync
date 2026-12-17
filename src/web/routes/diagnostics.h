#ifndef HEATSYNC_WEB_ROUTES_DIAGNOSTICS_H
#define HEATSYNC_WEB_ROUTES_DIAGNOSTICS_H

#include <WebServer.h>

// /diagnostics route group — full sensor dump page + its JS asset.
// Phase C.1 (2026-05-29).

namespace routes::diagnostics {

void registerRoutes(WebServer &server);

}   // namespace routes::diagnostics

#endif   // HEATSYNC_WEB_ROUTES_DIAGNOSTICS_H
