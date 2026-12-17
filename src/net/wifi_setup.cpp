// WiFi connection management — scan-then-pick-strongest at boot,
// periodic auto-roam with hysteresis, preferred-BSSID pinning.
//
// MESH WORKAROUND — revisit on AtomS3 migration. The scan + auto-roam
// logic below is a workaround for the Arduino-ESP32 WiFi shim not
// honouring 802.11k/v BSS-Transition hints (built after a Vodafone Pro
// mesh latched onto a far AP at -91 dBm two metres from the router).
// ADR-001's "Workarounds to revisit on the AtomS3 migration" section
// flags this for review: newer ESP-IDF may roam natively, in which
// case the scan / cool-down / hysteresis bookkeeping here can be
// deleted in favour of WiFi.setMinRSSI() + native roam triggers.
#include "src/net/wifi_setup.h"
#include "config.h"
#include "src/core/features.h"
#include "src/hw/event_log.h"
#include "src/hw/status_led.h"
#include "src/net/captive_portal.h"
#include <WiFi.h>
#include <ESPmDNS.h>
#include <Preferences.h>
#include <time.h>
#include <esp_wifi.h>  // esp_wifi_get/set_config — needed to disable PMF

// Optional compile-time WiFi defaults — generated from ~/.heatsync-wifi
// by scripts/gen-wifi-secret.sh. Present on a developer's local USB
// build, absent on CI release builds. Used only as a last-resort
// strategy when NVS holds no saved credentials (fresh device, factory
// reset, partition-table rewrite). Captive portal still wins once the
// user enters real creds — those persist to NVS and take precedence.
#if __has_include("src/build/wifi_secret.h")
  #include "src/build/wifi_secret.h"
#endif

// 2026-06-17: bumped 15 s → 30 s per attempt. Observed boot-time failure
// when a CCMP replay attacker on the same network was disrupting WPA2
// handshakes — 15 s wasn't enough for the IDF WiFi driver to land a
// successful association in the noise. Combined with the new retry
// loop in setupWiFi(), the device now tries up to ~3 minutes before
// surrendering to the captive portal. Cheap insurance — only matters
// on a hostile-RF first boot; quiet boot completes in <5 s as before.
static constexpr uint32_t AUTO_CONNECT_TIMEOUT_MS = 30000;

static bool consumeForceApFlag() {
    Preferences p;
    p.begin("heatsync", false);
    bool flag = p.getBool("forceAp", false);
    if (flag) p.remove("forceAp");
    p.end();
    return flag;
}

void requestApMode() {
    Preferences p;
    p.begin("heatsync", false);
    p.putBool("forceAp", true);
    p.end();
    Serial.println(F("[wifi] AP-mode requested via button; rebooting"));
    delay(200);
    ESP.restart();
}

void factoryReset() {
    Serial.println(F("[wifi] FACTORY RESET via button"));
    Preferences p;
    p.begin("heatsync", false);
    p.clear();
    p.end();
    WiFi.disconnect(true, true);   // wipes saved WiFi credentials
    delay(200);
    ESP.restart();
}

// Helpers — read the saved SSID/PSK out of the WiFi NVS namespace.
// Arduino-ESP32 stores these under "nvs.net80211" but exposes them
// via the WiFi.SSID() / WiFi.psk() APIs once persistence is on.
static String savedSsid() {
    Preferences p;
    if (!p.begin("nvs.net80211", true)) return "";
    String s = p.getString("sta.ssid", "");
    p.end();
    // Arduino-ESP32 6.x stores the raw uint8 array — strip any null padding.
    int z = s.indexOf('\0');
    if (z >= 0) s.remove(z);
    return s;
}

static bool parseBssidStr(const char *str, uint8_t out[6]) {
    if (!str || strlen(str) != 17) return false;
    int v[6];
    if (sscanf(str, "%x:%x:%x:%x:%x:%x",
               &v[0], &v[1], &v[2], &v[3], &v[4], &v[5]) != 6) return false;
    for (int i = 0; i < 6; i++) out[i] = (uint8_t)v[i];
    return true;
}

