#include "src/ui/display_system.h"
#include "src/ui/display.h"
#include "src/core/features.h"

#if HEATSYNC_HAS_DISPLAY

#include "src/build/version.h"        // FW_VERSION

#include <Arduino.h>
#include <WiFi.h>
#include <cstdio>
#include <cstring>

namespace display {
namespace system_page {

namespace {

constexpr uint16_t COLOR_BLACK   = 0x0000;
constexpr uint16_t COLOR_WHITE   = 0xFFFF;
constexpr uint16_t COLOR_DIM     = 0x8410;
constexpr uint16_t COLOR_GREEN   = 0x07E0;
constexpr uint16_t COLOR_CYAN    = 0x07FF;

struct Snapshot {
    bool     wifiConnected;
    uint32_t ipPacked;        // little-endian uint32 of the IPv4
    int      rssi;            // dBm, only meaningful when connected
    uint32_t uptimeMin;       // millis / 60000, hashed
};

Snapshot capture() {
    Snapshot s = {};
    s.wifiConnected = (WiFi.status() == WL_CONNECTED);
    if (s.wifiConnected) {
        s.ipPacked = (uint32_t)WiFi.localIP();
        s.rssi     = WiFi.RSSI();
    }
    // Round to whole minutes for the hash — second-resolution uptime
    // would force a redraw every second, defeating the cap.
    s.uptimeMin = millis() / 60000;
    return s;
}

// Format an uptime in millis as "<d>d <h>h <m>m" — same convention
// as /api/status. Keeps the screen text consistent with the web UI.
void formatUptime(uint32_t ms, char *buf, size_t cap) {
    uint32_t total = ms / 1000;
    uint32_t d = total / 86400;
    uint32_t h = (total % 86400) / 3600;
    uint32_t m = (total % 3600) / 60;
    if (d > 0) {
        snprintf(buf, cap, "%lud %luh %lum",
                 (unsigned long)d, (unsigned long)h, (unsigned long)m);
    } else if (h > 0) {
        snprintf(buf, cap, "%luh %lum", (unsigned long)h, (unsigned long)m);
    } else {
        snprintf(buf, cap, "%lum", (unsigned long)m);
    }
}

// Truncate a long FW version string ("0.9.1-72-ge43f51c-dirty") to
// the most operator-useful prefix. Stops at the SECOND dash, giving
// "0.9.1-72" — version + commit-distance, no SHA. The full string
// would overflow the 128 px panel at text size 1 when joined with
// the RSSI prefix; this short form fits with room to spare.
void shortenVersion(const char *src, char *dst, size_t cap) {
    size_t dashCount = 0;
    size_t i = 0;
    for (; src[i] && i < cap - 1; ++i) {
        if (src[i] == '-') {
            if (++dashCount == 2) break;   // stop after "0.9.1-72"
        }
    }
    if (i >= cap) i = cap - 1;
    memcpy(dst, src, i);
    dst[i] = '\0';
}

} // namespace

uint32_t contentHash() {
    Snapshot s = capture();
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
    display::fillScreen(COLOR_BLACK);

    const int w = display::width();

    // Small "IP" label above the address — replaces the previous
    // "SYSTEM" header. With IP forced to size 1 (size 2 overflows
    // the 128 px panel for typical RFC1918 addresses), the label
    // gives the cyan number its own context.
    display::drawCenteredText("IP", w / 2, 8, COLOR_DIM, 1);

    // IP address — at text size 1 so a full IPv4 ("192.168.1.226"
    // = 13 chars × 6 px = 78 px) fits comfortably with margin.
    // Cyan to differentiate from Glance's white headline (peripheral
    // cue while paging through the cycle).
    char ipBuf[20];
    if (s.wifiConnected) {
        IPAddress ip(s.ipPacked);
        snprintf(ipBuf, sizeof(ipBuf), "%u.%u.%u.%u",
                 ip[0], ip[1], ip[2], ip[3]);
    } else {
        snprintf(ipBuf, sizeof(ipBuf), "no wifi");
    }
    display::drawCenteredText(ipBuf, w / 2, 24, COLOR_CYAN, 1);

    // Uptime — now the largest element on the page (size 2). The
    // primary "is this device alive and stable?" signal at a glance.
    char upBuf[24];
    formatUptime(millis(), upBuf, sizeof(upBuf));
    display::drawCenteredText(upBuf, w / 2, 60, COLOR_WHITE, 2);

    // WiFi signal + FW version on one row, size 1 dim. "0.9.1-72"
    // (8 chars after shortenVersion's second-dash truncation) +
    // "-67dBm  " (8 chars) = 16 chars × 6 px = 96 px — fits with
    // 32 px headroom.
    char bottom[32];
    char shortFw[20];
    shortenVersion(FW_VERSION, shortFw, sizeof(shortFw));
    if (s.wifiConnected) {
        snprintf(bottom, sizeof(bottom), "%ddBm  %s",
                 s.rssi, shortFw);
    } else {
        snprintf(bottom, sizeof(bottom), "%s", shortFw);
    }
    display::drawCenteredText(bottom, w / 2, 100, COLOR_DIM, 1);
}

} // namespace system_page
} // namespace display

#else  // HEATSYNC_HAS_DISPLAY

namespace display {
namespace system_page {
uint32_t contentHash() { return 0; }
void     render()      {}
} // namespace system_page
} // namespace display

#endif
