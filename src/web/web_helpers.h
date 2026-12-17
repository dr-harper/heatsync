#ifndef HEATSYNC_WEB_HELPERS_H
#define HEATSYNC_WEB_HELPERS_H

#include <WebServer.h>
#include <stdint.h>

class HaBridge;
struct DailyEnergyHistory;

// Shared HTTP plumbing — extern references to bits that used to live
// as file-statics in web_server.cpp. Exposed for route-group files
// under src/web/routes/<page>.cpp so they can register routes + emit
// responses without re-implementing every utility.
//
// Phase C.1 (2026-05-29) extracted page HTML + JS + serve handlers
// out of web_server.cpp into routes/. Each route file includes this
// header to access the server singleton + the shared response
// helpers + the auth gate.

// The single WebServer instance — bound to port 80 at sketch start.
extern WebServer server;

// Cookie-based auth check used by every authenticated endpoint.
// Returns true if the request carries a valid session cookie; sends
// a 302 → /login (and returns false) otherwise.
bool requireAuth();

// Send a gzipped HTML payload from PROGMEM with the right headers.
// Code defaults to 200; pass 404 / 500 etc. for error pages.
void sendHtml(const uint8_t *gz, size_t gzLen, int code = 200);

// Send a gzipped JavaScript payload from PROGMEM. Used by every
// `/<page>.js` route lambda.
void serveGzippedJs(const uint8_t *data, size_t len);

// The HaBridge instance, set during setupWebServer(). Routes that
// need to publish over the bus (writes, FSV reads, register probes)
// fetch it via this getter rather than each carrying its own static
// pointer. Returns nullptr until web setup has run — handlers must
// null-check before dereferencing.
HaBridge *getHaBridge();

// 30-day daily-energy ring (loaded lazily from NVS by whichever
// route first calls this getter, kept fresh by the daily midnight
// tick in web_server.cpp). Read-only reference for consumer routes
// that summarise across days (monthly / annual totals). Same
// pointer for the lifetime of the sketch — safe to cache.
const DailyEnergyHistory &getDailyEnergyHistory();

#endif   // HEATSYNC_WEB_HELPERS_H