// Returns true if the saved STA credentials successfully associate.
//
// Connection strategy:
//   1. If preferredBssid is set → lock to that exact AP via the
//      4-arg WiFi.begin(ssid, pass, channel=0, bssid=...).
//   2. Otherwise → run a quick scan and pick the strongest AP whose
//      SSID matches the saved one. Prevents the "mesh latched onto
//      the far pod" symptom we saw on a Vodafone Pro setup.
//   3. Fallback to plain WiFi.begin() if scan returns nothing
//      (e.g. RF environment is so noisy nothing was visible).
static bool tryAutoConnect(const HvacConfig *cfg) {
    WiFi.persistent(true);
    WiFi.mode(WIFI_STA);
    WiFi.setHostname(MDNS_HOSTNAME);
    // IPv6 disabled — was causing outbound HTTPS to fail with HTTP -1
    // in ~40 ms because the IDF resolver tries AAAA records first, and
    // on Vodafone Pro / mesh routers the v6 path doesn't route out.
    // The trade-off: macOS `heatsync.local` may take ~5 s to resolve
    // on first lookup (parallel AAAA query times out via RFC 6762).
    // Use direct IP if that bites.
    // WiFi.enableIPv6();

    bool connectStarted = false;

    // Strategy 1 — preferred BSSID locked.
    uint8_t prefMac[6];
    if (cfg && cfg->preferredBssid[0] &&
        parseBssidStr(cfg->preferredBssid, prefMac)) {
        String ssid = savedSsid();
        Preferences pp;
        pp.begin("nvs.net80211", true);
        String psk = pp.getString("sta.pswd", "");
        pp.end();
        int z = psk.indexOf('\0'); if (z >= 0) psk.remove(z);
        if (!ssid.isEmpty()) {
            Serial.printf("[wifi] locking to BSSID %s\n", cfg->preferredBssid);
            WiFi.begin(ssid.c_str(), psk.c_str(), 0, prefMac);
            connectStarted = true;
        }
    }

    // Strategy 2 — scan first, pick strongest matching SSID.
    if (!connectStarted) {
        String ssid = savedSsid();
        if (!ssid.isEmpty()) {
            Serial.printf("[wifi] scanning for '%s'...\n", ssid.c_str());
            int n = WiFi.scanNetworks(/*async*/false, /*hidden*/false,
                                       /*passive*/false, /*max_per_chan*/200);
            int  bestIdx  = -1;
            int  bestRssi = -127;
            for (int i = 0; i < n; i++) {
                if (WiFi.SSID(i) == ssid && WiFi.RSSI(i) > bestRssi) {
                    bestRssi = WiFi.RSSI(i);
                    bestIdx  = i;
                }
            }
            if (bestIdx >= 0) {
                Serial.printf("[wifi] strongest '%s' = %s @ %d dBm (ch %d)\n",
                              ssid.c_str(),
                              WiFi.BSSIDstr(bestIdx).c_str(),
                              bestRssi, WiFi.channel(bestIdx));
                Preferences pp;
                pp.begin("nvs.net80211", true);
                String psk = pp.getString("sta.pswd", "");
                pp.end();
                int z = psk.indexOf('\0'); if (z >= 0) psk.remove(z);
                uint8_t mac[6];
                memcpy(mac, WiFi.BSSID(bestIdx), 6);
                WiFi.scanDelete();
                WiFi.begin(ssid.c_str(), psk.c_str(), WiFi.channel(bestIdx), mac);
                connectStarted = true;
            } else {
                WiFi.scanDelete();
                Serial.println(F("[wifi] scan found no matching SSID"));
            }
        }
    }

    // Strategy 3 — last resort. Use compile-time defaults from
    // ~/.heatsync-wifi if a local build baked them in AND no creds are
    // saved (i.e. this is a fresh / wiped device). WiFi.persistent(true)
    // commits the values to NVS on first successful join, so the next
    // boot lands in Strategy 1 / 2 and these defines stop mattering.
#if defined(HEATSYNC_WIFI_SSID) && defined(HEATSYNC_WIFI_PASSWORD)
    if (!connectStarted && savedSsid().isEmpty()) {
        WiFi.persistent(true);
        // 2026-06-16: if a preferredBssid is configured, TRY it
        // first with a short timeout, then fall back to plain
        // SSID-only begin if the strong AP wasn't audible at boot
        // scan time. WiFi.begin(ssid, psk, 0, bssid) sets
        // bssid_set=true in IDF, which makes the association
        // REQUIRE that exact BSSID — if it's not visible, the
        // connect times out and we end up in captive-portal mode
        // (observed 2026-06-16 boot on a quiet mesh window).
        bool bssidLockTried = false;
        if (cfg && cfg->preferredBssid[0] &&
            parseBssidStr(cfg->preferredBssid, prefMac)) {
            Serial.printf("[wifi] trying BSSID lock %s first (ssid=%s)\n",
                          cfg->preferredBssid, HEATSYNC_WIFI_SSID);
            WiFi.begin(HEATSYNC_WIFI_SSID, HEATSYNC_WIFI_PASSWORD, 0, prefMac);
            // Short wait — if the preferred BSSID is reachable
            // we'll be associated within a few seconds. After 5 s
            // assume it's not currently audible and fall back.
            uint32_t lockStart = millis();
            while (millis() - lockStart < 5000 && WiFi.status() != WL_CONNECTED) {
                delay(100);
            }
            bssidLockTried = true;
        }
        if (WiFi.status() != WL_CONNECTED) {
            if (bssidLockTried) {
                Serial.println(F("[wifi] BSSID lock failed — falling back to any matching AP"));
                WiFi.disconnect(false);
                delay(100);
            } else {
                Serial.printf("[wifi] no NVS creds — using build-time defaults (ssid=%s)\n",
                              HEATSYNC_WIFI_SSID);
            }
            WiFi.begin(HEATSYNC_WIFI_SSID, HEATSYNC_WIFI_PASSWORD);
        }
        connectStarted = true;
    }
#endif

    if (!connectStarted) {
        WiFi.begin();
    }

    uint32_t start = millis();
    while (millis() - start < AUTO_CONNECT_TIMEOUT_MS) {
        if (WiFi.status() == WL_CONNECTED) return true;
        delay(100);
    }
    return false;
}

