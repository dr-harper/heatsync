#include "src/ui/display_dhw.h"
#include "src/ui/display.h"
#include "src/core/features.h"

#if HEATSYNC_HAS_DISPLAY

#include "src/ha/live_state.h"
#include "src/ha/mqtt_client.h"
#include "src/diag/heap_watch.h"
#include "src/nasa/protocol.h"
#include "config.h"

#include <Arduino.h>
#include <WiFi.h>
#include <cmath>
#include <cstdio>
#include <cstring>

extern HvacConfig hvacConfig;

namespace display {
namespace dhw {

namespace {

constexpr uint16_t COLOR_BLACK   = 0x0000;
constexpr uint16_t COLOR_WHITE   = 0xFFFF;
constexpr uint16_t COLOR_DIM     = 0x8410;
constexpr uint16_t COLOR_GREEN   = 0x07E0;
constexpr uint16_t COLOR_AMBER   = 0xFD20;
constexpr uint16_t COLOR_RED     = 0xF800;
constexpr uint16_t COLOR_CYAN    = 0x07FF;
constexpr uint16_t COLOR_ORANGE  = 0xFB00;

std::string findIndoorAddress() {
    for (const auto &a : liveAddresses()) {
        if (esphome::samsung_ac::get_address_type(a) ==
            esphome::samsung_ac::AddressType::Indoor &&
            a.size() != 2) {
            return a;
        }
    }
    return "";
}

const char *modeLabel(esphome::samsung_ac::WaterHeaterMode m) {
    using esphome::samsung_ac::WaterHeaterMode;
    switch (m) {
        case WaterHeaterMode::Eco:      return "ECO";
        case WaterHeaterMode::Standard: return "STD";
        case WaterHeaterMode::Power:    return "POWER";
        case WaterHeaterMode::Force:    return "FORCE";
        case WaterHeaterMode::Unknown:  return "-";
    }
    return "?";
}

// Mode colour. ECO is green (efficient), Power/Force amber/red
// (high-energy modes), Standard neutral white.
uint16_t modeColor(esphome::samsung_ac::WaterHeaterMode m, bool on) {
    if (!on) return COLOR_DIM;
    using esphome::samsung_ac::WaterHeaterMode;
    switch (m) {
        case WaterHeaterMode::Eco:      return COLOR_GREEN;
        case WaterHeaterMode::Standard: return COLOR_WHITE;
        case WaterHeaterMode::Power:    return COLOR_ORANGE;
        case WaterHeaterMode::Force:    return COLOR_RED;
        default:                        return COLOR_WHITE;
    }
}

struct Snapshot {
    bool    hasIndoor;
    bool    power;
    int     mode;
    int     tankTempCenti;
    int     targetCenti;
    uint8_t headline;       // displayHeadlineDhw config
    bool    wifi;
    bool    mqtt;
    bool    heapWarn;
};

Snapshot capture() {
    Snapshot s = {};
    s.wifi     = (WiFi.status() == WL_CONNECTED);
    s.mqtt     = mqtt::isConnected();
    s.heapWarn = heapWatch::isLowHeapWarned();

    std::string addr = findIndoorAddress();
    if (addr.empty()) { s.hasIndoor = false; return s; }
    const LiveDeviceState *st = liveStateGet(addr);
    if (!st) { s.hasIndoor = false; return s; }

    s.hasIndoor     = true;
    s.power         = st->dhwPowerSet ? st->dhwPower : false;
    s.mode          = static_cast<int>(st->dhwMode);
    s.tankTempCenti = std::isnan(st->tankTemp)  ? INT32_MIN
                                                : (int)(st->tankTemp * 100.0f);
    s.targetCenti   = std::isnan(st->dhwTarget) ? INT32_MIN
                                                : (int)(st->dhwTarget * 100.0f);
    s.headline      = hvacConfig.displayHeadlineDhw;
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

void renderNoData() {
    display::fillScreen(COLOR_BLACK);
    const int cx = display::width()  / 2;
    const int cy = display::height() / 2;
    display::drawCenteredText("Waiting", cx, cy - 8,  COLOR_DIM, 2);
    display::drawCenteredText("for tank", cx, cy + 12, COLOR_DIM, 2);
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
    if (!s.hasIndoor || s.tankTempCenti == INT32_MIN) {
        renderNoData();
        renderStatusPixels(s);
        return;
    }

    display::fillScreen(COLOR_BLACK);
    const int w = display::width();

    // Page label (matches Glance + System: small top-of-page tag).
    display::drawCenteredText("HOT WATER", w / 2, 8, COLOR_DIM, 1);

    // Headline value — user choice: tank temp (default) or target.
    int headlineCenti = s.tankTempCenti;
    const char *headlineHint = "TANK";
    if (s.headline == 1) {
        headlineCenti = s.targetCenti;
        headlineHint  = "TARGET";
    }
    display::drawCenteredText(headlineHint, w / 2, 18, COLOR_DIM, 1);
    char tempBuf[12];
    if (headlineCenti == INT32_MIN) {
        snprintf(tempBuf, sizeof(tempBuf), "--C");
    } else {
        snprintf(tempBuf, sizeof(tempBuf), "%.0fC", headlineCenti / 100.0f);
    }
    display::drawCenteredText(tempBuf, w / 2, 42, COLOR_CYAN, 3);

    // Mode badge: size 2, semantic colour.
    using esphome::samsung_ac::WaterHeaterMode;
    const WaterHeaterMode m = static_cast<WaterHeaterMode>(s.mode);
    const char *modeStr = s.power ? modeLabel(m) : "OFF";
    const uint16_t modeC = modeColor(m, s.power);
    display::drawCenteredText(modeStr, w / 2, 72, modeC, 2);

    // Secondary line: target temp. "→48C" style — matches Glance's
    // ">38C" flow-target convention so paging between Glance and DHW
    // reads consistently.
    char secondary[20];
    if (s.targetCenti == INT32_MIN) {
        snprintf(secondary, sizeof(secondary), "tgt --");
    } else {
        snprintf(secondary, sizeof(secondary), "tgt %dC",
                 (int)(s.targetCenti / 100));
    }
    display::drawCenteredText(secondary, w / 2, 98, COLOR_DIM, 1);

    renderStatusPixels(s);
}

} // namespace dhw
} // namespace display

#else  // HEATSYNC_HAS_DISPLAY

namespace display {
namespace dhw {
uint32_t contentHash() { return 0; }
void     render()      {}
} // namespace dhw
} // namespace display

#endif
