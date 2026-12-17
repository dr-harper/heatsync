#include "src/dhw/scheduler.h"
#include "src/dhw/decide.h"
#include "src/core/tariff.h"
#include "src/model/heat_pump.h"
#include "src/analysis/dhw_model.h"
#include "src/net/weather.h"
#include "src/net/carbon.h"
#include "src/net/octopus_agile.h"
#include "src/bus/bus.h"            // getWritesEnabled
#include "src/nasa/protocol_nasa.h"
#include "src/hw/event_log.h"

#include <Arduino.h>
#include <cmath>
#include <cstring>
#include <ctime>
#include <string>

namespace dhw_scheduler {

namespace {

HvacConfig *cfgPtr = nullptr;
HaBridge   *haPtr  = nullptr;

const char *status = "disabled";
uint32_t    effStart = 0;
uint32_t    effEnd   = 0;
float       effForecastPeak = NAN;

// Predicted reheat-cycle minutes. Priority order:
//   1. dhw_model::bestReheatMin() — handles both user override and
//      learned EMA (after 3+ cycles).
//   2. Fall back to 60-min estimate if neither is available.
uint16_t reheatMin() {
    if (!cfgPtr) return 60;
    uint16_t fromModel = dhw_model::bestReheatMin(
        cfgPtr->dhwSchedFullTarget, cfgPtr->dhwSchedMidTarget);
    if (fromModel > 0) return fromModel;
    return 60;
}

const char *volSource() {
    if (!cfgPtr) return "default-60min";
    if (cfgPtr->dhwTankVolumeL > 0) return "user";
    auto st = dhw_model::status();
    if (!std::isnan(st.volumeL) && st.cycleCount >= 3) return "learned";
    return "default-60min";
}

// Pick the warmest hour in the next 12 h of forecast and return the
// epoch start/end of a `mins`-wide window centred on it. Falls back
// to (0, 0, NAN) if no usable forecast.
//
// When `offPeakOnly` is true (mode 3 — COMBO), only hours that fall
// inside the user's off-peak tariff windows are eligible. The COP ×
// tariff joint optimisation: cheapest electricity AND warmest outdoor
// air at the same time. COMBO widens the search horizon to 24 h so an
// off-peak window starting tomorrow is reachable.
void computeEfficiencyWindow(uint32_t mins, bool offPeakOnly) {
    effStart = 0;
    effEnd   = 0;
    effForecastPeak = NAN;

    const WeatherCache *w = weatherGet();
    if (!w || !w->valid || w->hours == 0) return;
    if (offPeakOnly && !cfgPtr) return;

    time_t nowEpoch = time(nullptr);
    int startIdx = -1;
    if (w->firstHourEpoch > 0 && nowEpoch >= (time_t)w->firstHourEpoch) {
        startIdx = (int)((nowEpoch - (time_t)w->firstHourEpoch) / 3600);
    }
    if (startIdx < 0) startIdx = 0;
    const int horizon = offPeakOnly ? 24 : 12;
    int endIdx = startIdx + horizon;
    if (endIdx > (int)w->hours) endIdx = (int)w->hours;
    if (startIdx >= endIdx) return;

    int   bestIdx = -1;
    float bestT   = -1000.0f;
    for (int i = startIdx; i < endIdx; i++) {
        float t = w->hourly[i];
        if (std::isnan(t)) continue;
        if (offPeakOnly) {
            time_t slotEpoch = (time_t)(w->firstHourEpoch + (uint32_t)i * 3600);
            struct tm slotTm;
            localtime_r(&slotEpoch, &slotTm);
            if (!tariff::isOffPeakHour(slotTm.tm_hour, *cfgPtr)) continue;
        }
        if (t > bestT) { bestT = t; bestIdx = i; }
    }
    if (bestIdx < 0) return;

    uint32_t peakEpoch = w->firstHourEpoch + (uint32_t)bestIdx * 3600 + 1800;
    uint32_t halfWin   = (mins * 60) / 2;
    effStart = (peakEpoch > halfWin) ? (peakEpoch - halfWin) : 0;
    effEnd   = peakEpoch + halfWin;
    effForecastPeak = bestT;
}

}   // namespace

void setup(HvacConfig &cfg, HaBridge &ha) {
    cfgPtr = &cfg;
    haPtr  = &ha;
}

const char *statusText()                       { return status; }
uint16_t    reheatMinutes()                    { return reheatMin(); }
const char *tankVolumeSource()                 { return volSource(); }
EffWindow   effWindow()                        { return { effStart, effEnd, effForecastPeak }; }
void        recomputeEfficiencyWindow(uint8_t mode) {
    if (mode == 2 || mode == 3) computeEfficiencyWindow(reheatMin(), /*offPeakOnly=*/mode == 3);
}

void tick() {
    if (!cfgPtr || !cfgPtr->dhwSchedEnabled) { status = "disabled"; return; }
    if (!haPtr || !getWritesEnabled())       { status = "writes off"; return; }
    if (cfgPtr->boostDhwActive) {
        // Manual +5 C boost is the documented override — don't fight it.
        status = "boost active · holding";
        return;
    }

    static uint32_t lastTickMs = 0;
    uint32_t now = millis();
    if (now - lastTickMs < 60000) return;     // once a minute
    lastTickMs = now;

    time_t epoch = time(nullptr);
    if (epoch < 24 * 3600) { status = "NTP pending"; return; }
    struct tm tmv;
    localtime_r(&epoch, &tmv);

    bool preferred;
    const char *modeLabel;
    if (cfgPtr->dhwSchedMode == 1) {
        const CarbonCache *cc = carbonGet();
        if (!cc->enabled || !cc->valid) {
            status = "carbon mode · no forecast yet, holding";
            return;
        }
        preferred = carbonNowInGreenestWindow((uint32_t)epoch, /*slots*/ 6);
        modeLabel = "carbon";
    } else if (cfgPtr->dhwSchedMode == 2 || cfgPtr->dhwSchedMode == 3) {
        const bool combo = (cfgPtr->dhwSchedMode == 3);
        computeEfficiencyWindow(reheatMin(), /*offPeakOnly=*/combo);
        if (effEnd == 0) {
            status = combo
                ? "combo · no off-peak forecast yet, holding"
                : "efficiency · no forecast yet, holding";
            return;
        }
        preferred = ((uint32_t)epoch >= effStart && (uint32_t)epoch < effEnd);
        modeLabel = combo ? "combo" : "efficiency";
    } else if (cfgPtr->dhwSchedMode == 4) {
        // Agile / Tracker — half-hourly pricing. Pick the cheapest
        // contiguous N×30-min block where N = reheatMin/30 (rounded
        // up). Populates effWindow* for the schedule status + preview
        // chart, same as modes 2/3.
        const octopus_agile::Cache *ac = octopus_agile::get();
        if (!ac->valid) {
            status = "agile · waiting for price cache";
            return;
        }
        uint8_t mins = reheatMin();
        uint8_t slotCount = (mins + 29) / 30;
        if (slotCount < 1) slotCount = 1;
        if (slotCount > 12) slotCount = 12;   // cap at 6 hours
        float avgPence = NAN;
        const octopus_agile::Slot *blk = octopus_agile::cheapestBlock(
            (uint32_t)epoch, slotCount, &avgPence);
        if (!blk) {
            status = "agile · no future slots in cache";
            return;
        }
        effStart = blk->epochStart;
        effEnd   = blk->epochStart + (uint32_t)slotCount * 1800;
        effForecastPeak = avgPence;   // re-use field for status display
        preferred = ((uint32_t)epoch >= effStart && (uint32_t)epoch < effEnd);
        modeLabel = "agile";
    } else {
        preferred = tariff::isOffPeakHour(tmv.tm_hour, *cfgPtr);
        modeLabel = "tariff";
    }

    auto indoor = heat_pump::current().primaryIndoor();
    if (!indoor.exists())     { status = "no indoor seen"; return; }
    auto tank = indoor.tankTemp();
    if (!tank)                { status = "no tank temp";   return; }

    // Pure three-case decision lives in src/dhw/decide.h so it can be
    // unit-tested without the rest of tick()'s bus/HA plumbing.
    Decision d = decide(preferred, *tank, *cfgPtr);
    float wantTarget  = d.wantTarget;
    bool  writeTarget = d.writeTarget;
    bool  wantPower   = d.wantPower;
    static char statusBuf[64];
    switch (d.action) {
        case Decision::ChargeToFull:
            snprintf(statusBuf, sizeof(statusBuf),
                     "%s · charge to full", modeLabel);
            break;
        case Decision::EmergencyTopUp:
            snprintf(statusBuf, sizeof(statusBuf),
                     "%s peak · emergency top-up", modeLabel);
            break;
        case Decision::StandDown:
            snprintf(statusBuf, sizeof(statusBuf),
                     "%s peak · standing down", modeLabel);
            break;
    }
    status = statusBuf;

    // Hysteresis: only write if state actually differs.
    auto curTarget = indoor.dhwTarget();
    auto curPower  = indoor.dhwPower();
    bool targetClose = !writeTarget ||
                       (curTarget && std::abs(*curTarget - wantTarget) < 0.5f);
    bool powerOK     = curPower && *curPower == wantPower;
    if (targetClose && powerOK) return;

    esphome::samsung_ac::ProtocolRequest req;
    if (writeTarget) req.target_water_temp = wantTarget;
    req.water_heater_power = wantPower;
    if (indoor.publish(req)) {
        char tgtBuf[16];
        if (writeTarget) snprintf(tgtBuf, sizeof(tgtBuf), "%.0f C", wantTarget);
        else             snprintf(tgtBuf, sizeof(tgtBuf), "(unchanged)");
        EVT_I("sched · %s · target=%s power=%s (tank %.1f)",
              status, tgtBuf, wantPower ? "on" : "off", *tank);
    }
}

void publish() {
    if (!cfgPtr || !haPtr) return;
    static uint32_t lastPubMs = 0;
    uint32_t now = millis();
    if (now - lastPubMs < 60000) return;
    lastPubMs = now;

    // Wire shape:
    //   - modes 2/3/4: dhwEffWindow* populated by tick() (efficiency/combo
    //     via computeEfficiencyWindow, agile via octopus_agile::cheapestBlock)
    //   - mode 0 (tariff): walk the configured off-peak hours to find
    //     the next contiguous run (start → first peak hour after it).
    //   - mode 1 (carbon): leave start/end at 0; carbon tracker owns
    //     its own decisions and HA shows "Unknown" (intentional).
    uint32_t winStart = 0, winEnd = 0;
    bool inside = false;
    time_t epoch = time(nullptr);
    uint8_t mode = cfgPtr->dhwSchedMode;
    if (mode == 2 || mode == 3 || mode == 4) {
        winStart = effStart;
        winEnd   = effEnd;
        if (winEnd > 0) {
            inside = ((uint32_t)epoch >= winStart && (uint32_t)epoch < winEnd);
        }
    } else if (mode == 0) {
        // Pure helper handles the pre-NTP guard + "no off-peak window
        // configured" case. Same logic as before, just lifted into
        // src/core/tariff.h so the wall-clock arithmetic is testable.
        auto run = tariff::nextOffPeakRun(epoch, *cfgPtr);
        winStart = run.startEpoch;
        winEnd   = run.endEpoch;
        inside   = run.inside;
    }
    haPtr->publishDhwSchedule(cfgPtr->dhwSchedMode,
                              cfgPtr->dhwSchedEnabled,
                              winStart, winEnd, inside,
                              status);
}

}   // namespace dhw_scheduler
