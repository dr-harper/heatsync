#include "src/heat/load_comp.h"
#include "src/heat/virtual_setpoint.h"
#include "src/core/tariff.h"
#include "src/model/heat_pump.h"
#include "src/bus/bus.h"
#include "src/nasa/protocol_nasa.h"
#include "src/hw/event_log.h"

#include <Arduino.h>
#include <cmath>
#include <string>

namespace load_comp {

namespace {

HvacConfig *cfgPtr = nullptr;
HaBridge   *haPtr  = nullptr;

constexpr uint32_t TICK_MS    = 10 * 60 * 1000;   // 10 min
constexpr float    DEADBAND   = 0.15f;             // ±°C room error
constexpr float    ROOM_MIN   = 5.0f;
constexpr float    ROOM_MAX   = 35.0f;
constexpr float    STEADY_DT  = 0.2f;              // °C/hour
constexpr int      CYCLE_WARN = 3;                 // per hour
// SLEW / OFFSET_MIN / OFFSET_MAX / QUANTUM live in the public header
// alongside computeOffset() — single source of truth.

// Rolling room-temperature history for the derivative term and
// steady-state detection. 4 entries × 10-min ticks = 30-min window.
constexpr int   HIST_LEN = 4;
float    roomHist[HIST_LEN];
uint32_t roomHistMs[HIST_LEN];
int      histIdx    = 0;
int      histFilled = 0;

float       prevOffset = 0.0f;
uint32_t    lastTickMs = 0;
const char *status     = "disabled";
float       lastErrV   = NAN;
float       lastSlopeV = NAN;    // °C/hour
int         lastCycles = 0;

// Push a new sample into the rolling history. Returns the slope
// (°C/hour) computed from the oldest filled entry to the newest one,
// or NAN if we don't have two samples yet.
float pushAndSlope(float roomTemp, uint32_t now) {
    roomHist[histIdx]   = roomTemp;
    roomHistMs[histIdx] = now;
    histIdx = (histIdx + 1) % HIST_LEN;
    if (histFilled < HIST_LEN) histFilled++;

    if (histFilled < 2) return NAN;
    int oldestIdx = histIdx;
    if (histFilled < HIST_LEN) oldestIdx = 0;
    float dT = roomTemp - roomHist[oldestIdx];
    uint32_t dMs = now - roomHistMs[oldestIdx];
    if (dMs == 0) return NAN;
    return dT / (dMs / 3600000.0f);   // °C per hour
}

}   // namespace

void setup(HvacConfig &cfg, HaBridge &ha) {
    cfgPtr = &cfg;
    haPtr  = &ha;
}

const char *statusText()    { return status; }
float       lastErr()       { return lastErrV; }
float       lastSlope()     { return lastSlopeV; }
float       currentOffset() { return prevOffset; }
int         cyclesLastHour(){ return lastCycles; }

void tick() {
    if (!cfgPtr) { status = "disabled"; return; }

    // The water-law-offset writer is the single owner of register
    // 0x4248. It runs whenever ANY of its contributing terms is in
    // play — full PD loop, night uplift, or off-peak tariff boost.
    bool pdEnabled    = cfgPtr->loadCompEnabled;
    bool nightEnabled = cfgPtr->heatNightEnabled;
    bool boostEnabled = cfgPtr->loadCompTariffBoost;
    bool nowActive    = pdEnabled || nightEnabled || boostEnabled;

    // Track session-local active state so we can clear the offset
    // on the active→inactive transition. Without this the Samsung
    // unit retains the last value we wrote (often +2-4 °C from
    // night uplift or tariff boost) until reboot.
    static bool prevActive = false;
    if (!nowActive) {
        if (prevActive && haPtr && getWritesEnabled()) {
            auto indoor = heat_pump::current().primaryIndoor();
            esphome::samsung_ac::ProtocolRequest req;
            req.water_law_offset = 0.0f;
            if (indoor.publish(req)) {
                EVT_I("loadcomp · all inputs off → clear offset (0.0 °C)");
                prevOffset = 0.0f;
            }
        }
        prevActive = false;
        status = "disabled"; return;
    }
    prevActive = true;
    if (!haPtr || !getWritesEnabled()) { status = "writes off"; return; }

    uint32_t now = millis();
    if (lastTickMs != 0 && (now - lastTickMs) < TICK_MS) return;

    auto indoor = heat_pump::current().primaryIndoor();
    if (!indoor.exists()) { status = "no indoor seen"; return; }
    lastTickMs = now;

    // Are we in any off-peak window right now? Used by night + tariff.
    bool offPeak = false;
    {
        time_t epoch = time(nullptr);
        if (epoch >= 24 * 3600) {
            struct tm tmv; localtime_r(&epoch, &tmv);
            offPeak = tariff::isOffPeakHour(tmv.tm_hour, *cfgPtr);
        }
    }

    float nightTerm   = (nightEnabled && offPeak) ? cfgPtr->heatNightOffset : 0.0f;
    float tariffBoost = (boostEnabled && offPeak) ? cfgPtr->loadCompTariffAmount : 0.0f;
    bool  tariffActive = (tariffBoost != 0.0f);
    bool  nightActive  = (nightTerm != 0.0f);

    // PD term — only available when load-comp is on AND we have live
    // room+target readings. When load-comp is off we just produce a
    // pure night/boost write (no error term).
    float err = 0.0f, slope = NAN;
    float pTerm = 0.0f, dTerm = 0.0f;
    bool  nearTarget = false, stable = false;
    if (pdEnabled) {
        auto room = indoor.roomTemp();
        auto target = indoor.targetTemp();
        // Virtual setpoint on: the error is the reference room's, not the
        // controller sensor's against the offset unit target.
        if (virtual_setpoint::enabled()) {
            float d = virtual_setpoint::desiredC();
            // No fresh reference means no reading: the controller's would
            // be compared with another room's target.
            float r = virtual_setpoint::referenceC();
            target = std::isnan(d) ? std::nullopt : std::optional<float>(d);
            room   = std::isnan(r) ? std::nullopt : std::optional<float>(r);
        }
        if (!room || !target) { status = "no room/target"; return; }
        if (*room < ROOM_MIN || *room > ROOM_MAX) {
            status = "room temp out of range"; return;
        }
        err = *target - *room;
        slope = pushAndSlope(*room, now);
        lastErrV   = err;
        lastSlopeV = slope;
        pTerm = cfgPtr->loadCompKp * err;
        dTerm = std::isnan(slope) ? 0.0f : (cfgPtr->loadCompKd * slope);
        nearTarget = fabsf(err) < DEADBAND;
        stable     = !std::isnan(slope) && fabsf(slope) < STEADY_DT;
    }

    // Cycle awareness — informational, doesn't change behaviour yet.
    int cycles = compressorCyclesLastHour();
    lastCycles = cycles;
    if (cycles >= CYCLE_WARN) {
        EVT_W("loadcomp · compressor cycled %dx in last hour — flow temp may be too aggressive", cycles);
    }

    // Steady-state freeze applies only when the PD loop is on AND we're
    // both inside the deadband AND the slope is calm. With load-comp
    // off we never freeze — night/tariff terms must be reflected
    // immediately at off-peak boundaries.
    if (pdEnabled && nearTarget && stable && !nightActive && !tariffActive) {
        status = "settled"; return;
    }

    // Collapse the four additive terms through slew limit / hard clamp
    // / quantise. The pure helper lives in the header so it's testable
    // and constants stay single-source.
    float wanted = computeOffset(pTerm, dTerm, tariffBoost, nightTerm,
                                 prevOffset);

    // Build the human-readable status. Off-peak terms (night + tariff
    // boost) take precedence since they're the most user-visible signal
    // that the heat pump is running harder right now.
    if (!pdEnabled && (nightActive || tariffActive)) {
        status = nightActive ? "off-peak · night uplift" : "off-peak · tariff boost";
    } else if (tariffActive && nearTarget) {
        status = "off-peak boost · holding";
    } else if (tariffActive) {
        status = err > 0 ? "off-peak boost · room cold" : "off-peak boost · room warm";
    } else if (nightActive) {
        status = err > 0 ? "night uplift · room cold" : "night uplift · room warm";
    } else if (nearTarget) {
        status = "holding · within deadband";
    } else if (!std::isnan(slope) && fabsf(dTerm) > 0.2f) {
        status = err > 0 ? "active · room cold (damping)" : "active · room warm (damping)";
    } else {
        status = err > 0 ? "active · room cold" : "active · room warm";
    }

    // Skip the write if we'd be sending the same value the unit is
    // already broadcasting back.
    auto curOffset = indoor.waterLawOffset();
    bool needWrite = !curOffset || fabsf(*curOffset - wanted) >= QUANTUM / 2;
    if (!needWrite) {
        prevOffset = wanted;
        return;
    }

    esphome::samsung_ac::ProtocolRequest req;
    req.water_law_offset = wanted;
    if (indoor.publish(req)) {
        EVT_I("loadcomp · err=%+.2f °C slope=%+.2f °C/h night=%+.1f boost=%+.1f → offset=%+.1f °C (cyc/h=%d)",
              err, std::isnan(slope) ? 0.0f : slope, nightTerm, tariffBoost, wanted, cycles);
        prevOffset = wanted;
    }
}

}   // namespace load_comp