// Map ESP-IDF WiFi disconnect-reason codes to short human strings.
// Codes per esp_wifi_types.h. 200+ are ESP32-specific extensions; the
// rest are 802.11 standard reason codes (IEEE 802.11-2016 §9.4.1.7).
static const char *wifiDisconnectReasonName(uint8_t code) {
    switch (code) {
        case 1:   return "UNSPECIFIED";
        case 2:   return "AUTH_EXPIRE";
        case 3:   return "AUTH_LEAVE";
        case 4:   return "ASSOC_EXPIRE";
        case 5:   return "ASSOC_TOOMANY";
        case 6:   return "NOT_AUTHED";
        case 7:   return "NOT_ASSOCED";
        case 8:   return "ASSOC_LEAVE";
        case 9:   return "ASSOC_NOT_AUTHED";
        case 10:  return "DISASSOC_PWRCAP_BAD";
        case 11:  return "DISASSOC_SUPCHAN_BAD";
        case 13:  return "IE_INVALID";
        case 14:  return "MIC_FAILURE";
        case 15:  return "4WAY_HANDSHAKE_TIMEOUT";
        case 16:  return "GROUP_KEY_UPDATE_TIMEOUT";
        case 17:  return "IE_IN_4WAY_DIFFERS";
        case 18:  return "GROUP_CIPHER_INVALID";
        case 19:  return "PAIRWISE_CIPHER_INVALID";
        case 20:  return "AKMP_INVALID";
        case 21:  return "UNSUPP_RSN_IE_VERSION";
        case 22:  return "INVALID_RSN_IE_CAP";
        case 23:  return "802_1X_AUTH_FAILED";
        case 24:  return "CIPHER_SUITE_REJECTED";
        case 200: return "BEACON_TIMEOUT";
        case 201: return "NO_AP_FOUND";
        case 202: return "AUTH_FAIL";
        case 203: return "ASSOC_FAIL";
        case 204: return "HANDSHAKE_TIMEOUT";
        case 205: return "CONNECTION_FAIL";
        case 206: return "AP_TSF_RESET";
        case 207: return "ROAMING";
        case 208: return "ASSOC_COMEBACK_TIME_TOO_LONG";
        case 209: return "SA_QUERY_TIMEOUT";
        default:  return "UNKNOWN";
    }
}

// Capture the BSSID + channel of the AP we're associated with on every
// successful connect, so the next disconnect can report which AP just
// kicked us — crucial for diagnosing mesh band-steering vs single-AP
// rejection vs roaming events.
static char     s_lastBssidStr[18] = "?";
static uint8_t  s_lastChannel      = 0;
static int8_t   s_lastConnRssi     = 0;

static void onWiFiEvent(WiFiEvent_t event, WiFiEventInfo_t info) {
    switch (event) {
        case ARDUINO_EVENT_WIFI_STA_CONNECTED: {
            const auto &c = info.wifi_sta_connected;
            snprintf(s_lastBssidStr, sizeof(s_lastBssidStr),
                     "%02x:%02x:%02x:%02x:%02x:%02x",
                     c.bssid[0], c.bssid[1], c.bssid[2],
                     c.bssid[3], c.bssid[4], c.bssid[5]);
            s_lastChannel = c.channel;
            s_lastConnRssi = (int8_t)WiFi.RSSI();
            EVT_I("wifi-event · CONNECTED bssid=%s ch=%u rssi=%d",
                  s_lastBssidStr, (unsigned)s_lastChannel, (int)s_lastConnRssi);
            break;
        }
        case ARDUINO_EVENT_WIFI_STA_DISCONNECTED: {
            const auto &d = info.wifi_sta_disconnected;
            EVT_W("wifi-event · DISCONNECTED reason=%u (%s) "
                  "last_bssid=%s last_ch=%u last_rssi=%d",
                  (unsigned)d.reason, wifiDisconnectReasonName(d.reason),
                  s_lastBssidStr, (unsigned)s_lastChannel, (int)s_lastConnRssi);
            break;
        }
        default:
            break;
    }
}

// Disable client-side PMF (Protected Management Frames, 802.11w) so the
// AP can't issue SA_QUERY challenges that the chip then fails to answer
// in time. Empirically observed 2026-06-13 on a Vodafone Pro mesh:
// repeating disconnect chains reason=209 (SA_QUERY_TIMEOUT) → 36 → 4
// (ASSOC_EXPIRE) → 202 (AUTH_FAIL), every ~5 min, all from the same
// weak-RSSI AP. PMF SA-queries don't survive at low SNR; turning the
// capability off means the AP just falls back to plain WPA2 without
// challenging us. WPA3-only APs that REQUIRE PMF will reject the
// association entirely, which is loud and obvious in the event log
// instead of being a slow-drip every 5 min.
//
// Call before WiFi.begin() — the wifi_config_t fields are read at
// association time, not interrogated mid-connection.
static void disableClientPmf() {
    wifi_config_t cfg{};
    if (esp_wifi_get_config(WIFI_IF_STA, &cfg) != ESP_OK) {
        Serial.println(F("[wifi] disableClientPmf: get_config failed; skipping"));
        return;
    }
    cfg.sta.pmf_cfg.capable  = false;
    cfg.sta.pmf_cfg.required = false;
    if (esp_wifi_set_config(WIFI_IF_STA, &cfg) != ESP_OK) {
        Serial.println(F("[wifi] disableClientPmf: set_config failed"));
        return;
    }
    Serial.println(F("[wifi] PMF capability disabled"));
}

