#ifndef ROUTES_ENERGY_MONTHLY_H
#define ROUTES_ENERGY_MONTHLY_H

#include <WebServer.h>

namespace routes::energy_monthly {

// Registers GET /api/energy/monthly — month-to-date + last-month totals
// derived by scanning the 30-day daily-energy ring and multiplying kWh
// by the configured tariff. Zero new sampling; pure derivation on
// existing state. Feeds the dashboard's bill-so-far tile.
void registerRoutes(WebServer &server);

}   // namespace routes::energy_monthly

#endif   // ROUTES_ENERGY_MONTHLY_H
