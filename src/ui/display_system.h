// System page renderer (ADR-009 phase 5c — partial).
//
// Shows the diagnostic-glance information: IP address (most-requested
// thing — operators ask "what's it on the network at?" first),
// uptime, WiFi RSSI, firmware version.
//
// No bus-state dependency — useful even when the heat pump isn't
// connected. That's why the System page can ship before the rest
// of 5c (DHW + Energy still pending).

#pragma once

#include <stdint.h>

namespace display {
namespace system_page {

uint32_t contentHash();
void     render();

} // namespace system_page
} // namespace display