void setupWiFi(HaBridge &haBridge) {
    bool forceAp = consumeForceApFlag();

    // Register the disconnect-reason handler BEFORE any connect attempt
    // so we don't miss boot-time auth failures (those would show up as
    // "AUTH_FAIL" / "NO_AP_FOUND" within the first few seconds).
    WiFi.onEvent(onWiFiEvent);

    // PMF off — see disableClientPmf() comment. Must run after WiFi mode
    // is set (esp_wifi_get_config requires the STA interface registered),
    // which Arduino-ESP32 does lazily on first WiFi.* call. Force it now
    // by setting STA mode explicitly.
    WiFi.mode(WIFI_STA);
    disableClientPmf();

    // Modem-sleep policy: keep it OFF on OTA-enabled builds because the
    // ESP32 batches RX into power-save windows and a blocking
    // Update.write() during OTA can starve TCP for >5 s, blowing through
    // Arduino-ESP32's HTTP_MAX_DATA_WAIT and resetting the upload.
    //
    // On USB-only builds (HEATSYNC_OTA_ENABLED=0) there's no OTA path to
    // protect — staying awake just dissipates ~50 mA continuously and
    // makes the chip run hotter (M5 Atom Lite enclosure is small and
    // poorly ventilated). MIN_MODEM wakes for every beacon (~100 ms),
    // so the latency hit is negligible for our 5 s polling loops while
    // dropping the average current draw noticeably.
#if HEATSYNC_OTA_ENABLED
    WiFi.setSleep(false);
#else
    WiFi.setSleep(WIFI_PS_MIN_MODEM);
#endif

    extern HvacConfig hvacConfig;

    // 2026-06-15: if a compile-time BSSID default is provided
    // (HEATSYNC_WIFI_BSSID from ~/.heatsync-wifi) and the user hasn't
    // already pinned a preferred BSSID via the captive portal, seed
    // cfg.preferredBssid with the build default. This makes the existing
    // tryAutoConnect strategy 1 (lock to BSSID) fire and disables the
    // periodic roam scan — exactly the behaviour we want on a mesh
    // network that keeps kicking us to far pods.
    // 2026-07-04 (Fable workflow w4z0c8e2t): the historic block that
    // re-seeded hvacConfig.preferredBssid from HEATSYNC_WIFI_BSSID has
    // been removed. Every-boot re-seed of a compile-time BSSID that
    // may no longer exist cost the device 4-5 min of connect time on
    // 19/19 observed boots (mesh moved the AP; baked MAC stale). The
    // per-user BSSID pin from the web UI (persisted in NVS) still
    // wins — this only removes the fabricate-from-thin-air path.
    // If a lockable BSSID is desired, set it via the wizard so it
    // persists in NVS and is not overwritten by build changes.

    // 2026-06-17: retry-with-backoff before surrendering to captive
    // portal. tryAutoConnect tries the locked BSSID, then plain SSID
    // begin, then waits AUTO_CONNECT_TIMEOUT_MS (30 s). Under hostile
    // RF (e.g. an active CCMP replay attacker on the network) that
    // single round can fail. With this loop we try up to 5 rounds with
    // an increasing wait between, totalling ~3 minutes of patience
    // before falling into AP mode. On a quiet boot tryAutoConnect
    // returns true within ~3 s on the first attempt — this is purely
    // hostile-RF insurance.
    bool autoOk = false;
    if (!forceAp) {
        // 2026-07-04 backoff cut per Fable proposal 4. Was 0/5/15/30/60 s
        // (110 s total idle wait). Per-round 30 s connect timeout is the
        // real anti-hammer; the long inter-round waits added nothing
        // against a mesh that stays hostile for hours. New shape keeps
        // exponential but caps at 8 s (15 s idle wait total).
        const uint32_t backoffsMs[] = { 0, 1000, 2000, 4000, 8000 };
        for (size_t i = 0; i < sizeof(backoffsMs)/sizeof(backoffsMs[0]); i++) {
            if (i > 0) {
                Serial.printf("[wifi] retry %u in %lu s...\n",
                              (unsigned)i, (unsigned long)(backoffsMs[i]/1000));
                delay(backoffsMs[i]);
            }
            if (tryAutoConnect(&hvacConfig)) { autoOk = true; break; }
            Serial.printf("[wifi] auto-connect round %u failed\n", (unsigned)i);
        }
    }
    if (autoOk) {
        Serial.printf("[wifi] auto-connected, IP %s\n",
                      WiFi.localIP().toString().c_str());
    } else {
        Serial.println(forceAp
            ? F("[wifi] button-forced AP mode")
            : F("[wifi] 5 rounds × ~30 s each failed — entering captive portal"));
        captive_portal::run(haBridge);
        // After the portal exits, WiFi is already in STA and connected.
        WiFi.setHostname(MDNS_HOSTNAME);
        // WiFi.enableIPv6();  // disabled — see comment in tryAutoConnect
    }

    // Give the IPv6 link-local address a moment to be self-assigned, then
    // log it so we can confirm AAAA publishing in the mdns responder.
    delay(500);
    Serial.printf("[wifi] IPv6 LL %s\n",
                  WiFi.linkLocalIPv6().toString().c_str());

    setLedState(LED_WIFI_OK);

    configTzTime("GMT0BST,M3.5.0/1,M10.5.0", "pool.ntp.org", "time.google.com");
    Serial.println(F("[ntp] Time sync configured"));

    if (MDNS.begin(MDNS_HOSTNAME)) {
        MDNS.addService("http", "tcp", 80);
        Serial.printf("[mdns] http://%s.local\n", MDNS_HOSTNAME);
    } else {
        Serial.println(F("[mdns] Failed to start"));
    }
}

