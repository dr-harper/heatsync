// Octopus Energy account-based tariff auto-detection.
//
// Two HTTPS calls per lookup, both to api.octopus.energy:
//   1. GET /v1/accounts/{account}/ → returns the user's active
//      electricity agreement, including a `tariff_code` like
//      "E-1R-COSY-22-12-08-A" (E=electricity, 1R=single register,
//      COSY-22-12-08=product slug, A=regional letter).
//   2. GET /v1/products/{slug}/electricity-tariffs/{tariff_code}/
//      standard-unit-rates/ → returns the rate slabs. For static
//      time-of-use tariffs (Cosy, Go, Flux) there's one rate per
//      time-of-day band. For Agile / Tracker there are hundreds of
//      half-hourly rows — those products are detected by slug and
//      refused with a clear message (Phase 2 lands a separate
//      scheduler for them).
//
// Auth: HTTP Basic with the API key as username, empty password.
// Base64 of "<key>:" goes in the Authorization header.
//
// Hardcoded product → off-peak window mapping. Rationale: Octopus's
// API returns the times in UTC, but the windows are clock-time (which
// shifts under BST). Rather than try to back-compute clock-time from
// UTC at the moment of lookup, we use known per-product windows from
// Octopus's published tariff pages — these are stable enough to be
// load-bearing for the auto-detect convenience. The rates themselves
// are always fetched live so peak/off-peak £/kWh stay current.

#include "src/net/octopus.h"
#include "src/net/net_resource.h"
#include "src/util/json_scan.h"
#include "src/hw/event_log.h"
#include <mbedtls/base64.h>

