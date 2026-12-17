#ifndef HEATSYNC_WEB_ROUTES_CONFIG_DATA_SOURCES_H
#define HEATSYNC_WEB_ROUTES_CONFIG_DATA_SOURCES_H

#include <WebServer.h>

namespace routes::config_data_sources {

void registerRoutes(WebServer &server);

}   // namespace routes::config_data_sources

#endif   // HEATSYNC_WEB_ROUTES_CONFIG_DATA_SOURCES_H
