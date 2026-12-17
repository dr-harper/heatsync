#ifndef EVENT_LOG_H
#define EVENT_LOG_H

#include <Arduino.h>

// Ring buffer of recent notable events, exposed via /api/events. Captures
// things that aren't already structured data (status / bus / mqtt) — e.g.
// "[bus] first packet at 12s", "[cmd] mode=heat from HA", "[wlo] write +1.5".
// Each Serial.printf call we care about for remote diagnosis also fires an
// evt(...) so the event lives on past Serial's volatility.

enum EvtLevel : uint8_t {
    EVT_INFO = 0,
    EVT_WARN = 1,
    EVT_ERROR = 2,
};

void evtLog(EvtLevel level, const char *fmt, ...) __attribute__((format(printf, 2, 3)));

#define EVT_I(fmt, ...) evtLog(EVT_INFO,  fmt, ##__VA_ARGS__)
#define EVT_W(fmt, ...) evtLog(EVT_WARN,  fmt, ##__VA_ARGS__)
#define EVT_E(fmt, ...) evtLog(EVT_ERROR, fmt, ##__VA_ARGS__)

// Time a (potentially) blocking call and log its duration. Logs at INFO
// for fast completions, WARN (persisted) for anything ≥2 s — those are
// the ones we care about for "what stalled the main loop?" diagnosis.
// Usage: EVT_TIMED("weather.fetch", { fetchForecast(); });
#define EVT_TIMED(tag, body) do { \
    uint32_t _evt_t0 = millis(); \
    do body while (0); \
    uint32_t _evt_dur = millis() - _evt_t0; \
    if (_evt_dur >= 2000) EVT_W("%s · %lu ms (slow)", tag, (unsigned long)_evt_dur); \
    else if (_evt_dur >= 200) EVT_I("%s · %lu ms", tag, (unsigned long)_evt_dur); \
} while (0)

struct EvtEntry {
    uint32_t tsMs;     // millis() at time of event
    EvtLevel level;
    char     msg[120]; // truncated if longer
};

void                  eventLogInit();
size_t                eventLogCount();
const EvtEntry *      eventLogAt(size_t i);   // i=0 is the OLDEST surviving entry

// Persistent ring — only WARN/ERROR events. Survives reboots via NVS.
// Capped at 16 entries to keep flash wear bounded (boot faults, OTA
// errors, schedule failures — rare in practice).
size_t                persistedEventCount();
const EvtEntry *      persistedEventAt(size_t i);

#endif // EVENT_LOG_H
