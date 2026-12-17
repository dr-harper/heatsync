#ifndef ROUTES_COP_H
#define ROUTES_COP_H

#include <WebServer.h>

namespace routes::cop {

// Registers GET /api/cop — instantaneous + rolling-window mean COP
// (Coefficient of Performance) derived from the PSRAM telemetry ring.
// Consumed by the dashboard performance panel and the /trends page.
void registerRoutes(WebServer &server);

}   // namespace routes::cop

#endif   // ROUTES_COP_H
