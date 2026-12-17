#include "src/web/routes/energy_monthly.h"
#include <ctime>
#include <cmath>
#include "src/web/web_helpers.h"
#include "src/core/persistence.h"    // DailyEnergyHistory shape
#include "config.h"                  // HvacConfig for tariff fields

// Access to the app config (tariff rates) — same pattern as
// bus_probe / cop / timeline routes: the file-static in web_server.cpp
// is reached via an extern from config.h scope.
extern HvacConfig hvacConfig;

namespace routes::energy_monthly {

// Days per month for a given year (Gregorian, leap-year aware).
static int daysInMonth(int year, int month) {
    static const int base[12] = { 31, 28, 31, 30, 31, 30,
                                  31, 31, 30, 31, 30, 31 };
    if (month == 2) {
        bool leap = (year % 4 == 0 && year % 100 != 0) || (year % 400 == 0);
        return leap ? 29 : 28;
    }
    return base[month - 1];
}

// Convert (year, day-of-year) into (month, day-of-month). Uses
// mktime's normalisation trick — set mday to yday+1 with mon=0 and
// let the library work out the calendar.
static void ydayToMonth(uint16_t year, uint16_t yday, int *outMonth) {
    struct tm t = {};
    t.tm_year = (int)year - 1900;
    t.tm_mon  = 0;
    t.tm_mday = (int)yday + 1;   // yday is 0-based, mday is 1-based
    mktime(&t);
    *outMonth = t.tm_mon + 1;    // return 1-12
}

// GET /api/energy/monthly — month-to-date and last-month totals.
// Pure derivation on the daily-energy ring and the flat tariff config.
// Response:
// {
//   "current":{"month":7,"year":2026,"daysElapsed":3,"daysTotal":31,
//              "kwhElec":12.5,"pence":350,"projectedPence":3612},
//   "lastMonth":{"month":6,"year":2026,"kwhElec":145.2,"pence":4056},
//   "ratePencePerKwh":28.0,
//   "note":"blended peak/off-peak avg — historic tariff split not stored"
// }
//
// Accuracy caveat: we don't persist the peak/off-peak split of
// historic days, so all conversions use the current tariff averaged
// over the day. Users on Octopus Agile will see this diverge from
// their smart-meter bill — the `note` field makes the assumption
// explicit for consumers.
static void handleEnergyMonthly() {
    if (!requireAuth()) return;

    const DailyEnergyHistory &hist = getDailyEnergyHistory();

    // Establish "today" in local time — we care about calendar month
    // boundaries as the user experiences them, not UTC.
    time_t nowSec = time(nullptr);
    if (nowSec < 24 * 3600) {
        // Clock hasn't been NTP'd yet — refuse rather than emit
        // garbage numbers that look authoritative.
        server.send(503, "application/json",
            "{\"error\":\"clock not synced yet\"}");
        return;
    }
    struct tm nowTm;
    localtime_r(&nowSec, &nowTm);
    int curMonth = nowTm.tm_mon + 1;   // 1-12
    int curYear  = nowTm.tm_year + 1900;
    int curMday  = nowTm.tm_mday;      // 1-31 = days elapsed inclusive
    int curDays  = daysInMonth(curYear, curMonth);

    // Last month, handling year rollover.
    int lastMonth = curMonth == 1 ? 12 : curMonth - 1;
    int lastYear  = curMonth == 1 ? curYear - 1 : curYear;

    // Effective rate — average of peak + off-peak on the assumption
    // heat-pump usage spans both. Not perfect but honest.
    float avgRate = 0.5f * (hvacConfig.tariffPeakPence +
                            hvacConfig.tariffOffPeakPence);

    // Walk the ring once, accumulating kWh per (year, month) bucket.
    // Only care about current + last for now; a future extension
    // could return a rolling N-month array.
    float curKwh = 0, lastKwh = 0;
    for (int i = 0; i < DAILY_ENERGY_DAYS; i++) {
        const DailyEnergyEntry &d = hist.days[i];
        if (d.yday == 0xFFFF) continue;
        int m = 0;
        ydayToMonth(d.year, d.yday, &m);
        if (d.year == curYear  && m == curMonth ) curKwh  += d.kwhElec;
        if (d.year == lastYear && m == lastMonth) lastKwh += d.kwhElec;
    }

    // Month-to-date pence + linear projection: (spent / days elapsed)
    // × days in month. A weather-aware or degree-day projection is a
    // clear follow-up.
    float curPence  = curKwh  * avgRate;
    float lastPence = lastKwh * avgRate;
    float projPence = curMday > 0
        ? curPence * ((float)curDays / (float)curMday)
        : 0.0f;

    char body[400];
    int n = snprintf(body, sizeof(body),
        "{\"current\":{"
        "\"month\":%d,\"year\":%d,"
        "\"daysElapsed\":%d,\"daysTotal\":%d,"
        "\"kwhElec\":%.2f,\"pence\":%.1f,\"projectedPence\":%.1f},"
        "\"lastMonth\":{"
        "\"month\":%d,\"year\":%d,"
        "\"kwhElec\":%.2f,\"pence\":%.1f},"
        "\"ratePencePerKwh\":%.1f,"
        "\"note\":\"blended peak/off-peak avg; historic tariff split not stored\"}",
        curMonth, curYear, curMday, curDays,
        (double)curKwh, (double)curPence, (double)projPence,
        lastMonth, lastYear,
        (double)lastKwh, (double)lastPence,
        (double)avgRate);
    if (n <= 0 || n >= (int)sizeof(body)) {
        server.send(500, "text/plain", "encode");
        return;
    }
    server.send(200, "application/json", body);
}

void registerRoutes(WebServer &server) {
    server.on("/api/energy/monthly", HTTP_GET, handleEnergyMonthly);
}

}   // namespace routes::energy_monthly
