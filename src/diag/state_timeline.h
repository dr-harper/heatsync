#pragma once
// Structured state-event timeline — captures every meaningful HVAC
// state transition (DHW power, compressor on/off, defrost start/end,
// fault, mode change) into a PSRAM ring with timestamps.
//
// Why a separate ring from event_ring (text events): the timeline
// records STRUCTURED events for downstream tooling (timeline UI,
// defrost analytics, energy modelling). The existing event_ring is
// for free-text diagnostic messages. Different consumers, different
// shapes — keeping them separate avoids loading the textual ring
// with parser noise.
//
// Sizing: 12 bytes × 2048 records = 24 KB. At HeatSync's typical
// state-transition rate (a few per hour during steady ops, dozens
// during a DHW cycle), that's ~24-72 hours of history. Volatile;
// wiped on reboot.
//
// 2026-06-17: shipped to back features:
//   • Defrost detection card on the home dashboard
//   • Timeline visualisation showing what the heat pump did today

#include <stdint.h>
#include <stddef.h>

namespace stateTimeline {

enum EventType : uint8_t {
    EVT_NONE             = 0,
    EVT_BOOT             = 1,
    EVT_DHW_ON           = 2,    // dhwPower transitioned false→true
    EVT_DHW_OFF          = 3,    // dhwPower transitioned true→false
    EVT_COMP_ON          = 4,    // compFreq transitioned 0→>0
    EVT_COMP_OFF         = 5,    // compFreq transitioned >0→0
    EVT_DEFROST_START    = 6,    // flowActual<waterInlet while comp running
    EVT_DEFROST_END      = 7,
    EVT_FAULT            = 8,    // errorCode transitioned 0→nonzero, payload=code
    EVT_FAULT_CLEAR      = 9,    // errorCode transitioned nonzero→0
    EVT_MODE_CHANGE      = 10,   // payload = new mode enum (Mode in protocol)
    EVT_ODU_MODE_CHANGE  = 11,   // payload = new oduMode int
    EVT_HEAT_COOL_CHANGE = 12,   // payload = new heatCool int
};

// 12-byte record. timestampSec is monotonic seconds-since-boot (matches
// telemetry::Sample for cross-correlation).
struct __attribute__((packed)) StateEvent {
    uint32_t timestampSec;
    uint8_t  type;
    uint8_t  reserved[3];
    int32_t  payload;
};
static_assert(sizeof(StateEvent) == 12, "StateEvent must be 12 bytes");

bool setup();

// Push an explicit event. Called by the transition detector + by
// other subsystems that have direct knowledge of an event (e.g.
// the bus tx layer could push EVT_FAULT immediately on a discovered
// error code, rather than waiting for the next telemetry tick).
void record(EventType type, int32_t payload = 0);

// Tick called from telemetry::tick AFTER sample1Hz has read fresh
// live state. Compares against last-seen values to detect
// transitions; pushes events to the ring.
void detectFromLiveState(uint32_t nowSec);

// Snapshot copies events into `out` (oldest first), optionally
// filtered to events with timestampSec >= sinceSec. Returns count.
size_t snapshot(StateEvent *out, size_t maxN, uint32_t sinceSec = 0);

// Stats over the ring. Used by /api/defrost/stats.
struct DefrostStats {
    uint16_t today_count;        // defrosts in last 24h
    uint16_t today_total_sec;    // sum of defrost durations in last 24h
    uint16_t week_count;          // defrosts in last 7 days
    uint16_t longest_today_sec;   // longest single defrost in last 24h
    uint32_t last_defrost_at;     // timestampSec of most recent EVT_DEFROST_END (0 if none)
    bool     in_defrost_now;      // currently in a defrost cycle
};
DefrostStats computeDefrostStats(uint32_t nowSec);

// Diagnostic.
size_t recordCount();
size_t bytesAllocated();
const char *eventTypeName(uint8_t t);

}  // namespace stateTimeline
