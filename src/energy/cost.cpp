#include "src/energy/cost.h"
#include "src/core/tariff.h"
#include "src/model/heat_pump.h"
#include "src/hw/event_log.h"

#include <Arduino.h>
#include <Preferences.h>
#include <cmath>
#include <ctime>
#include <string>

namespace energy_cost {

namespace {

HvacConfig *cfgPtr = nullptr;
HaBridge   *haPtr  = nullptr;

// Daily tariff totals (kept for back-compat — `todayPence()` and the
// /api/cost/status response use them directly, but they're redundant
// with the 8 per-mode-per-tariff buckets below).
double   peakKwhToday    = 0.0;
double   offPeakKwhToday = 0.0;

// Per-mode-per-tariff buckets. Each minute of energy lands in exactly
// one of these 8 cells based on (mode, off-peak window), so per-mode
// cost can be priced at the actual tariff at time of use.
double   heatingPeakKwh    = 0.0;
double   heatingOffPeakKwh = 0.0;
double   dhwPeakKwh        = 0.0;
double   dhwOffPeakKwh     = 0.0;
double   defrostPeakKwh    = 0.0;
double   defrostOffPeakKwh = 0.0;
double   standbyPeakKwh    = 0.0;
double   standbyOffPeakKwh = 0.0;
int      lastDayOfYear     = -1;
uint32_t lastTickMs        = 0;
uint32_t lastSaveMs        = 0;
const char *lastBucket     = "—";

void persist() {
    Preferences p;
    if (!p.begin("heatsync", false)) return;
    p.putFloat("costPk",   (float)peakKwhToday);
    p.putFloat("costOp",   (float)offPeakKwhToday);
    p.putFloat("costHtPk", (float)heatingPeakKwh);
    p.putFloat("costHtOp", (float)heatingOffPeakKwh);
    p.putFloat("costDwPk", (float)dhwPeakKwh);
    p.putFloat("costDwOp", (float)dhwOffPeakKwh);
    p.putFloat("costDfPk", (float)defrostPeakKwh);
    p.putFloat("costDfOp", (float)defrostOffPeakKwh);
    p.putFloat("costSbPk", (float)standbyPeakKwh);
    p.putFloat("costSbOp", (float)standbyOffPeakKwh);
    p.putInt  ("costDay",  lastDayOfYear);
    p.end();
}

void loadFromNvs() {
    Preferences p;
    if (!p.begin("heatsync", true)) return;
    peakKwhToday    = p.getFloat("costPk", 0.0f);
    offPeakKwhToday = p.getFloat("costOp", 0.0f);

    // Migration from v0.8.2 and earlier: NVS only had per-mode totals
    // (costHt/Dw/Df/Sb), no tariff split. When the new per-mode-per-
    // tariff keys are missing, fall back to splitting the old per-mode
    // totals using the day's peak/off-peak proportion. Self-corrects
    // at the next day rollover within 24 h.
    bool legacy = !p.isKey("costHtPk");
    if (legacy) {
        double ht = p.getFloat("costHt", 0.0f);
        double dw = p.getFloat("costDw", 0.0f);
        double df = p.getFloat("costDf", 0.0f);
        double sb = p.getFloat("costSb", 0.0f);
        double total = peakKwhToday + offPeakKwhToday;
        double pkFrac = (total > 0) ? (peakKwhToday / total) : 0.5;
        double opFrac = 1.0 - pkFrac;
        heatingPeakKwh    = ht * pkFrac;
        heatingOffPeakKwh = ht * opFrac;
        dhwPeakKwh        = dw * pkFrac;
        dhwOffPeakKwh     = dw * opFrac;
        defrostPeakKwh    = df * pkFrac;
        defrostOffPeakKwh = df * opFrac;
        standbyPeakKwh    = sb * pkFrac;
        standbyOffPeakKwh = sb * opFrac;
    } else {
        heatingPeakKwh    = p.getFloat("costHtPk", 0.0f);
        heatingOffPeakKwh = p.getFloat("costHtOp", 0.0f);
        dhwPeakKwh        = p.getFloat("costDwPk", 0.0f);
        dhwOffPeakKwh     = p.getFloat("costDwOp", 0.0f);
        defrostPeakKwh    = p.getFloat("costDfPk", 0.0f);
        defrostOffPeakKwh = p.getFloat("costDfOp", 0.0f);
        standbyPeakKwh    = p.getFloat("costSbPk", 0.0f);
        standbyOffPeakKwh = p.getFloat("costSbOp", 0.0f);
    }
    lastDayOfYear = p.getInt("costDay", -1);
    p.end();
}

}   // namespace

void setup(HvacConfig &cfg, HaBridge &ha) {
    cfgPtr = &cfg;
    haPtr  = &ha;
    loadFromNvs();
}

void tick() {
    if (!haPtr || !cfgPtr) return;
    uint32_t now = millis();
    if (lastTickMs == 0) {
        lastTickMs = now;
        return;     // first call — just seed
    }
    if (now - lastTickMs < 60000) return;   // once a minute

    time_t epoch = time(nullptr);
    if (epoch < 24 * 3600) return;          // NTP not synced
    struct tm tmv; localtime_r(&epoch, &tmv);

    // Day boundary — reset buckets.
    if (lastDayOfYear != -1 && tmv.tm_yday != lastDayOfYear) {
        double ht = heatingPeakKwh + heatingOffPeakKwh;
        double dw = dhwPeakKwh     + dhwOffPeakKwh;
        double df = defrostPeakKwh + defrostOffPeakKwh;
        double sb = standbyPeakKwh + standbyOffPeakKwh;
        EVT_I("cost · day rollover (%.1f kWh peak / %.1f off-peak; "
              "heat %.1f / dhw %.1f / defrost %.1f / standby %.1f)",
              peakKwhToday, offPeakKwhToday, ht, dw, df, sb);
        peakKwhToday    = offPeakKwhToday    = 0.0;
        heatingPeakKwh  = heatingOffPeakKwh  = 0.0;
        dhwPeakKwh      = dhwOffPeakKwh      = 0.0;
        defrostPeakKwh  = defrostOffPeakKwh  = 0.0;
        standbyPeakKwh  = standbyOffPeakKwh  = 0.0;
    }
    lastDayOfYear = tmv.tm_yday;

    // Sample power from the outdoor unit + 3-way valve from the indoor.
    // The outdoor's oduMode is unreliable for DHW-vs-heating: it
    // typically reports "heating" (2) whenever the compressor is
    // running, regardless of where the indoor unit is routing the
    // heat. The actual routing is controlled by the indoor's
    // 3-way valve (0x4067, 0 = heating loop / 1 = DHW tank), so we
    // prefer that when available and only fall back to oduMode.
    auto outdoor = heat_pump::current().primaryOutdoor();
    auto indoor  = heat_pump::current().primaryIndoor();
    float powerW = outdoor.powerW().value_or(0.0f);
    int   oduMode = outdoor.oduMode().value_or(-1);
    int   valve   = indoor.valve3Way().value_or(-1);
    bool  active  = powerW > 50.0f;   // standby draw is typically ~14 W

    // Accumulate this minute's energy into the right bucket.
    uint32_t deltaMs = now - lastTickMs;
    double   kWhThisTick = (powerW / 1000.0) * (deltaMs / 3600000.0);
    bool offPeak = tariff::isOffPeakHour(tmv.tm_hour, *cfgPtr);
    if (offPeak) { offPeakKwhToday += kWhThisTick; lastBucket = "off-peak"; }
    else         { peakKwhToday    += kWhThisTick; lastBucket = "peak"; }

    // Per-mode split. Priority:
    //   1. compressor not really running → standby
    //   2. outdoor explicitly in defrost (4) → defrost
    //   3. indoor 3-way valve in DHW position (1) → DHW
    //   4. indoor 3-way valve in heating position (0) → heating
    //   5. fall back to oduMode (2/3) if we haven't seen the valve yet
    enum { M_HEAT, M_DHW, M_DEFROST, M_STANDBY } mode;
    if      (!active)        mode = M_STANDBY;
    else if (oduMode == 4)   mode = M_DEFROST;
    else if (valve == 1)     mode = M_DHW;
    else if (valve == 0)     mode = M_HEAT;
    else if (oduMode == 3)   mode = M_DHW;
    else if (oduMode == 2)   mode = M_HEAT;
    else                     mode = M_STANDBY;

    switch (mode) {
        case M_HEAT:
            if (offPeak) heatingOffPeakKwh += kWhThisTick;
            else         heatingPeakKwh    += kWhThisTick;
            break;
        case M_DHW:
            if (offPeak) dhwOffPeakKwh += kWhThisTick;
            else         dhwPeakKwh    += kWhThisTick;
            break;
        case M_DEFROST:
            if (offPeak) defrostOffPeakKwh += kWhThisTick;
            else         defrostPeakKwh    += kWhThisTick;
            break;
        case M_STANDBY:
            if (offPeak) standbyOffPeakKwh += kWhThisTick;
            else         standbyPeakKwh    += kWhThisTick;
            break;
    }
    lastTickMs = now;

    // Persist every 10 minutes (or on day rollover via the first save
    // after midnight). Bounded flash wear: ~144 writes/day.
    if (now - lastSaveMs > 10UL * 60UL * 1000UL) {
        persist();
        lastSaveMs = now;
    }
}

Snapshot snapshot() {
    Snapshot s{};
    s.peakKwh        = peakKwhToday;
    s.offPeakKwh     = offPeakKwhToday;
    s.heatingPeak    = heatingPeakKwh;
    s.heatingOffPeak = heatingOffPeakKwh;
    s.dhwPeak        = dhwPeakKwh;
    s.dhwOffPeak     = dhwOffPeakKwh;
    s.defrostPeak    = defrostPeakKwh;
    s.defrostOffPeak = defrostOffPeakKwh;
    s.standbyPeak    = standbyPeakKwh;
    s.standbyOffPeak = standbyOffPeakKwh;
    s.bucket         = lastBucket;
    if (!cfgPtr) {
        s.todayPence   = 0;
        s.rateNowPence = 0;
        return s;
    }
    s.todayPence   = dailyPence(peakKwhToday, offPeakKwhToday,
                                cfgPtr->tariffPeakPence,
                                cfgPtr->tariffOffPeakPence);
    s.rateNowPence = rateAtEpoch(time(nullptr), *cfgPtr);
    return s;
}

}   // namespace energy_cost
