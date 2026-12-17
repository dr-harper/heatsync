#ifndef STATUS_LED_H
#define STATUS_LED_H

#include <Arduino.h>

// LED states — see PLAN.md §2 for the full colour legend. Later phases will
// add BLE_FRESH, BLE_STALE, LOADCOMP_FAULT, etc. as those modules land.
enum LedState : uint8_t {
    LED_BOOT,             // White flash, 3x — set briefly during setup()
    LED_WIFI_CONFIG,      // Rainbow rotate — captive portal AP mode
    LED_WIFI_OK,          // Dim green heartbeat — WiFi only, no MQTT configured
    LED_MQTT_CONNECTING,  // Blue breath — MQTT broker not (yet) reachable
    LED_MQTT_OK,          // Steady dim cyan — WiFi + MQTT both healthy
    LED_BUS_WARN,         // Slow amber pulse — MQTT ok but bus silent >60 s
    LED_BLE_FRESH,        // Soft purple breath — room-temp injection healthy
    LED_BLE_STALE,        // Slow amber pulse — paired BLE sensor went silent
    LED_HOLD_AP,          // Fast blue blink — button held long enough for AP mode
    LED_HOLD_RESET,       // Fast red blink — button held long enough for factory reset
    LED_FAULT,            // Red breath — something is wrong
};

void initStatusLed();
void setLedState(LedState state);
void setLedFault(const char *reason);   // Convenience: LED_FAULT + logs reason
void updateStatusLed();                 // Call from loop(); handles animation
void blinkLed(uint32_t rgb, uint8_t count, uint16_t periodMs);  // Blocking flash

#endif // STATUS_LED_H
