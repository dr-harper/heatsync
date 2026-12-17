#include "src/diag/state_timeline.h"
#include "src/diag/psram_ring.h"
#include "src/ha/live_state.h"
#include "src/hw/event_log.h"

#include <Arduino.h>
#include <math.h>
#include <string>
#include <vector>

namespace stateTimeline {

namespace {

constexpr size_t CAPACITY = 2048;

PsramRing<StateEvent> s_ring;
bool s_initOk = false;

// Last-seen state, for transition detection. Initialised to sentinels
// so the first telemetry tick after boot doesn't fire a spurious set
// of "X changed" events.
struct LastSeen {
    bool    initialised  = false;
    bool    dhwPower     = false;
    bool    compRunning  = false;     // compFreq > 0
    bool    inDefrost    = false;
    int     errorCode    = 0;
    int     oduMode      = -1;
    int     heatCool     = -1;
    int     mode         = -1;        // Mode enum
};
LastSeen s_last;

uint32_t s_defrostStartSec = 0;       // when we entered defrost (for duration calc)

}  // namespace

bool setup() {
    s_initOk = s_ring.init(CAPACITY);
    if (s_initOk) {
        record(EVT_BOOT, 0);
        EVT_I("timeline · state-event ring allocated in PSRAM (%u bytes)",
              (unsigned)bytesAllocated());
    } else {
        EVT_E("timeline · PSRAM alloc failed");
    }
    return s_initOk;
}

void record(EventType type, int32_t payload) {
    if (!s_initOk) return;
    StateEvent e{};
    e.timestampSec = (uint32_t)(millis() / 1000);
    e.type         = (uint8_t)type;
    e.payload      = payload;
    s_ring.push(e);
}

void detectFromLiveState(uint32_t nowSec) {
    if (!s_initOk) return;

    // Coalesce indoor + outdoor into one logical snapshot, same shape
    // as telemetry::sample1Hz uses.
    const LiveDeviceState *outdoor = nullptr;
    const LiveDeviceState *indoor  = nullptr;
    for (const auto &a : liveAddresses()) {
        const LiveDeviceState *st = liveStateGet(a);
        if (!st) continue;
        if (a.size() >= 2 && a[0] == '1') outdoor = st;
        if (a.size() >= 2 && a[0] == '2') indoor  = st;
    }

    // Gather current state, with NaN-safe reads.
    const bool dhwPower = indoor && indoor->dhwPowerSet ? indoor->dhwPower : s_last.dhwPower;
    const float compFreq = outdoor ? outdoor->compFreq : NAN;
    const bool compRunning = !std::isnan(compFreq) && compFreq > 0.5f;
    const float flowActual = indoor ? indoor->flowActual : NAN;
    const float waterInlet = indoor ? indoor->waterInlet : NAN;
    const int errorCode = (outdoor && outdoor->errorSet) ? outdoor->errorCode :
                          (indoor  && indoor->errorSet)  ? indoor->errorCode  :
                          s_last.errorCode;
    const int oduMode  = (outdoor && outdoor->oduModeSet)  ? outdoor->oduMode  : s_last.oduMode;
    const int heatCool = (outdoor && outdoor->heatCoolSet) ? outdoor->heatCool : s_last.heatCool;
    const int mode     = (indoor && indoor->modeSet)       ? (int)indoor->mode : s_last.mode;

    // Defrost detection. Heuristic: while the compressor is running,
    // a defrost cycle reverses the refrigerant flow — the water-side
    // heat exchanger becomes the COLD side, and the leaving water temp
    // (flowActual) drops below the returning water temp (waterInlet).
    // This is a clean signal even without the dedicated defrost
    // register (which not all Samsung models broadcast).
    //
    // Guards:
    //   • both temps must be valid (non-NaN)
    //   • compressor must be running (otherwise temps drifting close
    //     during standby would look like defrost)
    //   • require a meaningful gap (>0.5°C) so sensor noise doesn't
    //     toggle the state
    const bool tempsValid = !std::isnan(flowActual) && !std::isnan(waterInlet);
    bool inDefrostNow = s_last.inDefrost;
    if (tempsValid && compRunning) {
        if (!s_last.inDefrost && (waterInlet - flowActual) > 0.5f) {
            inDefrostNow = true;
        } else if (s_last.inDefrost && (flowActual - waterInlet) > 0.5f) {
            // Recovered — flow is heating again
            inDefrostNow = false;
        }
    } else if (s_last.inDefrost && (!compRunning || !tempsValid)) {
        // Compressor stopped or telemetry vanished — close the defrost
        // window. Better to close cleanly than to leave it open across
        // a transition window.
        inDefrostNow = false;
    }

    if (!s_last.initialised) {
        // Prime last-seen on first tick — don't fire events for the
        // transition from "unknown" to current values.
        s_last.dhwPower    = dhwPower;
        s_last.compRunning = compRunning;
        s_last.inDefrost   = inDefrostNow;
        s_last.errorCode   = errorCode;
        s_last.oduMode     = oduMode;
        s_last.heatCool    = heatCool;
        s_last.mode        = mode;
        s_last.initialised = true;
        return;
    }

    // Edge detection — emit events for each transition.
    if (dhwPower != s_last.dhwPower) {
        record(dhwPower ? EVT_DHW_ON : EVT_DHW_OFF, dhwPower ? 1 : 0);
        s_last.dhwPower = dhwPower;
    }
    if (compRunning != s_last.compRunning) {
        record(compRunning ? EVT_COMP_ON : EVT_COMP_OFF,
               (int32_t)(std::isnan(compFreq) ? 0 : compFreq * 10));
        s_last.compRunning = compRunning;
    }
    if (inDefrostNow != s_last.inDefrost) {
        if (inDefrostNow) {
            s_defrostStartSec = nowSec;
            record(EVT_DEFROST_START, 0);
        } else {
            const uint32_t durSec = s_defrostStartSec ? (nowSec - s_defrostStartSec) : 0;
            record(EVT_DEFROST_END, (int32_t)durSec);
            s_defrostStartSec = 0;
        }
        s_last.inDefrost = inDefrostNow;
    }
    if ((errorCode != 0) != (s_last.errorCode != 0)) {
        record(errorCode != 0 ? EVT_FAULT : EVT_FAULT_CLEAR, errorCode);
        s_last.errorCode = errorCode;
    } else if (errorCode != s_last.errorCode) {
        // Error code changed but didn't transition through 0 — still
        // worth recording as a new EVT_FAULT for a different code.
        record(EVT_FAULT, errorCode);
        s_last.errorCode = errorCode;
    }
    if (oduMode != s_last.oduMode && oduMode >= 0) {
        record(EVT_ODU_MODE_CHANGE, oduMode);
        s_last.oduMode = oduMode;
    }
    if (heatCool != s_last.heatCool && heatCool >= 0) {
        record(EVT_HEAT_COOL_CHANGE, heatCool);
        s_last.heatCool = heatCool;
    }
    if (mode != s_last.mode && mode >= 0) {
        record(EVT_MODE_CHANGE, mode);
        s_last.mode = mode;
    }
}

size_t snapshot(StateEvent *out, size_t maxN, uint32_t sinceSec) {
    if (!s_initOk) return 0;
    const size_t got = s_ring.snapshot(out, maxN);
    if (sinceSec == 0) return got;
    // Filter in place (out is oldest-first, so just compact forward).
    size_t w = 0;
    for (size_t r = 0; r < got; r++) {
        if (out[r].timestampSec >= sinceSec) {
            if (w != r) out[w] = out[r];
            w++;
        }
    }
    return w;
}

DefrostStats computeDefrostStats(uint32_t nowSec) {
    DefrostStats out{};
    out.in_defrost_now = s_last.inDefrost;
    if (!s_initOk) return out;

    // Snapshot full ring contents — we need to walk pair-wise to compute
    // durations. Cap at CAPACITY in case ring is full.
    StateEvent *buf = (StateEvent *)heap_caps_malloc(
        CAPACITY * sizeof(StateEvent), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!buf) return out;
    const size_t n = s_ring.snapshot(buf, CAPACITY);

    const uint32_t day_cutoff  = (nowSec > 86400)  ? (nowSec - 86400)  : 0;
    const uint32_t week_cutoff = (nowSec > 604800) ? (nowSec - 604800) : 0;

    // Walk events looking for DEFROST_END (which carries duration in payload).
    for (size_t i = 0; i < n; i++) {
        if (buf[i].type != EVT_DEFROST_END) continue;
        const uint32_t ts = buf[i].timestampSec;
        const uint16_t durSec = (uint16_t)(buf[i].payload > 0 ? buf[i].payload : 0);
        if (ts >= week_cutoff) out.week_count++;
        if (ts >= day_cutoff) {
            out.today_count++;
            out.today_total_sec = (uint16_t)std::min<uint32_t>(
                out.today_total_sec + durSec, 65535u);
            if (durSec > out.longest_today_sec) out.longest_today_sec = durSec;
        }
        if (ts > out.last_defrost_at) out.last_defrost_at = ts;
    }
    heap_caps_free(buf);
    return out;
}

size_t recordCount()      { return s_ring.count(); }
size_t bytesAllocated()   { return s_ring.bytesAllocated(); }

const char *eventTypeName(uint8_t t) {
    switch (t) {
        case EVT_BOOT:             return "boot";
        case EVT_DHW_ON:           return "dhw_on";
        case EVT_DHW_OFF:          return "dhw_off";
        case EVT_COMP_ON:          return "comp_on";
        case EVT_COMP_OFF:         return "comp_off";
        case EVT_DEFROST_START:    return "defrost_start";
        case EVT_DEFROST_END:      return "defrost_end";
        case EVT_FAULT:            return "fault";
        case EVT_FAULT_CLEAR:      return "fault_clear";
        case EVT_MODE_CHANGE:      return "mode_change";
        case EVT_ODU_MODE_CHANGE:  return "odu_mode_change";
        case EVT_HEAT_COOL_CHANGE: return "heat_cool_change";
        default: return "?";
    }
}

}  // namespace stateTimeline
