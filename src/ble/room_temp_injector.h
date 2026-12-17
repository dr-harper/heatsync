#ifndef ROOM_TEMP_INJECTOR_H
#define ROOM_TEMP_INJECTOR_H

#include <Arduino.h>
#include <string>
#include "config.h"
#include "src/ha/ha_bridge.h"

// Phase 9: take the freshest BLE-sourced room temperature and write it to
// the indoor unit's `VAR_in_temp_room_f` register over NASA.
//
// ⚠ Status 2026-05-31: NON-FUNCTIONAL on the tested firmware variant
// (Samsung EHS model code 115, FW 0.9.x). Empirical probe via
// `/api/bus/probe` showed the IDU silently rejects class-0x80 writes
// to 0x4203 (TEMP_ROOM) — the bytes leave HeatSync's wire fine but
// the IDU never echoes the new value back and continues broadcasting
// its own internal cabinet sensor. See `docs/architecture/ADR-006`
// for the writability map and ADR-007 for the MITM-splice path
// that replaces this. This module is kept for two reasons:
//   1. The state machine + safety rails carry over to the MITM bridge
//      verbatim (clamp, stale watchdog, conflict detection).
//   2. Some firmware variants *may* accept the write (not yet
//      verified against AE060 / AE160 / older NASA EHS). The module
//      runs harmlessly on those — it's just a wasted 30 s tick on
//      non-accepting firmware.
//
// Safety rails:
//   • clamp the injected value to 5–35 °C
//   • watchdog: if BLE goes stale (>5 min), stop injecting
//   • refuse to inject when a real wired remote (class 0x50) is heard on
//     F1/F2 (cf F3/F4 — see ADR-007), unless explicitly overridden
//   • runs only when `writesEnabled` is on (shared with HA → unit commands)
//   • runs only when `roomTempInject` is on in config
//   • verify TX actually happened (via `getTxCount()` delta) before
//     reporting state=Active — `publish_request()` only queues, and a
//     silent queue-drop on writesEnabled toggling would otherwise report
//     success falsely. See ADR-006 § Why this matters.

enum class InjectState : uint8_t {
    Disabled = 0,   // config switch is off
    NoSensor,       // injection on but no paired sensors yet
    Stale,          // BLE went silent
    RemoteConflict, // wired remote on the bus, refusing to inject
    WaitingForBus,  // writes globally disabled or bus silent
    Active,         // happily injecting
    InjectFailed,   // protocol or transmit error
};

struct InjectStatus {
    InjectState state;
    float       lastInjectedC;       // NAN if never injected
    uint32_t    lastInjectMs;        // millis of last injection
    uint32_t    injectCount;
    std::string targetAddress;       // resolved indoor address being targeted
    std::string sourceMac;            // BLE sensor MAC supplying the reading
};

void setupRoomTempInjector(HaBridge &haBridge, HvacConfig &cfg);
void loopRoomTempInjector();
const InjectStatus &getInjectStatus();

#endif // ROOM_TEMP_INJECTOR_H
