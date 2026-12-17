#include "src/hw/event_log.h"
#include "src/diag/event_ring.h"
#include <Preferences.h>
#include <stdarg.h>

namespace {
constexpr size_t CAP = 80;
EvtEntry  buf[CAP];
size_t    head = 0;   // next write position
size_t    count = 0;

// Persistent ring — WARN/ERROR only. NVS-backed, restored on boot,
// rewritten on every WARN/ERROR (rare in practice). 16 entries × ~125
// bytes = ~2 KB blob. Worst case bounds flash wear at one write per
// alert event.
constexpr size_t      PCAP = 16;
constexpr const char *PNS  = "heatsync_ev";
EvtEntry  pbuf[PCAP];
uint8_t   phead  = 0;
uint8_t   pcount = 0;

void persistFlush() {
    Preferences p;
    if (!p.begin(PNS, false)) return;
    p.putUChar("head",  phead);
    p.putUChar("count", pcount);
    p.putBytes("buf",   pbuf, sizeof(pbuf));
    p.end();
}

void persistLoad() {
    Preferences p;
    if (!p.begin(PNS, true)) return;
    phead  = p.getUChar("head",  0);
    pcount = p.getUChar("count", 0);
    if (pcount > PCAP) pcount = PCAP;
    size_t got = p.getBytesLength("buf");
    if (got == sizeof(pbuf)) p.getBytes("buf", pbuf, sizeof(pbuf));
    p.end();
}
}   // namespace

void eventLogInit() {
    head = 0;
    count = 0;
    persistLoad();
}

void evtLog(EvtLevel level, const char *fmt, ...) {
    EvtEntry &e = buf[head];
    e.tsMs  = millis();
    e.level = level;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(e.msg, sizeof(e.msg), fmt, ap);
    va_end(ap);
    head = (head + 1) % CAP;
    if (count < CAP) count++;

    // 2026-06-16: also push to the PSRAM event ring so the last few
    // thousand events (including INFO) are available for debug via
    // /api/events. Safe before eventRing::setup() (no-op).
    eventRing::capture((uint8_t)level, e.tsMs, e.msg);

    // Persist anything notable. INFO is too chatty for NVS — load-comp
    // and schedule ticks both fire INFO multiple times per minute.
    if (level == EVT_WARN || level == EVT_ERROR) {
        pbuf[phead] = e;
        phead = (phead + 1) % PCAP;
        if (pcount < PCAP) pcount++;
        persistFlush();
    }

    // Echo to Serial so existing log monitoring keeps working.
    const char *tag = level == EVT_ERROR ? "[E]" :
                      level == EVT_WARN  ? "[W]" : "[I]";
    Serial.print(tag); Serial.print(' '); Serial.println(e.msg);
}

size_t eventLogCount() { return count; }

const EvtEntry *eventLogAt(size_t i) {
    if (i >= count) return nullptr;
    // i=0 → oldest. With ring buffer: oldest is at (head - count) mod CAP.
    size_t start = (head + CAP - count) % CAP;
    return &buf[(start + i) % CAP];
}

size_t persistedEventCount() { return pcount; }

const EvtEntry *persistedEventAt(size_t i) {
    if (i >= pcount) return nullptr;
    size_t start = (phead + PCAP - pcount) % PCAP;
    return &pbuf[(start + i) % PCAP];
}
