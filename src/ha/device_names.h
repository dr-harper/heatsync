#ifndef DEVICE_NAMES_H
#define DEVICE_NAMES_H

#include <Arduino.h>
#include <string>

// Friendly names assigned to bus addresses by the onboarding wizard
// (or later via the /config page). Persisted in NVS namespace "names",
// one key per address. Empty/missing → caller picks a fallback.
namespace device_names {

String get(const std::string &address);          // "" if not set
void   set(const std::string &address, const String &name);
void   clear(const std::string &address);

} // namespace device_names

#endif // DEVICE_NAMES_H