// ─── Auto-roam ───────────────────────────────────────────────────────
// The ESP32's native WiFi roaming on Arduino-ESP32 is essentially
// non-existent — once associated, it stays put even if a much stronger
// AP with the same SSID becomes available. On mesh networks (Vodafone
// Pro, Deco, eero) the device frequently latches onto a far node and
// stays there for the whole uptime, with catastrophic effect on TLS
// reliability. This tick implements user-space roaming: if the current
// RSSI is weak AND a substantially-stronger same-SSID AP is visible,
// disconnect and reconnect to the better one.
//
// Costs of a scan: ~2-3 s of stalled STA RX. Costs of a roam reconnect:
// another ~2-3 s of total outage. So we only trigger when (a) the
// current link is weak enough that the device is borderline anyway,
// and (b) the new AP is clearly better — not a 1-2 dB tie-breaker.
namespace {
constexpr int      WIFI_ROAM_TRIGGER_RSSI = -75;  // dBm — start considering
constexpr int      WIFI_ROAM_BETTER_BY    = 10;   // dB — must beat current by this
constexpr uint32_t WIFI_ROAM_MIN_INTERVAL = 5UL * 60UL * 1000UL;  // 5 min between scans
constexpr uint32_t WIFI_ROAM_BOOT_GRACE   = 90UL * 1000UL;        // skip first 90 s
uint32_t s_lastScanMs = 0;
uint32_t s_lastRoamMs = 0;

// Recovery state — used when a failed roam (or any other event) leaves
// STA disconnected. Without these, the device would sit at "STA stays
// down" indefinitely; the bus parser keeps running on its UART but
// every network-facing subsystem is dead until a power cycle.
// Observed empirically 2026-06-10: roam tried to jump from RSSI -82
// to RSSI -37, target rejected, fallback also failed, device was
// silent on the network for 3+ hours before the user noticed.
constexpr uint32_t WIFI_RECOVERY_RETRY_INTERVAL_MS = 30UL * 1000UL;       // try reconnect every 30 s
// 2026-06-13 (reduced from 10 min to 2 min). Captured 40 retry attempts
// across three escalation tiers (reconnect / begin / radio-cycle) — all
// 40 failed; only ESP.restart() recovered WiFi. Real-world brief drops
// (5-11 s) recover on retry 1; anything longer than ~2 min indicates
// the AP-side state we can't fix from app code, so cut downtime fast.
constexpr uint32_t WIFI_RECOVERY_RESTART_AFTER_MS  = 2UL * 60UL * 1000UL;
uint32_t s_disconnectedSinceMs = 0;   // 0 = currently connected, no recovery in progress
uint32_t s_lastRecoveryAttemptMs = 0;
uint8_t  s_recoveryAttempts = 0;
}

static bool wifiRoamScanAndMaybeJump(bool forced) {
    if (WiFi.status() != WL_CONNECTED) return false;
    extern HvacConfig hvacConfig;
    // User pinned an AP — respect their choice, never roam away from it.
    if (hvacConfig.preferredBssid[0]) return false;

    int curRssi = WiFi.RSSI();
    String curBssid = WiFi.BSSIDstr();
    // CAPTURE CREDENTIALS NOW — WiFi.SSID() and WiFi.psk() return the
    // current connection's stashed credentials. Reading them after
    // WiFi.disconnect() returns empty strings; reading from the NVS
    // namespace "nvs.net80211" returns the PSK as a raw 64-byte array,
    // not a null-terminated string (getString gives garbage).
    String ssid = WiFi.SSID();
    String psk  = WiFi.psk();
    if (ssid.isEmpty()) return false;

    if (!forced && curRssi >= WIFI_ROAM_TRIGGER_RSSI) {
        // Current link is healthy — don't bother scanning.
        return false;
    }

    int n = WiFi.scanNetworks(/*async*/false, /*hidden*/false,
                              /*passive*/false, /*max_per_chan*/200);
    int bestIdx = -1, bestRssi = curRssi;
    for (int i = 0; i < n; i++) {
        if (WiFi.SSID(i) != ssid) continue;
        if (WiFi.BSSIDstr(i) == curBssid) continue;     // skip the one we're already on
        if (WiFi.RSSI(i) >= bestRssi + WIFI_ROAM_BETTER_BY) {
            bestRssi = WiFi.RSSI(i);
            bestIdx  = i;
        }
    }
    if (bestIdx < 0) {
        WiFi.scanDelete();
        EVT_I("wifi-roam · no better AP (current %s @ %d dBm)",
              curBssid.c_str(), curRssi);
        return false;
    }
    String newBssid = WiFi.BSSIDstr(bestIdx);
    int    newRssi  = WiFi.RSSI(bestIdx);
    int    newCh    = WiFi.channel(bestIdx);
    uint8_t mac[6];
    memcpy(mac, WiFi.BSSID(bestIdx), 6);
    WiFi.scanDelete();

    EVT_I("wifi-roam · jumping %s @ %d dBm → %s @ %d dBm (+%d dB)",
          curBssid.c_str(), curRssi,
          newBssid.c_str(), newRssi, newRssi - curRssi);

    // CRITICAL: turn persistent OFF before the disconnect/begin dance.
    // Arduino-ESP32 with persistent=true writes WHATEVER WAS PASSED to
    // WiFi.begin() into NVS, even if the association fails. A failed
    // roam (e.g., wrong PSK retrieval, AP rejection) would otherwise
    // overwrite the saved credentials with whatever rubbish we had,
    // leaving the device unable to reconnect on next boot.
    // Restore persistent=true at the end so future user-initiated
    // changes (captive portal, config save) persist normally.
    WiFi.persistent(false);
    WiFi.disconnect(false);
    delay(100);
    WiFi.begin(ssid.c_str(), psk.c_str(), newCh, mac);
    uint32_t start = millis();
    while (millis() - start < 10000 && WiFi.status() != WL_CONNECTED) delay(100);

    s_lastRoamMs = millis();
    bool jumped = (WiFi.status() == WL_CONNECTED);
    if (jumped) {
        EVT_I("wifi-roam · OK, now %s @ %d dBm",
              WiFi.BSSIDstr().c_str(), WiFi.RSSI());
    } else {
        // Fallback — try plain WiFi.begin() to let the driver pick
        // any matching AP. Better to land somewhere than stay dead.
        EVT_W("wifi-roam · target %s reconnect failed; falling back to any AP",
              newBssid.c_str());
        WiFi.begin(ssid.c_str(), psk.c_str());
        start = millis();
        while (millis() - start < 10000 && WiFi.status() != WL_CONNECTED) delay(100);
        if (WiFi.status() == WL_CONNECTED) {
            EVT_I("wifi-roam · fallback OK, now %s @ %d dBm",
                  WiFi.BSSIDstr().c_str(), WiFi.RSSI());
        } else {
            EVT_W("wifi-roam · fallback also failed; STA stays down");
        }
    }
    // Restore persistent so future user-initiated saves (captive
    // portal, config writes) get the normal persist behaviour.
    WiFi.persistent(true);
    return jumped;
}

