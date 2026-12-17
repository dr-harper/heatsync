#ifndef WEB_SERVER_H
#define WEB_SERVER_H

#include "config.h"
#include "src/ha/ha_bridge.h"

void setupWebServer(HvacConfig &cfg, HaBridge &haBridge);
void loopWebServer();

// Bearer-token validator — used by the SSE listener (port 81) which
// reads the Authorization header from its own WiFiServer socket
// rather than via the main WebServer's helper. Returns true iff the
// hashed token matches the configured one (constant-time compare).
bool validateBearerToken(const String &plainToken);

#endif // WEB_SERVER_H
