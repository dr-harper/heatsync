#ifndef HEATSYNC_HEAT_VIRTUAL_SETPOINT_H
#define HEATSYNC_HEAT_VIRTUAL_SETPOINT_H

#include "config.h"
#include "src/ha/ha_bridge.h"
#include "src/heat/virtual_setpoint_math.h"

#include <Arduino.h>

// Virtual setpoint — control the temperature of the room a reference
// sensor is in, rather than wherever the wired controller (and its own
// room sensor) happens to hang. Issue #9.
//
// The reference is a paired BLE sensor, or any reading pushed over MQTT
// (a Hive / Nest / Tado / Zigbee room sensor republished from Home
// Assistant, say) or to POST /api/virtual-setpoint/reference. The unit
// is given  desired + (controller − reference)  — see
// virtual_setpoint_math.h for the arithmetic.
//
// When it's on, every room-target writer sets the *desired* temperature
// instead of the unit's: the dashboard slider, HA's climate entity, the
// heating schedule, boost and away all go through setDesired(), and the
// target HeatSync reports (HA, /api/live) is the desired one. Turning the
// wired remote is noticed and adopted as a new desired temperature.
//
// The guard from the issue: the controller's sensor reads warm while the
// compressor runs (a cupboard by the unit or its pipework), so the offset
// is only sampled once the compressor has been off for SETTLE_MS. While
// it runs, the last offset holds. If the reference goes stale the offset
// eases back to 0, and turning the feature off writes the desired
// temperature straight to the unit so it isn't left high.

namespace virtual_setpoint {

enum class State : uint8_t {
    Disabled = 0,
    WritesOff,        // bus writes are off, nothing to do
    NoIndoor,         // no indoor unit heard yet
    NoTarget,         // indoor seen, its target not read yet
    NoReference,      // no fresh reference reading: easing to no offset
    AwaitingReference,// just started, none heard yet: offset held
    Holding,          // compressor running or not yet settled: offset held
    Active,           // offset sampled on this update
};

struct Status {
    State    state;
    float    desiredC;        // wanted in the reference room
    float    offsetC;         // applied: unit target − desired
    float    unitTargetC;     // last written to the unit
    float    referenceC;      // NAN when none is fresh
    uint32_t referenceAgeS;   // seconds since the reference was read
    const char *referenceFrom;// "ble", "mqtt", "http" or ""
    float    controllerC;     // the controller's own room sensor
    int32_t  idleS;           // compressor off for this long, -1 = running or unknown
};

void setup(HvacConfig &cfg, HaBridge &ha);
// (Re)register the MQTT subscriptions, dropping a topic the settings no
// longer name. setup() calls it; call again when the config is saved.
void subscribe();
void tick();

bool        enabled();
Status      status();
const char *stateText(State s);

// Set the desired reference-room temperature and write the unit target
// for it. Returns false if it's out of range or the write can't go out.
bool  setDesired(float c);
float desiredC();   // NAN when not enabled or not yet known

// What to show for the unit's own target and room reading: the desired
// and reference temperatures when this is on, the unit's otherwise.
float shownTarget(float unitTarget);
float shownRoom(float controllerRoom);

// The fresh reference reading, NAN when there isn't one or this is off.
float referenceC();

// A reading from MQTT or HTTP: a bare number, or JSON with a "temperature"
// field. False if it isn't a plausible temperature.
bool acceptReading(const String &raw, const char *from);

}   // namespace virtual_setpoint

#endif   // HEATSYNC_HEAT_VIRTUAL_SETPOINT_H
