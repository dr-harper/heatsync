#ifndef HEATSYNC_WEB_ROUTES_SNIFFER_H
#define HEATSYNC_WEB_ROUTES_SNIFFER_H

#include <WebServer.h>

namespace routes::sniffer {

void registerRoutes(WebServer &server);

}   // namespace routes::sniffer

#endif   // HEATSYNC_WEB_ROUTES_SNIFFER_H
