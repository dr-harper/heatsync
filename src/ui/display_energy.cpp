#include "src/ui/display_energy.h"
#include "src/ui/display.h"
#include "src/core/features.h"

#if HEATSYNC_HAS_DISPLAY

#include "src/ha/live_state.h"
#include "src/ha/mqtt_client.h"
#include "src/diag/heap_watch.h"
#include "src/energy/cost.h"
#include "src/net/carbon.h"
#include "src/nasa/protocol.h"
#include "config.h"

#include <Arduino.h>
#include <WiFi.h>
#include <cmath>
#include <cstdio>
#include <cstring>

extern HvacConfig hvacConfig;

namespace display {
namespace energy {

namespace {

constexpr uint16_t COLOR_BLACK   = 0x0000;
constexpr uint16_t COLOR_WHITE   = 0xFFFF;
constexpr uint16_t COLOR_DIM     = 0x8410;
constexpr uint16_t COLOR_GREEN   = 0x07E0;
constexpr uint16_t COLOR_AMBER   = 0xFD20;
constexpr uint16_t COLOR_RED     = 0xF800;
constexpr uint16_t COLOR_CYAN    = 0x07FF;
constexpr uint16_t COLOR_ORANGE  = 0xFB00;
constexpr uint16_t COLOR_YELLOW  = 0xFFE0;

// Find first outdoor address (where powerW is published). Falls
// back to first indoor — some Samsung firmwares publish on a
// different address.
std::string findOutdoorOrIndoor() {
    using esphome::samsung_ac::AddressType;
    using esphome::samsung_ac::get_address_type;
    std::string fallback;
    for (const auto &a : liveAddresses()) {
        if (a.size() == 2) continue;
        AddressType t = get_address_type(a);
        if (t == AddressType::Outdoor) return a;
        if (t == AddressType::Indoor && fallback.empty()) fallback = a;
    }
    return fallback;
}

// Colour the carbon-intensity number by UK national-grid bands.
// <100 g = very low, <200 g = low, <300 g = moderate, >=300 g = high.
uint16_t carbonColor(uint16_t gco2) {
    if (gco2 == 0)      return COLOR_DIM;
    if (gco2 < 100)     return COLOR_GREEN;
    if (gco2 < 200)     return COLOR_YELLOW;
    if (gco2 < 300)     return COLOR_AMBER;
    return COLOR_RED;
}

struct Snapshot {
    bool   havePower;
    int    powerW;             // hashed at 50W grain — fine for display
    bool   haveEnergyCost;
    int    todayPenceX10;      // 10× pence → captures 0.1p resolution
    int    rateNowPenceX10;
    char   bucket;             // 'P', 'O', '-'  (peak / off-peak / unknown)
    bool   haveCarbon;
    uint16_t carbonG;
    uint8_t headline;          // displayHeadlineEnergy choice
    bool   wifi;
    bool   mqtt;
    bool   heapWarn;
};

Snapshot capture() {
    Snapshot s = {};
    s.wifi     = (WiFi.status() == WL_CONNECTED);
    s.mqtt     = mqtt::isConnected();
    s.heapWarn = heapWatch::isLowHeapWarned();

    // Instant power
    std::string addr = findOutdoorOrIndoor();
    if (!addr.empty()) {
        const LiveDeviceState *st = liveStateGet(addr);
        if (st && !std::isnan(st->powerW)) {
            s.havePower = true;
            s.powerW    = ((int)st->powerW / 50) * 50;   // 50W hash grain
        }
    }

    // Today's £ + tariff slot
    energy_cost::Snapshot es = energy_cost::snapshot();
    s.haveEnergyCost = true;
    s.todayPenceX10  = (int)(es.todayPence * 10.0f);
    s.rateNowPenceX10 = std::isnan(es.rateNowPence)
                          ? INT32_MIN
                          : (int)(es.rateNowPence * 10.0f);
    if (es.bucket && es.bucket[0]) {
        // first letter is enough — 'p' / 'o' / '-'
        s.bucket = es.bucket[0];
    } else {
        s.bucket = '-';
    }

    // Carbon (optional — only show when configured + fetched)
    const CarbonCache *c = carbonGet();
    if (c && c->valid && c->enabled) {
        s.haveCarbon = true;
        s.carbonG    = c->currentG;
    }

    s.headline = hvacConfig.displayHeadlineEnergy;
    return s;
}

void renderStatusPixels(const Snapshot &s) {
    const int w = display::width();
    const int top = 4;
    const int size = 8;
    const int gap = 2;
    const int xWifi = w - size - 4;
    const int xMqtt = xWifi - (size + gap);
    const int xHeap = xMqtt - (size + gap);
    display::fillRect(xWifi, top, size, size, s.wifi ? COLOR_GREEN : COLOR_DIM);
    display::fillRect(xMqtt, top, size, size, s.mqtt ? COLOR_GREEN : COLOR_DIM);
    if (s.heapWarn) {
        display::fillRect(xHeap, top, size, size, COLOR_AMBER);
    }
}

} // namespace

uint32_t contentHash() {
    Snapshot s = capture();
    uint32_t h = 0x811C9DC5u;
    const uint8_t *p = reinterpret_cast<const uint8_t *>(&s);
    for (size_t i = 0; i < sizeof(Snapshot); ++i) { h ^= p[i]; h *= 0x01000193u; }
    return h;
}

void render() {
    Snapshot s = capture();
    display::fillScreen(COLOR_BLACK);
    const int w = display::width();

    // Page label.
    display::drawCenteredText("ENERGY", w / 2, 8, COLOR_DIM, 1);

    // Headline: user-selected. Default = instant kW; alternatives
    // are today's £ (config 1) and today's kWh (config 2). Each
    // choice gets a tiny label above and the big number at size 3.
    char headlineBuf[16];
    const char *headlineLabel = "POWER";
    switch (hvacConfig.displayHeadlineEnergy) {
        case 1: {  // today's £ as headline
            headlineLabel = "TODAY";
            if (s.haveEnergyCost) {
                snprintf(headlineBuf, sizeof(headlineBuf), "£%.2f",
                         s.todayPenceX10 / 1000.0f);
            } else {
                snprintf(headlineBuf, sizeof(headlineBuf), "£--");
            }
            break;
        }
        case 2: {  // today's kWh as headline
            headlineLabel = "TODAY";
            // todayPence (× 10 here) ÷ rateNowPence approximates the
            // kWh consumed at the current rate. Better: pull
            // peakKwh + offPeakKwh from the snapshot. Use the sum.
            energy_cost::Snapshot es = energy_cost::snapshot();
            const double kwh = es.peakKwh + es.offPeakKwh;
            snprintf(headlineBuf, sizeof(headlineBuf), "%.1fkWh",
                     (float)kwh);
            break;
        }
        case 0:
        default: {  // instant power kW
            headlineLabel = "POWER";
            if (s.havePower) {
                snprintf(headlineBuf, sizeof(headlineBuf), "%.1fkW",
                         s.powerW / 1000.0f);
            } else {
                snprintf(headlineBuf, sizeof(headlineBuf), "--kW");
            }
            break;
        }
    }
    display::drawCenteredText(headlineLabel, w / 2, 14, COLOR_DIM, 1);
    display::drawCenteredText(headlineBuf,   w / 2, 42, COLOR_WHITE, 3);

    // Secondary line — always shows today's £ when configured,
    // since it's the most-asked-for context value. Skipped if the
    // headline already IS today's £.
    if (hvacConfig.displayHeadlineEnergy != 1 && s.haveEnergyCost) {
        char poundBuf[16];
        snprintf(poundBuf, sizeof(poundBuf), "£%.2f today",
                 s.todayPenceX10 / 1000.0f);
        display::drawCenteredText(poundBuf, w / 2, 72, COLOR_CYAN, 2);
    } else if (hvacConfig.displayHeadlineEnergy == 1 && s.havePower) {
        // When today's £ is the headline, show instant power as the
        // secondary — flips the relationship cleanly.
        char kwBuf[12];
        snprintf(kwBuf, sizeof(kwBuf), "%.1f kW", s.powerW / 1000.0f);
        display::drawCenteredText(kwBuf, w / 2, 72, COLOR_CYAN, 2);
    }

    // Bottom row: carbon + current tariff rate. Carbon colour by
    // UK national-grid band. Rate prefix "p" = peak, "o" = off-peak,
    // dim grey otherwise.
    char bottom[28];
    bool hasRate = (s.rateNowPenceX10 != INT32_MIN);
    if (s.haveCarbon && hasRate) {
        // Two columns: carbon left half (its own colour), tariff right
        // half (dim). We'd ideally draw two strings; size-1 fits both.
        // Render via two drawCenteredText calls at x = w/4 and 3w/4.
        char cBuf[10], rBuf[12];
        snprintf(cBuf, sizeof(cBuf), "%ug", (unsigned)s.carbonG);
        snprintf(rBuf, sizeof(rBuf), "%.1fp", s.rateNowPenceX10 / 10.0f);
        display::drawCenteredText(cBuf, w / 4,     100,
                                  carbonColor(s.carbonG), 1);
        display::drawCenteredText(rBuf, (3 * w) / 4, 100, COLOR_DIM, 1);
        bottom[0] = '\0';   // already drawn
    } else if (s.haveCarbon) {
        snprintf(bottom, sizeof(bottom), "%ug CO2", (unsigned)s.carbonG);
        display::drawCenteredText(bottom, w / 2, 100,
                                  carbonColor(s.carbonG), 1);
    } else if (hasRate) {
        snprintf(bottom, sizeof(bottom), "%.1fp/kWh",
                 s.rateNowPenceX10 / 10.0f);
        display::drawCenteredText(bottom, w / 2, 100, COLOR_DIM, 1);
    }

    renderStatusPixels(s);
}

} // namespace energy
} // namespace display

#else  // HEATSYNC_HAS_DISPLAY

namespace display {
namespace energy {
uint32_t contentHash() { return 0; }
void     render()      {}
} // namespace energy
} // namespace display

#endif
