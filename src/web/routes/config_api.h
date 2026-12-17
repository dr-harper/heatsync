#ifndef HEATSYNC_WEB_ROUTES_CONFIG_API_H
#define HEATSYNC_WEB_ROUTES_CONFIG_API_H

#include <WebServer.h>

namespace routes::config_api {

void registerRoutes(WebServer &server);

}   // namespace routes::config_api

#endif   // HEATSYNC_WEB_ROUTES_CONFIG_API_H
