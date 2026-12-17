#ifndef ROUTES_BUS_PROBE_H
#define ROUTES_BUS_PROBE_H

#include <WebServer.h>

namespace routes::bus_probe {

// Registers GET /api/bus/probe — direct register read/write against
// F1/F2 (with optional confirm-by-echo) and listen-only lookup
// against F3/F4. The endpoint is documented in ADR-006
// (bus-register-writability).
void registerRoutes(WebServer &server);

}   // namespace routes::bus_probe

#endif   // ROUTES_BUS_PROBE_H
