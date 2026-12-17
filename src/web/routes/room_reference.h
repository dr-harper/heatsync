#ifndef ROUTES_ROOM_REFERENCE_H
#define ROUTES_ROOM_REFERENCE_H

#include <WebServer.h>

namespace routes::room_reference {

// GET  /api/virtual-setpoint/status    — state, offset and temperatures
// POST /api/virtual-setpoint/reference — a reference reading, ?value=<°C>
void registerRoutes(WebServer &server);

}   // namespace routes::room_reference

#endif   // ROUTES_ROOM_REFERENCE_H