bool wifiRoamTick() {
    uint32_t now = millis();

    // ── Recovery path ──────────────────────────────────────────────
    // If WiFi has dropped — for any reason, including a failed roam —
    // attempt to bring it back up. wifiRoamScanAndMaybeJump itself
    // bails on the first line if STA isn't connected, so without
    // this branch the device stays down forever.
    if (WiFi.status() != WL_CONNECTED) {
        if (s_disconnectedSinceMs == 0) {
            s_disconnectedSinceMs = now;
            s_recoveryAttempts = 0;
            EVT_W("wifi-recovery · STA disconnected, will retry every %lus",
                  (unsigned long)(WIFI_RECOVERY_RETRY_INTERVAL_MS / 1000));
        }

        const uint32_t downFor = now - s_disconnectedSinceMs;

        // Hard escalation — if 10 minutes of retries haven't gotten us
        // back online, the WiFi driver / radio / AP state is wedged
        // beyond what reconnect() can fix. Reboot is cheaper than
        // remaining a zombie that decodes bus packets nobody can see.
        if (downFor > WIFI_RECOVERY_RESTART_AFTER_MS) {
            EVT_E("wifi-recovery · still down after %lus + %u retries — restarting chip",
                  (unsigned long)(downFor / 1000), s_recoveryAttempts);
            delay(200);   // give event log time to flush to NVS/Serial
            ESP.restart();
        }

        if (now - s_lastRecoveryAttemptMs >= WIFI_RECOVERY_RETRY_INTERVAL_MS) {
            s_lastRecoveryAttemptMs = now;
            s_recoveryAttempts++;
            // Escalation ladder. Observed empirically 2026-06-13:
            // WiFi.reconnect() alone fails 20/20 times across 10 min,
            // ending in ESP.restart() (uptime ~1210s, prev reset=cpu-sw).
            // Hammering the same call doesn't kick the driver out of
            // its degraded state — we need progressively stronger
            // resets.
            //
            // 2026-06-17: reordered after the captive-portal incident.
            // Boot-time `tryAutoConnect()` failed 5 rounds of plain
            // disconnect+begin against a Vodafone Pro mesh in "naughty
            // list" state. The captive portal's `WIFI_OFF → AP_STA`
            // radio reset, however, freshly associated on the FIRST
            // try after falling out of those 5 rounds. The hard radio
            // reset is the most powerful client-side state clearer we
            // have (frees lower-MAC buffers, internal soft-blacklist,
            // retry counters). Promoting radio-cycle to attempt 2 so
            // it fires earlier in the ladder.
            //   • attempt 1     : WiFi.reconnect() (catches brief drops)
            //   • attempt 2     : mode(WIFI_OFF) → WIFI_STA → begin()
            //                     full radio reset — clears IDF
            //                     internal state, only client-side
            //                     intervention that's been observed
            //                     to escape Vodafone Pro mesh "naughty
            //                     list" states without a chip reboot
            //   • attempts 3+   : scan-pick — disconnect + fresh scan
            //                     + lock strongest BSSID; useful when
            //                     radio reset wasn't enough and we
            //                     need to escape a specific bad pod
            const char *tier;
            if (s_recoveryAttempts <= 1) {
                tier = "reconnect";
                WiFi.reconnect();
            } else if (s_recoveryAttempts <= 2) {
                tier = "radio-cycle";
                String ssid = WiFi.SSID();
                String psk  = WiFi.psk();
                WiFi.persistent(false);
                WiFi.disconnect(true, false);
                WiFi.mode(WIFI_OFF);
                delay(200);
                WiFi.mode(WIFI_STA);
                delay(100);
                if (!ssid.isEmpty()) {
                    WiFi.begin(ssid.c_str(), psk.c_str());
                } else {
                    WiFi.begin();
                }
                WiFi.persistent(true);
            } else {
                tier = "scan-pick";
                // SCAN-and-PICK — same logic as boot's tryAutoConnect
                // strategy 2. Critical for the Vodafone Pro mesh case
                // observed 2026-06-13: a momentary BEACON_TIMEOUT from
                // the strong AP (2 m away, -39 dBm) drops us; the
                // driver's cached-BSSID reconnect falls back to a far
                // mesh node at -84 dBm; once latched on the far node
                // the periodic 5-min roam scan keeps reporting "no
                // better AP" because the strong AP is now eclipsed in
                // the chip's view (different channel timing, etc).
                // Doing a FRESH scan in recovery means we re-pick the
                // strongest matching AP that's visible right now.
                String ssid = WiFi.SSID();
                String psk  = WiFi.psk();
                WiFi.persistent(false);
                WiFi.disconnect(false);
                delay(100);
                if (!ssid.isEmpty()) {
                    int n = WiFi.scanNetworks(false, false, false, 200);
                    int bestIdx = -1, bestRssi = -127;
                    for (int i = 0; i < n; i++) {
                        if (WiFi.SSID(i) == ssid && WiFi.RSSI(i) > bestRssi) {
                            bestRssi = WiFi.RSSI(i);
                            bestIdx  = i;
                        }
                    }
                    if (bestIdx >= 0) {
                        uint8_t mac[6];
                        memcpy(mac, WiFi.BSSID(bestIdx), 6);
                        int ch = WiFi.channel(bestIdx);
                        String bssidStr = WiFi.BSSIDstr(bestIdx);
                        WiFi.scanDelete();
                        EVT_I("wifi-recovery · scan picked %s @ %d dBm (ch %d)",
                              bssidStr.c_str(), bestRssi, ch);
                        WiFi.begin(ssid.c_str(), psk.c_str(), ch, mac);
                    } else {
                        WiFi.scanDelete();
                        EVT_W("wifi-recovery · scan found no matching SSID; "
                              "falling back to plain begin");
                        WiFi.begin(ssid.c_str(), psk.c_str());
                    }
                } else {
                    WiFi.begin();
                }
                WiFi.persistent(true);
            }
            EVT_I("wifi-recovery · attempt %u tier=%s (down %lus)",
                  s_recoveryAttempts, tier, (unsigned long)(downFor / 1000));
        }
        return false;
    }

    // Connected — clear recovery state on the edge so the next drop
    // restarts the retry cadence cleanly.
    if (s_disconnectedSinceMs != 0) {
        EVT_I("wifi-recovery · back online after %lus + %u retries",
              (unsigned long)((now - s_disconnectedSinceMs) / 1000),
              s_recoveryAttempts);
        s_disconnectedSinceMs    = 0;
        s_lastRecoveryAttemptMs  = 0;
        s_recoveryAttempts       = 0;
    }

    // ── Roam scan path ─────────────────────────────────────────────
    if (now < WIFI_ROAM_BOOT_GRACE) return false;
    if (now - s_lastScanMs < WIFI_ROAM_MIN_INTERVAL) return false;
    s_lastScanMs = now;
    return wifiRoamScanAndMaybeJump(false);
}

