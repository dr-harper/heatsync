#ifndef CAPTIVE_PORTAL_H
#define CAPTIVE_PORTAL_H

#include <Arduino.h>
#include "src/ha/ha_bridge.h"

// Replaces the WiFiManager captive portal with our own integrated AP +
// DNS hijack flow. The portal page shows live bus health (so installers
// know F1/F2 wiring is right before WiFi setup is even attempted) on the
// same page as the SSID picker.
//
// Blocks until the user supplies WiFi credentials that successfully
// associate. The bus, button, and status LED stay live during the portal —
// `loopBus()` is called from the portal's inner loop and decoded packets
// reach the supplied HaBridge as normal.
namespace captive_portal {

void run(HaBridge &haBridge);   // blocking; returns once STA is connected
bool isActive();

} // namespace captive_portal

#endif // CAPTIVE_PORTAL_H
