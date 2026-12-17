#ifndef HEATSYNC_WEB_ROUTES_CONFIG_HOME_ASSISTANT_H
#define HEATSYNC_WEB_ROUTES_CONFIG_HOME_ASSISTANT_H

#include <WebServer.h>

namespace routes::config_home_assistant {

void registerRoutes(WebServer &server);

}   // namespace routes::config_home_assistant

#endif   // HEATSYNC_WEB_ROUTES_CONFIG_HOME_ASSISTANT_H
