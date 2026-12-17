#ifndef ROUTES_HEATING_CURVE_H
#define ROUTES_HEATING_CURVE_H

#include <WebServer.h>

namespace routes::heating_curve {

// Registers POST /api/control/heating-curve — writes the four active
// heating-curve bounds (FSV2011/2012 ambient + FSV2021/2022 or
// FSV2031/2032 flow depending on FSV2041). See ADR-006 (writability)
// and ADR-007 (F3/F4 master-role roadmap) for the bus-side caveats.
void registerRoutes(WebServer &server);

}   // namespace routes::heating_curve

#endif   // ROUTES_HEATING_CURVE_H