bool wifiForceRoam() {
    s_lastScanMs = millis();
    return wifiRoamScanAndMaybeJump(true);
}

// ─── Liveness probe ──────────────────────────────────────────────────
//
// 2026-06-13: discovered a "zombie WiFi" failure mode on the user's
// Vodafone Pro mesh. The chip reports WiFi.status()==WL_CONNECTED to a
// far mesh pod at -84 dBm; ARP works; but ping and HTTP both time out
// because TCP retransmits don't complete at low SNR. wifi-recovery
// never fires (the chip thinks WiFi is fine), wifiRoamTick scans every
// 5 min but finds "no better AP", and the device stays unreachable
// indefinitely.
//
// This tick probes liveness by TCP-connecting to the default gateway
// on port 53 (DNS-over-TCP — all home routers respond). A successful
// connect (or even an RST) means we have working L3+L4. A timeout
// means L3 is broken even though "WiFi is connected". After 3 consecutive
// probe failures (= 90 s of zombie state), force ESP.restart() so the
// recovery ladder gets a fresh radio.
namespace {
// 2026-06-13 (revised after v9 over-reset): probe at 60 s rather than
// 30 s, require 3 consecutive fails (= 3 min of dead state) before
// acting, and the ACTION is not a chip restart — it's a forced
// WiFi.disconnect() that hands off to wifi-recovery's existing
// scan-pick tier. That gets us a fresh AP choice without dropping
// the bus loop, NimBLE, or the heap state. Only if that recovery
// itself fails its own threshold do we ever ESP.restart().
constexpr uint32_t LIVENESS_PROBE_INTERVAL_MS   = 60UL * 1000UL;
constexpr uint32_t LIVENESS_PROBE_TIMEOUT_MS    = 2000UL;
constexpr uint8_t  LIVENESS_FAILS_BEFORE_ACTION = 3;               // 3 min of dead
constexpr uint32_t LIVENESS_DISCONNECT_COOLDOWN_MS = 5UL * 60UL * 1000UL; // don't disconnect more than once per 5 min
// Only treat repeated probe failures as a "zombie" if RSSI is also
// poor — at strong signal the probe failures are almost always
// gateway-side (rate-limiting, scan window, port filtered) rather
// than a genuine link-dead state. Match the wifiRoamTick trigger
// threshold so the two thresholds stay coherent.
constexpr int      LIVENESS_RSSI_ZOMBIE_GATE    = -75;             // dBm — only act below this
uint32_t s_livenessLastProbeMs       = 0;
uint8_t  s_livenessConsecFails       = 0;
uint32_t s_livenessLastDisconnectMs  = 0;
}