namespace octopus {

namespace {

constexpr const char *OCTOPUS_HOST = "api.octopus.energy";

// Build a Basic-auth header value for the Octopus API.
// Octopus uses HTTP Basic with the API key as the username and an
// empty password — so we encode `<key>:` and prefix "Basic ".
String buildOctopusAuth(const String &apiKey) {
    String basicSrc = apiKey + ":";
    unsigned char b64[96] = {0};
    size_t b64Len = 0;
    int br = mbedtls_base64_encode(b64, sizeof(b64) - 1, &b64Len,
                                    (const unsigned char *)basicSrc.c_str(),
                                    basicSrc.length());
    if (br != 0) {
        EVT_W("octopus · base64 encode failed (rc=%d)", br);
        return String();
    }
    return String("Basic ") + (const char *)b64;
}

// Parse the tariff_code from the user's first active electricity
// agreement. Octopus accounts can have multiple properties + meter
// points + agreements; phase 1 takes the simple path of finding the
// first "tariff_code" in the response. Works for the overwhelming
// majority of single-property accounts.
//
// Expected response shape:
//   {"number":"A-12345678","properties":[{...,"electricity_meter_points":
//     [{...,"agreements":[{"tariff_code":"E-1R-COSY-22-12-08-A",...}]}]}]}
bool parseTariffCode(const String &body, char *outCode, size_t outLen) {
    String s = json_scan::stringField(body, "tariff_code");
    if (s.length() == 0) return false;
    strncpy(outCode, s.c_str(), outLen - 1);
    outCode[outLen - 1] = '\0';
    return true;
}

// Extract the product slug from a tariff_code.
//   "E-1R-COSY-22-12-08-A" → "COSY-22-12-08"
//   "E-1R-GO-VAR-22-10-14-A" → "GO-VAR-22-10-14"
// The regional letter (last char) varies per electricity region but
// the product slug is shared across regions.
bool extractProductSlug(const char *tariffCode, char *outSlug, size_t outLen) {
    String s(tariffCode);
    // Strip leading "E-1R-" / "E-2R-" / etc. Find third '-'.
    int firstDash = s.indexOf('-');
    if (firstDash < 0) return false;
    int secondDash = s.indexOf('-', firstDash + 1);
    if (secondDash < 0) return false;
    int afterPrefix = secondDash + 1;
    // Strip trailing regional letter: last '-' + single letter at end.
    int lastDash = s.lastIndexOf('-');
    if (lastDash <= afterPrefix) return false;
    // Sanity: the trailing segment should be 1 char (the region letter).
    if (s.length() - lastDash - 1 != 1) return false;
    String slug = s.substring(afterPrefix, lastDash);
    if (slug.length() == 0 || slug.length() >= outLen) return false;
    strncpy(outSlug, slug.c_str(), outLen - 1);
    outSlug[outLen - 1] = '\0';
    return true;
}

// Known product → off-peak window mapping. Times are clock-time (BST
// or GMT, whichever the user is in) as Octopus publishes them on the
// tariff pages. Slugs are matched by prefix so e.g. "COSY-22-12-08"
// and "COSY-23-07-01" both hit the COSY entry. New tariff versions
// rarely change the window structure — they bump the date suffix to
// refresh the rates.
struct ProductRule {
    const char     *prefix;
    const char     *displayName;
    bool            supported;   // false → refuse with explanation
    uint8_t         windowCount;
    ProposedWindow  windows[MAX_WINDOWS];
    const char     *refusalNote;
};

constexpr ProductRule PRODUCT_RULES[] = {
    { "COSY",   "Octopus Cosy",    true, 3,
        {{4, 7}, {13, 16}, {22, 0}}, nullptr },
    { "GO",     "Octopus Go",      true, 1,
        {{0, 5}, {0, 0}, {0, 0}}, nullptr },
    { "FLUX",   "Octopus Flux",    true, 1,
        {{2, 5}, {0, 0}, {0, 0}}, nullptr },
    { "INTELLI","Intelligent Octopus", true, 1,
        {{23, 6}, {0, 0}, {0, 0}}, nullptr },
    { "AGILE",  "Octopus Agile",   false, 0, {},
        "Agile uses half-hourly prices that change daily. The "
        "fixed-window scheduler can't model that — Phase 2 will "
        "add a dedicated Agile scheduler. Set windows manually for now." },
    { "TRACKER","Octopus Tracker", false, 0, {},
        "Tracker rates change every day with the wholesale market. "
        "The fixed-window scheduler can't model that. Set "
        "windows manually for now." },
};

// Find the matching rule for a slug. Returns nullptr if unknown.
const ProductRule *findRule(const char *slug) {
    for (const auto &r : PRODUCT_RULES) {
        size_t prefixLen = strlen(r.prefix);
        if (strncasecmp(slug, r.prefix, prefixLen) == 0) {
            // Boundary check: prefix must be followed by '-' or end of
            // string, otherwise "GO" would match "GOOSE" etc.
            char next = slug[prefixLen];
            if (next == '\0' || next == '-') return &r;
        }
    }
    return nullptr;
}

// Parse the standard-unit-rates response and pull out peak + off-peak
// prices. For two-rate tariffs we take min + max. For single-rate
// tariffs (which we shouldn't be reaching here anyway), both come out
// the same. Rates are value_inc_vat in pence/kWh.
//
// Response shape:
//   {"count":3,"results":[
//      {"value_exc_vat":7.13,"value_inc_vat":7.487,"valid_from":...,...},
//      ...
//   ]}
void parseRates(const String &body, float &outPeak, float &outOff) {
    outPeak = -1.0f;
    outOff  = 1e9f;
    int pos = 0;
    int safety = 0;
    while (safety++ < 200) {  // upper bound on slabs we'll walk
        float v = json_scan::floatField(body, "value_inc_vat", NAN, pos);
        if (std::isnan(v)) break;
        if (v > outPeak) outPeak = v;
        if (v < outOff)  outOff  = v;
        // Advance past this match.
        int k = body.indexOf("\"value_inc_vat\"", pos);
        if (k < 0) break;
        pos = k + 16;  // length of `"value_inc_vat"`
    }
    if (outPeak < 0 || outOff > 1e8) {
        outPeak = 0; outOff = 0;
    }
}

}  // anonymous namespace

LookupResult lookup(const String &apiKey, const String &accountNumber) {
    LookupResult r;
    if (apiKey.length() == 0 || accountNumber.length() == 0) {
        strncpy(r.errorMsg, "API key + account number required",
                sizeof(r.errorMsg) - 1);
        return r;
    }
    // Basic shape check — Octopus account numbers are "A-XXXXXXXX".
    // Catches typos before firing the HTTPS call.
    if (accountNumber.length() < 4 || accountNumber[0] != 'A' ||
        accountNumber[1] != '-') {
        snprintf(r.errorMsg, sizeof(r.errorMsg),
                 "Account number must look like A-XXXXXXXX (got '%s')",
                 accountNumber.c_str());
        return r;
    }

    // Step 1 — fetch account, extract tariff_code.
    String authHeader = buildOctopusAuth(apiKey);
    if (authHeader.length() == 0) {
        strncpy(r.errorMsg, "API key encode failed", sizeof(r.errorMsg) - 1);
        return r;
    }
    net_resource::FetchOpts opts{};
    opts.moduleName      = "octopus";
    opts.host            = OCTOPUS_HOST;
    opts.userAgent       = "HeatSync/1.0 (octopus-lookup)";
    opts.authHeader      = authHeader.c_str();
    opts.minLargestBlock = 35 * 1024;
    opts.maxAttempts     = 1;  // 401/403 won't recover via retry — fail fast

    int code = 0;
    String acctBody;
    net_resource::fetchString(opts, "/v1/accounts/" + accountNumber + "/",
                              acctBody, &code);
    if (code == 401 || code == 403) {
        strncpy(r.errorMsg, "API key rejected — generate a new one at "
                            "octopus.energy/dashboard/new/accounts/personal-details/api-access",
                sizeof(r.errorMsg) - 1);
        return r;
    }
    if (code == 404) {
        snprintf(r.errorMsg, sizeof(r.errorMsg),
                 "Account '%s' not found", accountNumber.c_str());
        return r;
    }
    if (code != 200 || acctBody.length() == 0) {
        snprintf(r.errorMsg, sizeof(r.errorMsg),
                 "Couldn't reach Octopus (code=%d) — check WiFi and try again",
                 code);
        return r;
    }

    char tariffCode[40] = {0};
    if (!parseTariffCode(acctBody, tariffCode, sizeof(tariffCode))) {
        strncpy(r.errorMsg, "No active electricity agreement on this account",
                sizeof(r.errorMsg) - 1);
        return r;
    }
    EVT_I("octopus · tariff_code='%s'", tariffCode);
    strncpy(r.tariffCode, tariffCode, sizeof(r.tariffCode) - 1);

    char slug[32] = {0};
    if (!extractProductSlug(tariffCode, slug, sizeof(slug))) {
        snprintf(r.errorMsg, sizeof(r.errorMsg),
                 "Couldn't parse tariff code '%s'", tariffCode);
        return r;
    }
    strncpy(r.productSlug, slug, sizeof(r.productSlug) - 1);

    const ProductRule *rule = findRule(slug);
    if (rule && !rule->supported) {
        // Half-hourly products (Agile, Tracker) — Phase 2 now handles
        // these via DHW schedule mode 4 (Agile), which reads from the
        // half-hourly price cache in octopus_agile.cpp. The lookup
        // succeeds with `halfHourly` set; caller persists the
        // tariff_code so the cache fetcher knows what to ask for.
        strncpy(r.tariffName, rule->displayName, sizeof(r.tariffName) - 1);
        r.halfHourly = true;
        r.ok         = true;
        // No off-peak windows to apply (the daily window picker can't
        // model half-hourly prices). Leave windowCount = 0 so
        // applyToConfig() clears the tariff windows on this branch.
        return r;
    }
    if (rule) {
        // Known supported tariff — use the curated windows.
        strncpy(r.tariffName, rule->displayName, sizeof(r.tariffName) - 1);
        r.windowCount = rule->windowCount;
        for (int i = 0; i < rule->windowCount && i < MAX_WINDOWS; i++) {
            r.windows[i] = rule->windows[i];
        }
    } else {
        // Unknown tariff — we'll inspect the rate response to decide
        // what to do. The slug becomes the display name as a fallback.
        strncpy(r.tariffName, slug, sizeof(r.tariffName) - 1);
    }

    // Step 2 — fetch unit rates. For known tariffs this populates the
    // peak/off-peak prices. For unknown tariffs the rate STRUCTURE
    // tells us whether it's flat-rate (single value) or a two-rate
    // time-of-use product — in the flat-rate case we surface "no
    // off-peak windows" which is the honest answer for legacy Octopus
    // accounts (Flexible Octopus, Standard Variable, etc.).
    String ratesPath = "/v1/products/" + String(slug) +
                       "/electricity-tariffs/" + String(tariffCode) +
                       "/standard-unit-rates/";
    String ratesBody;
    net_resource::fetchString(opts, ratesPath, ratesBody, &code);
    if (code == 200 && ratesBody.length() > 0) {
        parseRates(ratesBody, r.peakPence, r.offPeakPence);

        if (!rule) {
            // Unknown tariff path: decide based on rate structure.
            //  - peak == off-peak (within 0.5 p) → flat-rate, no windows
            //  - peak >  off-peak → two-rate, but without a curated
            //    windows table we can't safely auto-set (Octopus times
            //    are UTC and shift under BST). Tell the user what they
            //    have so they can set windows manually.
            float spread = r.peakPence - r.offPeakPence;
            if (spread < 0.5f) {
                snprintf(r.errorMsg, sizeof(r.errorMsg),
                    "Tariff '%s' is flat-rate at %.2fp/kWh — no off-peak "
                    "windows to set. You're already paying the same all day.",
                    slug, r.peakPence);
                return r;
            }
            snprintf(r.errorMsg, sizeof(r.errorMsg),
                "Tariff '%s' is two-rate (peak %.2fp / off %.2fp) but "
                "isn't in our window table. Set windows manually from "
                "your Octopus dashboard, or report this slug so we can "
                "add it.", slug, r.peakPence, r.offPeakPence);
            return r;
        }
    } else {
        // Non-fatal for known tariffs (we still have the windows);
        // fatal for unknown ones (we have nothing useful to show).
        EVT_W("octopus · unit-rates fetch failed (code=%d)", code);
        if (!rule) {
            snprintf(r.errorMsg, sizeof(r.errorMsg),
                "Unknown tariff '%s' and the rate lookup failed too "
                "(code=%d). Try again or set windows manually.",
                slug, code);
            return r;
        }
    }

    r.ok = true;
    return r;
}

void applyToConfig(HvacConfig &cfg, const LookupResult &r) {
    if (!r.ok) return;
    for (int i = 0; i < TARIFF_WINDOW_MAX; i++) {
        if (i < r.windowCount) {
            cfg.tariffWindows[i].startHour = r.windows[i].startHour;
            cfg.tariffWindows[i].endHour   = r.windows[i].endHour;
        } else {
            cfg.tariffWindows[i].startHour = 0;
            cfg.tariffWindows[i].endHour   = 0;
        }
    }
    if (r.peakPence > 0)    cfg.tariffPeakPence    = r.peakPence;
    if (r.offPeakPence > 0) cfg.tariffOffPeakPence = r.offPeakPence;

    // Half-hourly tariffs (Agile, Tracker) have no fixed off-peak
    // windows — every 30-min slot has its own price. Switching the
    // DHW scheduler into mode 4 (AGILE) is essential: with the
    // windows cleared (above) but mode left at 0 (TARIFF), every
    // hour reads as peak, the load-comp tariff boost never fires
    // and DHW costs spike. Mode 4 reads directly from the
    // half-hourly price cache instead.
    if (r.halfHourly) {
        cfg.dhwSchedMode = 4;
    }
}

const char *maskKey(const char *apiKey, char *out, size_t outLen) {
    if (!apiKey || apiKey[0] == '\0') {
        if (outLen > 0) out[0] = '\0';
        return out;
    }
    size_t n = strlen(apiKey);
    // "sk_live_***...abcd" — keep the prefix (first 8 chars including
    // "sk_live_") and the last 4 chars; mask everything in between.
    constexpr size_t HEAD = 8;
    constexpr size_t TAIL = 4;
    if (n <= HEAD + TAIL) {
        // Short key — mask everything except the last 2 chars.
        snprintf(out, outLen, "***%s", n >= 2 ? apiKey + n - 2 : "");
        return out;
    }
    snprintf(out, outLen, "%.*s***%s",
             (int)HEAD, apiKey, apiKey + n - TAIL);
    return out;
}

}  // namespace octopus
