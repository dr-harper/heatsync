#ifndef WIFI_SETUP_H
#define WIFI_SETUP_H

#include "src/ha/ha_bridge.h"

// Bring up WiFi. Tries saved STA credentials first; on failure (or when the
// NVS flag "forceAp" is set by a button long-press) drops into our custom
// captive portal which combines bus-health diagnostic and SSID picker on a
// single page. Blocks until STA is connected; then starts mDNS + NTP.
//
// The HaBridge reference is forwarded to the captive portal so its bus-health
// card can read live address state during onboarding.
void setupWiFi(HaBridge &haBridge);

// Triggers — typically called by the button handler.
void requestApMode();    // Set NVS flag + reboot
void factoryReset();     // Wipe app NVS + WiFi creds + reboot

// Periodic auto-roam check. Call from the main loop / loopWebServer.
// When the current RSSI drops below WIFI_ROAM_TRIGGER_RSSI and a
// matching-SSID AP at least WIFI_ROAM_BETTER_BY dB stronger is
// visible, disconnect + reconnect to the better one. Skipped if a
// user has locked a preferredBssid (their choice takes priority).
// Returns true if a roam was performed.
bool wifiRoamTick();

// Force-trigger the roam evaluation immediately, ignoring the cool-down
// timer. Used by the /api/wifi/roam endpoint for "Roam now" buttons.
// Returns true if a roam was performed.
bool wifiForceRoam();

// Liveness probe. Detects the "zombie WiFi" state where WiFi.status()
// reports CONNECTED but no L3/L4 traffic actually flows (observed on
// Vodafone Pro mesh at -84 dBm — TCP retransmits don't make it through
// but the chip still thinks WiFi is fine). Probes the gateway every
// 30 s; after 3 consecutive failed probes (90 s of zombie state),
// forces ESP.restart(). Cheap when healthy: one TCP-connect per 30 s.
void wifiLivenessTick();

#endif // WIFI_SETUP_H
