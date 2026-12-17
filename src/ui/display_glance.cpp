#include "src/ui/display_glance.h"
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
namespace glance {

namespace {

// 16-bit 565 colour palette — mirrors display_state.cpp. Centralise
// later if a third file needs them.
constexpr uint16_t COLOR_BLACK   = 0x0000;
constexpr uint16_t COLOR_WHITE   = 0xFFFF;
constexpr uint16_t COLOR_DIM     = 0x8410;   // 50% grey
constexpr uint16_t COLOR_GREEN   = 0x07E0;
constexpr uint16_t COLOR_AMBER   = 0xFD20;
constexpr uint16_t COLOR_RED     = 0xF800;
constexpr uint16_t COLOR_BLUE    = 0x041F;
constexpr uint16_t COLOR_ORANGE  = 0xFB00;

// Find the first indoor unit address we've seen on the bus. Same
// pattern as room_temp_injector.cpp::resolveTarget(). Returns empty
// when nothing is registered yet (boot-time pre-bus-decode state).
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

// Mode → short display string. Limited to ~7 chars so it fits at
// text size 2 on a 128 px panel (size 2 = 12 px wide → 10 chars max).
const char *modeLabel(esphome::samsung_ac::Mode m) {
    using esphome::samsung_ac::Mode;
    switch (m) {
        case Mode::Heat:    return "HEATING";
        case Mode::Cool:    return "COOLING";
        case Mode::Auto:    return "AUTO";
        case Mode::Dry:     return "DRY";
        case Mode::Fan:     return "FAN";
        case Mode::Unknown: return "—";
    }
    return "?";
}

// Mode → semantic colour (ADR-009 "colour by semantic, not
// decoration"). Heat = orange/red, Cool = blue, others = neutral.
uint16_t modeColor(esphome::samsung_ac::Mode m, bool powerOn) {
    if (!powerOn) return COLOR_DIM;
    using esphome::samsung_ac::Mode;
    switch (m) {
        case Mode::Heat: return COLOR_ORANGE;
        case Mode::Cool: return COLOR_BLUE;
        default:         return COLOR_WHITE;
    }
}

struct Snapshot {
    bool   hasIndoor;
    bool   power;
    int    mode;            // cast from Mode for hashing
    int    roomTempCenti;   // ×100 so the hash catches 0.1° changes
    int    flowTargetCenti;
    int    flowActualCenti;
    int    outdoorTempCenti;
    int    powerW;          // already W; round to 100 W for hash
    uint8_t headline;       // displayHeadlineGlance choice (cfg)
    bool   wifi;
    bool   mqtt;
    bool   heapWarn;
};

Snapshot capture() {
    Snapshot s = {};
    s.wifi     = (WiFi.status() == WL_CONNECTED);
    s.mqtt     = mqtt::isConnected();
    s.heapWarn = heapWatch::isLowHeapWarned();

    std::string addr = findIndoorAddress();
    if (addr.empty()) {
        s.hasIndoor = false;
        return s;
    }
    const LiveDeviceState *st = liveStateGet(addr);
    if (!st) {
        s.hasIndoor = false;
        return s;
    }

    s.hasIndoor        = true;
    s.power            = st->powerSet ? st->power : false;
    s.mode             = static_cast<int>(st->mode);
    s.roomTempCenti    = std::isnan(st->roomTemp)
                           ? INT32_MIN
                           : (int)(st->roomTemp * 100.0f);
    s.flowTargetCenti  = std::isnan(st->flowTarget)
                           ? INT32_MIN
                           : (int)(st->flowTarget * 100.0f);
    s.flowActualCenti  = std::isnan(st->flowActual)
                           ? INT32_MIN
                           : (int)(st->flowActual * 100.0f);
    s.outdoorTempCenti = std::isnan(st->outdoorTemp)
                           ? INT32_MIN
                           : (int)(st->outdoorTemp * 100.0f);
    s.powerW           = std::isnan(st->powerW)
                           ? INT32_MIN
                           : ((int)st->powerW / 100) * 100;
    s.headline         = hvacConfig.displayHeadlineGlance;
    return s;
}

// Maps the displayHeadlineGlance config value to (label, centiTemp).
// Returns a 4-char-or-less label that pairs with the temperature
// value in the headline, plus the value itself. Falls back to room
// temp when the chosen value isn't available (NAN).
struct HeadlineChoice {
    const char *label;   // tiny prefix shown above the big number
    int         centi;   // ×100 °C, INT32_MIN = not available
};
HeadlineChoice resolveHeadline(const Snapshot &s) {
    switch (s.headline) {
        case 1: return {"FLOW",    s.flowTargetCenti};   // flow target
        case 2: return {"FLOW",    s.flowActualCenti};   // flow actual
        case 3: return {"OUTDOOR", s.outdoorTempCenti};
        case 0:
        default: return {"ROOM",   s.roomTempCenti};
    }
}

// Render the 3 status pixels in the top-right corner. ADR-009
// reserves this region for peripheral awareness — same affordance
// as the macOS menu bar. Each pixel is 8×8, gap 2 px, anchored
// from the right edge.
void renderStatusPixels(const Snapshot &s) {
    const int w = display::width();
    const int top = 4;
    const int size = 8;
    const int gap = 2;
    // Three indicators, rightmost = WiFi (most-glanced).
    // Order right-to-left so they sit in the corner predictably.
    const int xWifi = w - size - 4;
    const int xMqtt = xWifi - (size + gap);
    const int xHeap = xMqtt - (size + gap);

    display::fillRect(xWifi, top, size, size,
                      s.wifi ? COLOR_GREEN : COLOR_DIM);
    display::fillRect(xMqtt, top, size, size,
                      s.mqtt ? COLOR_GREEN : COLOR_DIM);
    // Heap-LOW pixel is amber when warned, otherwise empty (black) —
    // unlike the others, "all good" is no pixel rather than a dim
    // pixel, because most users will never see it light.
    if (s.heapWarn) {
        display::fillRect(xHeap, top, size, size, COLOR_AMBER);
    }
}

void renderNoBus() {
    display::fillScreen(COLOR_BLACK);
    const int cx = display::width()  / 2;
    const int cy = display::height() / 2;
    display::drawCenteredText("Waiting", cx, cy - 8, COLOR_DIM, 2);
    display::drawCenteredText("for bus", cx, cy + 12, COLOR_DIM, 2);
}

} // namespace

uint32_t contentHash() {
    Snapshot s = capture();
    // FNV-1a-ish accumulation over the snapshot fields. Doesn't need
    // to be cryptographic — just stable per (state) and fast.
    uint32_t h = 0x811C9DC5u;
    const uint8_t *p = reinterpret_cast<const uint8_t *>(&s);
    for (size_t i = 0; i < sizeof(Snapshot); ++i) {
        h ^= p[i];
        h *= 0x01000193u;
    }
    return h;
}

void render() {
    Snapshot s = capture();
    if (!s.hasIndoor) {
        renderNoBus();
        renderStatusPixels(s);
        return;
    }

    display::fillScreen(COLOR_BLACK);

    const int w = display::width();

    // Headline: user-selected value (room temp by default; flow
    // target / flow actual / outdoor are alternatives per the
    // displayHeadlineGlance config). The small "ROOM" / "FLOW" /
    // "OUTDOOR" label disambiguates when the user has chosen
    // something other than the default.
    HeadlineChoice hc = resolveHeadline(s);
    display::drawCenteredText(hc.label, w / 2, 14, COLOR_DIM, 1);
    char buf[16];
    if (hc.centi == INT32_MIN) {
        snprintf(buf, sizeof(buf), "--.- C");
    } else {
        snprintf(buf, sizeof(buf), "%.1fC", hc.centi / 100.0f);
    }
    display::drawCenteredText(buf, w / 2, 42, COLOR_WHITE, 3);

    // Mode line: size 2, semantic colour. y=72.
    using esphome::samsung_ac::Mode;
    const Mode m = static_cast<Mode>(s.mode);
    const char *modeStr = s.power ? modeLabel(m) : "OFF";
    const uint16_t modeC = modeColor(m, s.power);
    display::drawCenteredText(modeStr, w / 2, 72, modeC, 2);

    // Secondary line: "→38C  ·  1.2 kW" at size 1. y=98.
    char secondary[24];
    char flow[12], kw[12];
    if (s.flowTargetCenti == INT32_MIN) {
        snprintf(flow, sizeof(flow), "--C");
    } else {
        snprintf(flow, sizeof(flow), "%dC",
                 (int)(s.flowTargetCenti / 100));
    }
    if (s.powerW == INT32_MIN) {
        snprintf(kw, sizeof(kw), "--kW");
    } else {
        snprintf(kw, sizeof(kw), "%.1fkW", s.powerW / 1000.0f);
    }
    snprintf(secondary, sizeof(secondary), ">%s  %s", flow, kw);
    display::drawCenteredText(secondary, w / 2, 98, COLOR_DIM, 1);

    // Status pixels last so they sit on top of any prior fill.
    renderStatusPixels(s);
}

} // namespace glance
} // namespace display

#else  // HEATSYNC_HAS_DISPLAY

namespace display {
namespace glance {
uint32_t contentHash() { return 0; }
void     render()      {}
} // namespace glance
} // namespace display

#endif