void wifiLivenessTick() {
    const uint32_t now = millis();

    // Only meaningful when the chip claims to be connected. Recovery
    // path handles the explicit-disconnected case.
    if (WiFi.status() != WL_CONNECTED) {
        s_livenessConsecFails = 0;
        return;
    }

    // Skip probes during the boot grace period — DHCP / NTP / mDNS
    // need time to settle, and we don't want a false-positive restart
    // before the gateway IP is even assigned.
    if (now < WIFI_ROAM_BOOT_GRACE) return;

    if (s_livenessLastProbeMs != 0 &&
        now - s_livenessLastProbeMs < LIVENESS_PROBE_INTERVAL_MS) {
        return;
    }
    s_livenessLastProbeMs = now;

    IPAddress gw = WiFi.gatewayIP();
    if (gw == IPAddress(0, 0, 0, 0)) {
        // No gateway → DHCP died → count as a fail.
        s_livenessConsecFails++;
        EVT_W("wifi-liveness · no gateway IP (DHCP dead?), fails=%u/%u",
              (unsigned)s_livenessConsecFails,
              (unsigned)LIVENESS_FAILS_BEFORE_ACTION);
    } else {
        // Try multiple ports — some routers block 53/TCP but expose 80
        // (admin UI) or 443. If ANY connect succeeds, L3+L4 are working.
        // A TCP RST counts as "connect succeeded" only if the SYN/ACK
        // dance completed; on most Arduino-ESP32 versions a refused
        // port returns false from connect(), so multiple ports give us
        // a much better chance of catching at least one open service.
        static const uint16_t PROBE_PORTS[] = { 53, 80, 443 };
        bool ok = false;
        uint16_t okPort = 0;
        for (uint16_t p : PROBE_PORTS) {
            WiFiClient cli;
            if (cli.connect(gw, p, LIVENESS_PROBE_TIMEOUT_MS)) {
                cli.stop();
                ok = true;
                okPort = p;
                break;
            }
            cli.stop();
        }
        if (ok) {
            if (s_livenessConsecFails > 0) {
                EVT_I("wifi-liveness · probe OK on :%u after %u fails (gw=%s)",
                      (unsigned)okPort,
                      (unsigned)s_livenessConsecFails, gw.toString().c_str());
            }
            s_livenessConsecFails = 0;
        } else {
            s_livenessConsecFails++;
            EVT_W("wifi-liveness · probe FAILED on all of :53/:80/:443 to %s, "
                  "fails=%u/%u, rssi=%d",
                  gw.toString().c_str(),
                  (unsigned)s_livenessConsecFails,
                  (unsigned)LIVENESS_FAILS_BEFORE_ACTION,
                  (int)WiFi.RSSI());
        }
    }

    if (s_livenessConsecFails >= LIVENESS_FAILS_BEFORE_ACTION) {
        // 2026-06-14: gate the forced disconnect on RSSI also being bad.
        // Observed on Vodafone Pro mesh at RSSI -40 dBm: the gateway
        // occasionally drops TCP probes (rate limiting / scan windows /
        // who knows) even though the WiFi link is rock solid. Forcing a
        // disconnect on a healthy strong-signal link triggers the mesh
        // to blacklist us, cascading into reason=202 (AUTH_FAIL) on
        // every reconnect attempt — much worse outcome than just
        // tolerating the missed probes. Only treat it as a zombie if
        // signal is also weak.
        const int rssi = (int)WiFi.RSSI();
        if (rssi > LIVENESS_RSSI_ZOMBIE_GATE) {
            // Strong signal — almost certainly not a true zombie. Reset
            // counter so we don't pile up forever; let the next dropout
            // start a fresh count.
            EVT_I("wifi-liveness · %u probe fails at rssi=%d — strong signal, "
                  "ignoring (gate=%d dBm); resetting counter",
                  (unsigned)s_livenessConsecFails, rssi,
                  (int)LIVENESS_RSSI_ZOMBIE_GATE);
            s_livenessConsecFails = 0;
            return;
        }
        // Cooldown so we don't disconnect-loop if the AP keeps re-attaching
        // us. Once per 5 min is plenty — wifi-recovery's own escalation
        // ladder will fire ESP.restart() if it can't find anything better.
        if (s_livenessLastDisconnectMs != 0 &&
            now - s_livenessLastDisconnectMs < LIVENESS_DISCONNECT_COOLDOWN_MS) {
            return;
        }
        s_livenessLastDisconnectMs = now;
        s_livenessConsecFails = 0;   // reset so we don't immediately re-fire
        EVT_W("wifi-liveness · zombie state on AP %s @ %d dBm — "
              "forcing disconnect to trigger scan-pick recovery",
              WiFi.BSSIDstr().c_str(), rssi);
        // disconnect(false) keeps NVS creds; the wifi-event handler
        // fires, wifi-recovery picks up immediately, attempt 1 =
        // reconnect (cheap try), attempt 2 = scan-pick (fresh AP).
        WiFi.disconnect(false);
    }
}
