// Octopus Agile half-hourly price cache. See octopus_agile.h.

#include "src/net/octopus_agile.h"
#include "src/net/net_resource.h"
#include "src/hw/event_log.h"
#include <mbedtls/base64.h>
#include <time.h>

namespace octopus_agile {

namespace {

constexpr const char *OCTOPUS_HOST = "api.octopus.energy";
constexpr uint32_t REFRESH_OK_MS   = 30UL * 60UL * 1000UL;  // 30 min
constexpr uint32_t REFRESH_ERR_MS  = 5UL  * 60UL * 1000UL;  // 5 min after fail
constexpr uint32_t BOOT_QUIET_MS   = 60UL * 1000UL;          // 1-min boot guard

Cache cache;
uint32_t lastTickMs       = 0;
uint32_t lastAttemptMs    = 0;
bool     refreshRequested = false;

void setError(const char *fmt, ...) {
    va_list ap; va_start(ap, fmt);
    vsnprintf(cache.lastError, sizeof(cache.lastError), fmt, ap);
    va_end(ap);
}

// Compute UTC epoch from ISO8601 fields. Used so parsing the
// Octopus response gives us a UTC reference no matter what the
// device's current TZ is. (Arduino-ESP32 doesn't expose timegm.)
time_t utc_mktime(int year, int mon, int day, int hr, int min, int sec) {
    static const int cumDays[] = {0,31,59,90,120,151,181,212,243,273,304,334};
    int y = year;
    long days = (long)(y - 1970) * 365 + (y - 1969) / 4
              - (y - 1901) / 100 + (y - 1601) / 400;
    days += cumDays[mon - 1];
    bool leap = (y % 4 == 0 && y % 100 != 0) || (y % 400 == 0);
    if (mon > 2 && leap) days++;
    days += day - 1;
    return (time_t)(days * 86400L + hr * 3600L + min * 60L + sec);
}

// Parse "2026-05-26T22:00:00Z" → epoch. Returns 0 on failure (which
// the rate parser treats as "skip this entry").
uint32_t parseIso8601Utc(const char *s) {
    int y, mo, d, h, mi, se;
    if (sscanf(s, "%d-%d-%dT%d:%d:%dZ", &y, &mo, &d, &h, &mi, &se) != 6) return 0;
    if (mo < 1 || mo > 12 || d < 1 || d > 31) return 0;
    return (uint32_t)utc_mktime(y, mo, d, h, mi, se);
}

// Build a Basic-auth header value for the Octopus API. Same as the
// helper in octopus.cpp but inlined here so the modules stay
// cross-link-free.
String buildAgileAuth(const String &apiKey) {
    String basicSrc = apiKey + ":";
    unsigned char b64[96] = {0};
    size_t b64Len = 0;
    if (mbedtls_base64_encode(b64, sizeof(b64) - 1, &b64Len,
                              (const unsigned char *)basicSrc.c_str(),
                              basicSrc.length()) != 0) {
        return String();
    }
    return String("Basic ") + (const char *)b64;
}

// Stream-parse the half-hourly response. Walks the response in
// chunks via a rolling buffer, extracting each (valid_from,
// value_inc_vat) pair into a temp Slot[] without ever holding the
// whole 30-50 KB body in heap. Mirrors carbon.cpp::parseRegionalStream
// — same rolling-buffer + overlap pattern; only the key names differ.
//
// Each slot's JSON object looks like:
//   {"value_exc_vat":..,"value_inc_vat":N.NN,
//    "valid_from":"2026-…","valid_to":"2026-…"}
// — but the existing parser (and Octopus's documented order) puts
// valid_from before value_inc_vat. We mirror that: most recent
// "valid_from" seen wins, paired with the next "value_inc_vat"
// we hit. Anything that breaks the assumption (Octopus reorders
// the fields server-side) is rare and recoverable via the next
// refresh tick.
//
// Octopus returns newest-first; we accumulate into temp[] in input
// order and reverse on commit so cache.slots[] ends up oldest-first.
constexpr size_t SCAN_CHUNK_BYTES = 512;
constexpr size_t SCAN_OVERLAP     = 64;

bool parseRatesStream(Stream &stream, uint32_t deadlineMs) {
    Slot temp[MAX_SLOTS];
    uint16_t n = 0;
    char pendingFrom[24] = {0};

    char buf[SCAN_CHUNK_BYTES + SCAN_OVERLAP + 1] = {0};
    size_t buflen = 0;

    while (millis() < deadlineMs) {
        size_t cap = SCAN_CHUNK_BYTES + SCAN_OVERLAP - buflen;
        if (cap > 0) {
            int got = stream.readBytes(buf + buflen, cap);
            if (got > 0) {
                buflen += got;
            } else if (!stream.available()) {
                if (buflen == 0) break;
            } else {
                delay(5);
            }
        }

        size_t scanLimit = (buflen > SCAN_OVERLAP) ? buflen - SCAN_OVERLAP : buflen;
        size_t scanPos   = 0;

        while (scanPos < scanLimit) {
            if (buf[scanPos] != '"') { scanPos++; continue; }

            // "valid_from":"<ISO>"
            if (scanPos + 12 <= buflen &&
                memcmp(buf + scanPos, "\"valid_from\"", 12) == 0) {
                size_t p = scanPos + 12;
                while (p < buflen && (buf[p] == ' ' || buf[p] == ':' ||
                                      buf[p] == '\t')) p++;
                if (p < buflen && buf[p] == '"') {
                    p++;
                    size_t valStart = p;
                    while (p < buflen && buf[p] != '"') p++;
                    if (p < buflen) {
                        size_t len = p - valStart;
                        if (len > sizeof(pendingFrom) - 1)
                            len = sizeof(pendingFrom) - 1;
                        memcpy(pendingFrom, buf + valStart, len);
                        pendingFrom[len] = '\0';
                        scanPos = p + 1;
                        continue;
                    }
                }
                scanPos++; continue;
            }

            // "value_inc_vat":N.NN — pair with the most recent pendingFrom.
            if (n < MAX_SLOTS && scanPos + 15 <= buflen &&
                memcmp(buf + scanPos, "\"value_inc_vat\"", 15) == 0) {
                size_t p = scanPos + 15;
                while (p < buflen && (buf[p] == ' ' || buf[p] == ':' ||
                                      buf[p] == '\t')) p++;
                size_t start = p;
                if (p < buflen && (buf[p] == '-' || buf[p] == '+')) p++;
                while (p < buflen &&
                       ((buf[p] >= '0' && buf[p] <= '9') || buf[p] == '.')) p++;
                if (p > start && pendingFrom[0] != '\0') {
                    char numBuf[16];
                    size_t numLen = p - start;
                    if (numLen > sizeof(numBuf) - 1) numLen = sizeof(numBuf) - 1;
                    memcpy(numBuf, buf + start, numLen);
                    numBuf[numLen] = '\0';
                    float pence = atof(numBuf);
                    uint32_t ep = parseIso8601Utc(pendingFrom);
                    if (ep != 0) {
                        temp[n].epochStart = ep;
                        temp[n].pence      = pence;
                        n++;
                    }
                    pendingFrom[0] = '\0';   // consume the pairing
                }
                scanPos = p;
                continue;
            }

            scanPos++;
        }

        size_t keep = buflen - scanPos;
        if (scanPos > 0 && keep > 0) {
            memmove(buf, buf + scanPos, keep);
        }
        buflen = keep;

        if (n >= MAX_SLOTS) break;
        if (!stream.available() && buflen <= SCAN_OVERLAP) break;
    }

    if (n == 0) {
        setError("no rate slots parsed (streamed)");
        return false;
    }

    // Octopus returns newest-first; reverse into oldest-first on commit.
    cache.slotCount = n;
    for (uint16_t i = 0; i < n; i++) {
        cache.slots[i] = temp[n - 1 - i];
    }
    cache.valid           = true;
    cache.lastFetchEpoch  = (uint32_t)time(nullptr);
    cache.lastError[0]    = '\0';
    EVT_I("agile · %u slots cached (streamed, heap free=%u largest=%u)",
          (unsigned)n,
          (unsigned)ESP.getFreeHeap(), (unsigned)ESP.getMaxAllocHeap());
    return true;
}

// Build the standard-unit-rates URL from a tariff_code. The product
// slug is everything between "E-1R-" and the trailing "-<region>".
String ratesUrlFor(const char *tariffCode) {
    String tc(tariffCode);
    int firstDash  = tc.indexOf('-');
    int secondDash = tc.indexOf('-', firstDash + 1);
    int lastDash   = tc.lastIndexOf('-');
    if (firstDash < 0 || secondDash < 0 || lastDash < 0) return "";
    String slug = tc.substring(secondDash + 1, lastDash);
    return String("/v1/products/") + slug +
           "/electricity-tariffs/" + tc +
           "/standard-unit-rates/";
}

void doRefresh(HvacConfig *cfgPtr) {
    if (!cfgPtr || !cfgPtr->octopusHalfHourly ||
        cfgPtr->octopusTariffCode[0] == '\0' ||
        cfgPtr->octopusApiKey[0] == '\0') {
        // Misconfigured. Don't error-spam; quiet exit.
        return;
    }
    String path = ratesUrlFor(cfgPtr->octopusTariffCode);
    if (path.length() == 0) {
        setError("can't build rates URL from tariff_code");
        return;
    }
    String authHeader = buildAgileAuth(String(cfgPtr->octopusApiKey));
    if (authHeader.length() == 0) { setError("base64 encode failed"); return; }

    net_resource::FetchOpts opts{};
    opts.moduleName      = "agile";
    opts.host            = OCTOPUS_HOST;
    opts.userAgent       = "HeatSync/1.0 (agile)";
    opts.authHeader      = authHeader.c_str();
    // Stream-parse means the gate only has to protect TLS itself
    // (~35 KB for the two mbedTLS record buffers) plus the small
    // rolling scan buffer. 40 KB gives a comfortable margin —
    // matches carbon.cpp now that both modules stream.
    opts.minLargestBlock = 40 * 1024;
    opts.bodyTimeoutMs   = 15000;   // 30-50 KB body @ ~80 kbit/s ≈ 3-5 s
    opts.maxAttempts     = 1;

    auto res = net_resource::fetchStream(opts, path, parseRatesStream);
    if (!net_resource::resultIsOk(res)) {
        setError("fetch/parse failed (%s)", net_resource::resultString(res));
    }
}

}  // anonymous namespace

const Cache *get() { return &cache; }

void requestRefresh() { refreshRequested = true; }

void tick(HvacConfig *cfgPtr) {
    if (!cfgPtr) return;
    if (millis() < BOOT_QUIET_MS) return;
    uint32_t now = millis();
    // Throttle by 1 s for the cheap loop-call path. The real cadence
    // check is below — REFRESH_OK_MS / REFRESH_ERR_MS.
    if (now - lastTickMs < 1000) return;
    lastTickMs = now;

    if (!cfgPtr->octopusHalfHourly) return;   // nothing to fetch

    bool needRefresh = refreshRequested;
    if (!needRefresh) {
        uint32_t gate = cache.valid ? REFRESH_OK_MS : REFRESH_ERR_MS;
        if (lastAttemptMs == 0 || now - lastAttemptMs >= gate) {
            needRefresh = true;
        }
    }
    if (!needRefresh) return;

    refreshRequested = false;
    lastAttemptMs    = now;
    doRefresh(cfgPtr);
}

// Find the cheapest contiguous block of `slotCount` half-hours starting
// at or after `nowEpoch`. Returns nullptr if not enough future slots.
const Slot *cheapestBlock(uint32_t nowEpoch, uint8_t slotCount, float *outAvgPence) {
    if (!cache.valid) {
        if (outAvgPence) *outAvgPence = NAN;
        return nullptr;
    }
    return cheapestBlockOf(cache.slots, cache.slotCount,
                           nowEpoch, slotCount, outAvgPence);
}

}  // namespace octopus_agile
