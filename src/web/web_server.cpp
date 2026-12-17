#include "src/web/web_server.h"
#include <cstring>
#include "esp_heap_caps.h"
#include "src/web/web_helpers.h"
#include "src/diag/boot_log.h"
#include "src/diag/stack_watch.h"
#include "src/diag/safe_mode.h"
#include "src/diag/coredump.h"
#include "src/diag/heap_watch.h"
#include "src/hw/button.h"
#include "src/ui/display_state.h"
#include "src/core/ota_state.h"
#include "src/web/routes/hot_water.h"
#include "src/web/routes/room_reference.h"
#include "src/web/routes/heating.h"
#include "src/web/routes/heating_curve.h"
#include "src/web/routes/dashboard.h"
#include "src/web/routes/schedule.h"
#include "src/web/routes/diagnostics.h"
#include "src/web/routes/system.h"
#include "src/web/routes/wizard.h"
#include "src/web/routes/config_landing.h"
#include "src/web/routes/config_device.h"
#include "src/web/routes/config_energy.h"
#include "src/web/routes/config_home_assistant.h"
#include "src/web/routes/config_data_sources.h"
#include "src/web/routes/config_api.h"
#include "src/web/routes/system_check.h"
#include "src/web/routes/sniffer.h"
#include "src/web/routes/bus_probe.h"
#include "src/web/routes/cop.h"
#include "src/web/routes/timeline.h"
#include "src/web/routes/energy_monthly.h"
#include "src/web/routes/export.h"
#include "src/web/routes/ble.h"
#include "src/web/routes/update.h"
#include "src/web/routes/faults.h"
#include "src/web/routes/insights.h"
#include "src/web/routes/trends.h"
#include "src/core/persistence.h"
#include "src/bus/bus.h"
#include "src/bus/bus_f3f4.h"
#include "src/ha/mqtt_client.h"
#include "src/ha/device_names.h"
#include "src/ble/ble_sensor.h"
#include "src/ble/room_temp_injector.h"
#include "src/bus/bus_sniffer.h"
#include "src/nasa/samsung_error_codes.h"
#include "src/ha/live_state.h"
#include "src/ha/ha_bridge.h"
#include "src/ha/quiet_state.h"
#include "src/net/weather.h"
#include "src/net/updater.h"
#include "src/net/carbon.h"
#include "src/net/octopus.h"
#include "src/net/octopus_agile.h"
#include "src/core/tariff.h"
#include "src/dhw/scheduler.h"
#include "src/heat/load_comp.h"
#include "src/heat/virtual_setpoint.h"
#include "src/energy/cost.h"
#include "src/net/wifi_setup.h"
#include "src/analysis/heat_loss.h"
#include "src/analysis/baseline.h"
#include "src/analysis/dhw_model.h"
#include "src/hw/event_log.h"
#include "src/web/ui_styles.h"
#include "src/build/web_assets_gz.h"
#include "src/core/features.h"
#include "src/nasa/protocol.h"
#include "src/nasa/register_encoding.h"
#include "src/nasa/register_names.h"
#include "src/nasa/protocol_nasa.h"
#include "src/nasa/conversions.h"
#include <esp_system.h>
#if HEATSYNC_BLE_ENABLED
#include <NimBLEDevice.h>
#endif
#include <WebServer.h>
#include <Preferences.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include "src/security/tls_ca_bundle.h"
#include <Update.h>
#include <cmath>

WebServer server(80);   // non-static: route-group files in src/web/routes/ reference it via web_helpers.h
// Non-static so route-group files in src/web/routes/ and the net/
// integrations (weather, carbon, octopus*) can read config directly.
// External access still goes through getHaBridge() below.
HvacConfig *cfgPtr = nullptr;
HaBridge   *haPtr = nullptr;
// Backward-compatible alias used by /api/bus and friends — HaBridge IS a
// SerialBusTarget so the address registry comes through cleanly.
#define busTargetPtr haPtr

// ─── Session auth ──────────────────────────────────────────────────────────

#define SESSION_TOKEN_LEN 16
static char sessionToken[SESSION_TOKEN_LEN + 1] = {0};
static uint8_t loginFailures = 0;
static uint32_t lockoutStartMs = 0;
#define MAX_LOGIN_ATTEMPTS 5
#define LOCKOUT_MS 30000

// API tokens — long-lived bearer credentials for headless callers
// (Home Assistant rest_command, CI smoke tests, scripts). Only the
// SHA-256 hash is stored — plaintext is shown to the user once at
// creation time and never returned again.
//
// Single slot for now. NVS key "apiTok" holds the 64-char hex hash
// or empty string. Multi-token support is a non-breaking change to
// this same storage if/when needed.
#include "mbedtls/sha256.h"
#include "src/diag/telemetry.h"
#include "src/diag/event_ring.h"
#include "src/diag/state_timeline.h"

// Optional compile-time API token bake — generated from ~/.heatsync-token
// by scripts/gen-api-token-secret.sh. Only the SHA-256 hash and the
// 8-char prefix are baked in (the plaintext never enters the binary).
// Used to seed NVS on a fresh / wiped device so headless callers
// (Home Assistant rest_command, CI smoke tests) keep working without
// the user having to generate a new token after every flash.
#if __has_include("src/build/api_token_secret.h")
  #include "src/build/api_token_secret.h"
#endif

static char apiTokenHash[65] = {0};
// First 8 chars of plaintext, kept in RAM only between generation and
// the dismissal of the "save your token" UI. NEVER persisted.
static char apiTokenPrefix[9] = {0};

static void sha256Hex(const char *in, size_t len, char outHex[65]) {
    uint8_t buf[32];
    // 2026-06-15: was using the generic mbedtls_md_ API which calls
    // mbedtls_md_setup() — that does an INTERNAL HEAP ALLOCATION for
    // the underlying SHA-256 context. Under sustained load with internal
    // SRAM tight (~9 KB free is normal on this build), the allocation
    // can fail silently. The original code didn't check return values,
    // so subsequent mbedtls_md_starts() dereferenced a NULL ctx and
    // panicked the chip on every authenticated HTTP request. Captured
    // 2026-06-15 in a backtrace from /api/diagnose via the poller —
    // requireAuth() → validateBearerToken() → sha256Hex() crashed in
    // mbedtls_sha256_starts.
    //
    // Switching to the low-level mbedtls_sha256_* API which uses a
    // stack-allocated context — zero heap involvement, can never fail
    // for memory reasons.
    mbedtls_sha256_context ctx;
    mbedtls_sha256_init(&ctx);
    mbedtls_sha256_starts(&ctx, 0);   // 0 = SHA-256 (not SHA-224)
    mbedtls_sha256_update(&ctx, (const uint8_t *)in, len);
    mbedtls_sha256_finish(&ctx, buf);
    mbedtls_sha256_free(&ctx);
    for (int i = 0; i < 32; i++) snprintf(&outHex[i * 2], 3, "%02x", buf[i]);
    outHex[64] = '\0';
}

static void loadApiToken() {
    Preferences p;
    p.begin("heatsync", true);
    String h = p.getString("apiTok", "");
    p.end();

#if defined(HEATSYNC_API_TOKEN_HASH)
    // Developer convenience: when this binary was baked from a local
    // ~/.heatsync-token, the bake is authoritative on every boot.
    // - Fresh / wiped NVS → write the bake, headless callers work
    //   immediately after flash.
    // - Stale hash from a previous firmware (which is what we hit on
    //   the AtomS3R: NVS survived a partition-table rewrite but the
    //   plaintext that produced its hash was long lost) → overwrite
    //   with the known one.
    // - Already in sync → skip the NVS write to spare flash wear.
    // To manage tokens via the UI instead, delete ~/.heatsync-token
    // and rebuild; the bake disappears and NVS-stored tokens stick.
    if (h != HEATSYNC_API_TOKEN_HASH) {
        Preferences pw;
        pw.begin("heatsync", false);
        pw.putString("apiTok", HEATSYNC_API_TOKEN_HASH);
        pw.end();
        EVT_I("api-token · synced to build-time bake (was %s)",
              h.length() == 64 ? "different hash" : "empty");
    }
    strncpy(apiTokenHash, HEATSYNC_API_TOKEN_HASH, 64);
    apiTokenHash[64] = '\0';
    #if defined(HEATSYNC_API_TOKEN_PREFIX)
    strncpy(apiTokenPrefix, HEATSYNC_API_TOKEN_PREFIX, 8);
    apiTokenPrefix[8] = '\0';
    #endif
    return;
#endif

    if (h.length() == 64) {
        strncpy(apiTokenHash, h.c_str(), 64);
        apiTokenHash[64] = '\0';
    } else {
        apiTokenHash[0] = '\0';
    }
}

static void saveApiTokenHash(const char *hash) {
    Preferences p;
    p.begin("heatsync", false);
    if (hash && *hash) p.putString("apiTok", hash);
    else               p.remove("apiTok");
    p.end();
    if (hash && *hash) {
        strncpy(apiTokenHash, hash, 64);
        apiTokenHash[64] = '\0';
    } else {
        apiTokenHash[0] = '\0';
    }
}

// Bearer-token check. Hash the plaintext from the Authorization header
// and compare against the stored hash in constant time. Returns true
// only when a non-empty token is configured AND the bearer matches.
//
// Plain-string variant used by isApiTokenAuthed() AND by the SSE
// listener (separate WiFiServer on port 81) where we read the
// Authorization header from the raw socket rather than via the
// WebServer's helper. Exported via web_server.h.
bool validateBearerToken(const String &plain) {
    if (apiTokenHash[0] == '\0') return false;
    if (plain.length() < 16 || plain.length() > 128) return false;
    char got[65];
    sha256Hex(plain.c_str(), plain.length(), got);
    uint8_t diff = 0;
    for (int i = 0; i < 64; i++) diff |= (uint8_t)(got[i] ^ apiTokenHash[i]);
    return diff == 0;
}

static bool isApiTokenAuthed() {
    if (!server.hasHeader("Authorization")) return false;
    String h = server.header("Authorization");
    if (!h.startsWith("Bearer ")) return false;
    String plain = h.substring(7);
    plain.trim();
    return validateBearerToken(plain);
}

static void generateToken() {
    const char chars[] = "abcdefghijklmnopqrstuvwxyz0123456789";
    for (int i = 0; i < SESSION_TOKEN_LEN; i++) {
        sessionToken[i] = chars[esp_random() % (sizeof(chars) - 1)];
    }
    sessionToken[SESSION_TOKEN_LEN] = '\0';
    Preferences p;
    p.begin("heatsync", false);
    p.putString("session", sessionToken);
    p.end();
}

static void loadSession() {
    Preferences p;
    p.begin("heatsync", true);
    String tok = p.getString("session", "");
    p.end();
    if (tok.length() == SESSION_TOKEN_LEN) {
        strncpy(sessionToken, tok.c_str(), SESSION_TOKEN_LEN);
        sessionToken[SESSION_TOKEN_LEN] = '\0';
    } else {
        generateToken();
    }
}

static bool isAuthenticated() {
    if (!server.hasHeader("Cookie")) return false;
    String cookie = server.header("Cookie");
    String expected = String("session=") + sessionToken;
    int idx = cookie.indexOf(expected);
    if (idx < 0) return false;
    int endIdx = idx + expected.length();
    if (endIdx < (int)cookie.length() && cookie[endIdx] != ';' && cookie[endIdx] != ' ') {
        return false;
    }
    return true;
}

static void redirectLogin() {
    server.sendHeader("Location", "/login");
    server.send(302, "text/plain", "Redirecting…");
}

// Rolling counter of HTTP requests that reached requireAuth(). Read
// by HaBridge::publishDiagnostics() and emitted on a /_diag/ topic so
// we can spot WebServer hangs (count flatlines while loop_per_sec is
// still healthy = WebServer task is wedged but main loop is fine).
volatile uint32_t httpReqCount = 0;

HaBridge *getHaBridge() { return haPtr; }

bool requireAuth() {
    __atomic_fetch_add(&httpReqCount, 1, __ATOMIC_RELAXED);  // C++20: volatile T++ deprecated
    if (isAuthenticated()) return true;
    // Long-lived API bearer tokens — for CI smoke tests, HA rest_command,
    // scripts. Generated via Settings → API token, hashed-only at rest.
    if (isApiTokenAuthed()) return true;
    // Demo mode (`?demo=1`) bypasses auth for HTML pages — the demo.js shim
    // stubs out all /api/* fetches client-side, so no real data is exposed.
    if (server.arg("demo") == "1" && !server.uri().startsWith("/api/")) {
        return true;
    }
    if (server.uri().startsWith("/api/")) {
        server.send(401, "text/plain", "Auth required");
    } else {
        redirectLogin();
    }
    return false;
}

// ─── Pages (inline for phase 1; gzipped pipeline arrives with onboarding) ──

static const char LOGIN_HTML[] PROGMEM =
    UI_HEAD("Sign in — HeatSync")
    R"H(<body>
<style>
 body{display:grid;place-items:center;padding:1.5rem;position:relative;overflow-x:hidden}
 /* Soft cyan radial glow behind the login card — first-touch moment. */
 body::before{content:'';position:fixed;inset:0;pointer-events:none;
  background:radial-gradient(ellipse 60vw 50vh at 50% 25%, rgba(34,211,238,.08) 0%, transparent 70%)}
 .login{width:min(92vw,22rem);background:var(--card);border:1px solid var(--border);
  border-radius:var(--r-lg);padding:2.5rem 1.75rem 1.75rem;
  box-shadow:0 24px 60px -20px rgba(0,0,0,.55), 0 0 0 1px rgba(34,211,238,.04);
  animation:fade-in .5s ease-out both;position:relative;z-index:1}
 .login .login-mark{width:56px;height:56px;border-radius:14px;background:#0f172a;
  display:flex;align-items:center;justify-content:center;margin:0 auto 1.25rem;
  box-shadow:0 0 0 1px rgba(34,211,238,.14), 0 0 24px rgba(34,211,238,.18)}
 .login .login-mark svg{width:42px;height:42px}
 .login h1{font-size:1.45rem;font-weight:600;margin:0 0 .25rem;color:var(--text);
  letter-spacing:-.02em;text-align:center}
 .login p{color:var(--text-2);font-size:.92rem;margin:0 0 1.5rem;text-align:center}
 .login button{margin-top:1rem;width:100%}
 .login .err{color:var(--bad);margin-top:.7rem;font-size:.85rem;text-align:center}
</style>
<div class='login'>
 <div class='login-mark'>
  <svg viewBox='0 0 64 64' aria-hidden='true'>
   <path d='M12 24 Q22 14 32 24 T52 24' stroke='#22d3ee' stroke-width='4' fill='none' stroke-linecap='round'/>
   <path d='M12 44 Q22 34 32 44 T52 44' stroke='#22d3ee' stroke-width='4' fill='none' stroke-linecap='round' opacity='.55'/>
   <circle cx='32' cy='34' r='3.5' fill='#22d3ee'/>
  </svg>
 </div>
 <h1>HeatSync</h1>
 <p>Sign in to manage your heat pump.</p>
 <form method='post' action='/login'>
  <label for='pw'>Password</label>
  <input id='pw' type='password' name='password' autofocus autocomplete='current-password'>
  <button class='btn primary'>Sign in</button>
  <div id='loginErr' class='err' hidden>Wrong password</div>
 </form>
 <script>if(location.search.includes('error=1'))loginErr.hidden=false</script>
 <div style='display:flex;align-items:center;gap:.5rem;margin:1.25rem 0 .25rem;color:var(--text-3);font-size:.78rem'>
  <span style='flex:1;height:1px;background:var(--border)'></span>
  <span style='letter-spacing:.05em'>OR</span>
  <span style='flex:1;height:1px;background:var(--border)'></span>
 </div>
 <a href='/?demo=1' class='btn ghost' style='display:flex;width:100%;text-decoration:none;border:1px solid var(--border)'>
  <span style='display:flex;align-items:center;gap:.5rem;justify-content:center'>
   <svg class='ico'><use href='/icons.svg#sparkles'/></svg> See the demo
  </span>
 </a>
 <p style='color:var(--text-3);font-size:.78rem;text-align:center;margin:.6rem 0 0'>
  Try the UI with synthetic data — no hardware needed.
 </p>
</div>
</body></html>)H";


// All HTML pages are stored gzipped in PROGMEM (see scripts/gzip-assets.py
// + src/build/web_assets_gz.h). Each page goes from ~10-70 KB raw to
// ~3-22 KB gzipped (~32% of raw on average) and the browser unzips on
// the fly via the Content-Encoding header. Saves ~200 KB of flash.
void sendHtml(const uint8_t *gz, size_t gzLen, int code) {
    server.sendHeader("Content-Encoding", "gzip");
    server.send_P(code, "text/html",
                  reinterpret_cast<PGM_P>(gz), gzLen);
}

// CSS / JS / icon sprite are stored gzipped in PROGMEM (see
// scripts/gzip-assets.py + src/build/web_assets_gz.h). gzip -9 takes the
// three text assets from ~71 KB to ~21 KB; the browser decompresses
// transparently from the Content-Encoding header.
static void handleStyle() {
    // 1 h cache. UI_HEAD appends ?v=FW_VERSION as a cache-buster so
    // fresh firmware still lands the new CSS on the very next page
    // load — no stale UI after an update. Only per-session repeats
    // hit the cache; every fresh dashboard visit still validates.
    server.sendHeader("Cache-Control", "public, max-age=3600");
    server.sendHeader("Content-Encoding", "gzip");
    server.send_P(200, "text/css",
                  reinterpret_cast<PGM_P>(UI_BASE_CSS_GZ), UI_BASE_CSS_GZ_LEN);
}

static void handleDemoJs() {
    server.sendHeader("Cache-Control", "public, max-age=300");
    server.sendHeader("Content-Encoding", "gzip");
    server.send_P(200, "application/javascript",
                  reinterpret_cast<PGM_P>(UI_DEMO_JS_GZ), UI_DEMO_JS_GZ_LEN);
}

// Shared helpers — slider renderer + delegated event handlers. Hoisted
// out of the three detail pages where they used to be copy-pasted. See
// UI_HELPERS_JS in ui_styles.cpp.
static void handleHeatsyncJs() {
    server.sendHeader("Cache-Control", "public, max-age=300");
    server.sendHeader("Content-Encoding", "gzip");
    server.send_P(200, "application/javascript",
                  reinterpret_cast<PGM_P>(UI_HELPERS_JS_GZ), UI_HELPERS_JS_GZ_LEN);
}

// Per-page JS — extracted from the corresponding *_HTML PROGMEM blob
// so the JS lives in a `.js` file that IDEs + agents can lint instead
// of being embedded in a C++ raw string. Each page loads its sibling
// `.js` via `<script src='/<page>.js'></script>` at the bottom of the
// HTML. Helper used by every page-JS route's lambda below; keeps each
// registration to one line.
void serveGzippedJs(const uint8_t *data, size_t len) {
    server.sendHeader("Cache-Control", "public, max-age=300");
    server.sendHeader("Content-Encoding", "gzip");
    server.send_P(200, "application/javascript",
                  reinterpret_cast<PGM_P>(data), len);
}

// Lucide icon sprite — single SVG file containing every UI symbol. Pages
// reference icons via `<svg class='ico'><use href='/icons.svg#name'/></svg>`.
// Long cache: icons change rarely and the symbol ids never break compat.
static void handleIconsSvg() {
    server.sendHeader("Cache-Control", "public, max-age=86400");
    server.sendHeader("Content-Encoding", "gzip");
    server.send_P(200, "image/svg+xml",
                  reinterpret_cast<PGM_P>(ICON_SPRITE_SVG_GZ), ICON_SPRITE_SVG_GZ_LEN);
}

// Tiny SVG favicon — two sync waves over a cyan dot on the app's dark
// slate. Renders cleanly at 16 px through to retina sizes. Served at both
// /favicon.svg (modern, referenced from UI_HEAD) and /favicon.ico (the
// path browsers request by default when no <link rel="icon"> is honoured).
static const char FAVICON_SVG[] PROGMEM =
    "<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 64 64'>"
    "<rect width='64' height='64' rx='14' fill='#0f172a'/>"
    "<path d='M12 24 Q22 14 32 24 T52 24' stroke='#22d3ee' stroke-width='4' "
    "fill='none' stroke-linecap='round'/>"
    "<path d='M12 44 Q22 34 32 44 T52 44' stroke='#22d3ee' stroke-width='4' "
    "fill='none' stroke-linecap='round' opacity='.55'/>"
    "<circle cx='32' cy='34' r='3.5' fill='#22d3ee'/>"
    "</svg>";

static void handleFavicon() {
    server.sendHeader("Cache-Control", "public, max-age=86400");
    server.send_P(200, "image/svg+xml", FAVICON_SVG);
}

// ─── Route handlers ────────────────────────────────────────────────────────

static void handleLoginPage() {
    sendHtml(LOGIN_HTML_GZ, LOGIN_HTML_GZ_LEN);
}

static void handleLoginPost() {
    if (loginFailures >= MAX_LOGIN_ATTEMPTS) {
        uint32_t elapsed = millis() - lockoutStartMs;
        if (elapsed < LOCKOUT_MS) {
            server.send(429, "text/plain", "Locked out — try again in 30 s");
            return;
        }
        loginFailures = 0;
    }
    String pw = server.arg("password");
    if (pw == cfgPtr->authPassword) {
        loginFailures = 0;
        // Don't rotate the token on every login — the global token is shared
        // by all logged-in devices, and regenerating it here would kick all
        // other browsers off (the Mac and the Pixel can't be signed in at
        // the same time otherwise). The token is created once on first boot
        // by loadSession() and persists in NVS across reboots/OTAs.
        String cookie = String("session=") + sessionToken +
                        "; Path=/; HttpOnly; SameSite=Strict; Max-Age=604800";
        server.sendHeader("Set-Cookie", cookie);
        server.sendHeader("Location", "/");
        server.send(302, "text/plain", "OK");
    } else {
        if (++loginFailures >= MAX_LOGIN_ATTEMPTS) lockoutStartMs = millis();
        server.sendHeader("Location", "/login?error=1");
        server.send(302, "text/plain", "Bad password");
    }
}

static void handleLogout() {
    server.sendHeader("Set-Cookie", "session=; Path=/; HttpOnly; Max-Age=0");
    server.sendHeader("Location", "/login");
    server.send(302, "text/plain", "Logged out");
}

static void handleDashboard() {
    if (!requireAuth()) return;
    // Demo mode skips the wizard redirect — it's the dashboard view we
    // want to show off, not an empty setup flow.
    bool demo = server.arg("demo") == "1";
    if (!demo && cfgPtr && !cfgPtr->onboarded) {
        server.sendHeader("Location", "/wizard");
        server.send(302, "text/plain", "Setup pending");
        return;
    }
    sendHtml(DASHBOARD_HTML_GZ, DASHBOARD_HTML_GZ_LEN);
}



// 301 redirect helper for the URL renames. Old bookmarks (/update,
// /ble, /system) still resolve, browsers cache the redirect once.
static void redirectTo(const char *path) {
    server.sendHeader("Location", path);
    server.send(301, "text/plain", "");
}

// ─── Wizard endpoints ──────────────────────────────────────────────────────

static void handleApiWizardMqttTest() {
    if (!requireAuth()) return;
    String host = server.arg("mqttHost");
    int    port = server.arg("mqttPort").toInt();
    String user = server.arg("mqttUser");
    String pass = server.arg("mqttPass");
    if (port < 1 || port > 65535) port = 1883;
    auto r = mqtt::test(host.c_str(), (uint16_t)port,
                        user.c_str(), pass.c_str());
    char buf[160];
    if (r.ok) {
        server.send(200, "application/json", "{\"ok\":true}");
    } else {
        // Escape quotes in the error message to keep JSON well-formed.
        String e = r.error;
        e.replace("\"", "'");
        snprintf(buf, sizeof(buf), "{\"ok\":false,\"error\":\"%s\"}", e.c_str());
        server.send(200, "application/json", buf);
    }
}

static void handleApiWizardHaCheck() {
    if (!requireAuth()) return;
    if (!haPtr || !mqtt::isConnected()) {
        server.send(200, "application/json",
                    "{\"status\":\"\",\"ageMs\":0}");
        return;
    }
    const char *s = haPtr->lastHaStatus();
    uint32_t ageMs = haPtr->lastHaStatusMs() ?
                      (millis() - haPtr->lastHaStatusMs()) : 0;
    char buf[96];
    snprintf(buf, sizeof(buf),
        "{\"status\":\"%s\",\"ageMs\":%lu}",
        s, (unsigned long)ageMs);
    server.send(200, "application/json", buf);
}

static void handleApiWizardNames() {
    if (!requireAuth()) return;
    int saved = 0;
    for (int i = 0; i < server.args(); i++) {
        const String &name = server.argName(i);
        const String &val  = server.arg(i);
        if (name.length() == 0 || val.length() == 0) continue;
        device_names::set(std::string(name.c_str()), val);
        saved++;
    }
    Serial.printf("[wizard] saved %d name(s)\n", saved);

    // Re-publish HA discovery so new names take effect immediately.
    if (haPtr) haPtr->onMqttConnected();

    char buf[48];
    snprintf(buf, sizeof(buf), "{\"ok\":true,\"saved\":%d}", saved);
    server.send(200, "application/json", buf);
}

static void handleApiWizardComplete() {
    if (!requireAuth()) return;
    cfgPtr->onboarded = true;
    saveHvacConfig(*cfgPtr);
    Serial.println(F("[wizard] complete"));
    server.send(200, "application/json", "{\"ok\":true}");
}

// ─── BLE sensor endpoints ──────────────────────────────────────────────────

static const char *kindToStr(BleSensorKind k) {
    switch (k) {
        case BleSensorKind::Xiaomi_ATC:  return "Xiaomi_ATC";
        case BleSensorKind::Govee_H5075: return "Govee_H5075";
        case BleSensorKind::BTHome_v2:   return "BTHome_v2";
        default:                         return "Unknown";
    }
}

static void appendFloatOrNull(String &s, float v) {
    if (std::isnan(v)) { s += "null"; return; }
    char buf[16];
    snprintf(buf, sizeof(buf), "%.2f", v);
    s += buf;
}

static void handleApiBleSensors() {
    if (!requireAuth()) return;
    String body = "{\"sensors\":[";
    auto sensors = bleSensors();
    uint32_t now = millis();
    bool first = true;
    for (const auto &s : sensors) {
        if (!first) body += ',';
        first = false;
        uint32_t age = now - s.lastSeenMs;
        body += "{\"mac\":\"";   body += s.mac.c_str(); body += "\",";
        body += "\"name\":\"";   body += s.name.c_str(); body += "\",";
        body += "\"kind\":\"";   body += kindToStr(s.kind); body += "\",";
        body += "\"temperatureC\":"; appendFloatOrNull(body, s.temperatureC); body += ',';
        body += "\"humidity\":"; appendFloatOrNull(body, s.humidity); body += ',';
        body += "\"battery\":";  appendFloatOrNull(body, s.battery); body += ',';
        body += "\"rssi\":";     body += String((int)s.rssi); body += ',';
        body += "\"ageMs\":";    body += String((unsigned long)age); body += ',';
        body += "\"paired\":";   body += (s.paired ? "true" : "false");
        body += "}";
    }
    body += "],\"freshest\":";
    auto f = bleFreshest();
    if (f.found) {
        body += "{\"found\":true,\"temperatureC\":";
        appendFloatOrNull(body, f.temperatureC);
        body += ",\"ageMs\":";   body += String((unsigned long)f.ageMs);
        body += ",\"mac\":\"";   body += f.mac.c_str();
        body += "\",\"name\":\""; body += f.name.c_str();
        body += "\"}";
    } else {
        body += "{\"found\":false}";
    }
    body += "}";
    server.send(200, "application/json", body);
}

static void handleApiBlePair() {
    if (!requireAuth()) return;
    String mac  = server.arg("mac");
    String name = server.arg("name");
    if (mac.length() != 17) {
        server.send(400, "application/json", "{\"ok\":false,\"error\":\"bad mac\"}");
        return;
    }
    blePair(std::string(mac.c_str()), name);
    server.send(200, "application/json", "{\"ok\":true}");
}

static void handleApiBleUnpair() {
    if (!requireAuth()) return;
    String mac = server.arg("mac");
    bool ok = bleUnpair(std::string(mac.c_str()));
    char buf[32];
    snprintf(buf, sizeof(buf), "{\"ok\":%s}", ok ? "true" : "false");
    server.send(200, "application/json", buf);
}



// ─── Debug endpoints for remote diagnosis ─────────────────────────────────

// resetReasonStr lives in src/diag/boot_log.{h,cpp} — see that header
// for the rationale. Used here (system info JSON, markdown export)
// plus by the boot logger.

static void handleApiSystem() {
    if (!requireAuth()) return;
    uint64_t mac = ESP.getEfuseMac();
    char macStr[24];
    snprintf(macStr, sizeof(macStr),
        "%02llx:%02llx:%02llx:%02llx:%02llx:%02llx",
        (mac >> 0) & 0xFF, (mac >> 8) & 0xFF, (mac >> 16) & 0xFF,
        (mac >> 24) & 0xFF, (mac >> 32) & 0xFF, (mac >> 40) & 0xFF);

    uint32_t up = millis() / 1000;
    uint32_t d = up / 86400, h = (up % 86400) / 3600, m = (up % 3600) / 60, s = up % 60;

    extern volatile uint32_t loopCounter;
    extern volatile uint32_t loopLastMs;
    uint32_t lc      = loopCounter;
    uint32_t lcAgeMs = millis() - loopLastMs;
    // Chip on-die temp + current WiFi RSSI — surfaced on the Device
    // info page so users can spot a hot/poorly-cooled controller or a
    // marginal signal at a glance. temperatureRead() returns °C, RSSI
    // is dBm (negative; closer to 0 = stronger).
    float chipTemp = temperatureRead();
    int   rssi     = WiFi.RSSI();
    // BSSID + channel + auth — together identify which physical AP
    // the device latched onto, which is invaluable in a mesh setup
    // where the device might roam onto a far node. wifi_second_chan
    // = 1 indicates the AP is using 40 MHz channel bonding.
    String bssid   = WiFi.BSSIDstr();
    int    channel = WiFi.channel();
    // RSSI snapshot with BLE temporarily paused — if the value differs
    // markedly from the live one, antenna contention is the culprit.
    // Capped to avoid serial/diagnose latency: only computed on the
    // first 5 minutes after boot, then cached.
    static int rssiQuietCached = 0;
    static bool rssiQuietDone  = false;
    if (!rssiQuietDone && millis() > 60000 && millis() < 5 * 60000) {
        blePauseScan();
        delay(150);                     // settle, take a fresh beacon
        rssiQuietCached = WiFi.RSSI();
        bleResumeScan();
        rssiQuietDone = true;
    }

    // Per-core CPU load %. Populated by sampleCpuLoad() every 5 s from
    // idle-hook counters declared in samsung_controller.ino. Core 1 is
    // where the Arduino loopTask runs; Core 0 hosts WiFi/lwIP/BT-host
    // plus our carbon/weather/updater worker tasks. Pre-yield-fix,
    // cpuLoad1 was ~100; we expect it to drop dramatically.
    extern volatile float cpuLoad[2];
    float cpu0 = cpuLoad[0], cpu1 = cpuLoad[1];

    char buf[960];
    snprintf(buf, sizeof(buf),
        "{\"fw\":\"%s\",\"chipModel\":\"%s\",\"chipRev\":%d,\"chipCores\":%d,"
        "\"mac\":\"%s\",\"flashSize\":%lu,\"sdkVersion\":\"%s\","
        "\"uptimeSec\":%lu,\"uptimeStr\":\"%lud %luh %lum %lus\","
        "\"resetReason\":\"%s\","
        "\"chipTempC\":%.1f,\"wifiRssi\":%d,"
        "\"wifiBssid\":\"%s\",\"wifiChannel\":%d,\"wifiRssiQuiet\":%d,"
        "\"cpuLoad0\":%.1f,\"cpuLoad1\":%.1f,"
        "\"heap\":{\"free\":%lu,\"minFree\":%lu,\"largestBlock\":%lu,\"size\":%lu,"
                  "\"psramFree\":%lu,\"psramSize\":%lu,"
                  "\"psramFound\":%s,\"psramSizeArduino\":%lu},"
        "\"loop\":{\"count\":%lu,\"sinceMs\":%lu}}",
        FW_VERSION,
        ESP.getChipModel(), ESP.getChipRevision(), ESP.getChipCores(),
        macStr, (unsigned long)ESP.getFlashChipSize(), ESP.getSdkVersion(),
        (unsigned long)up, (unsigned long)d, (unsigned long)h, (unsigned long)m, (unsigned long)s,
        resetReasonStr(esp_reset_reason()),
        chipTemp, rssi,
        bssid.c_str(), channel, rssiQuietCached,
        cpu0, cpu1,
        (unsigned long)ESP.getFreeHeap(),
        (unsigned long)ESP.getMinFreeHeap(),
        (unsigned long)ESP.getMaxAllocHeap(),
        (unsigned long)ESP.getHeapSize(),
        (unsigned long)heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
        (unsigned long)heap_caps_get_total_size(MALLOC_CAP_SPIRAM),
        psramFound() ? "true" : "false",
        (unsigned long)ESP.getPsramSize(),
        (unsigned long)lc,
        (unsigned long)lcAgeMs);
    server.send(200, "application/json", buf);
}

static void handleApiEvents() {
    if (!requireAuth()) return;
    String body = "{\"now\":";
    body += String((unsigned long)millis());
    auto appendEntry = [&body](const EvtEntry *e, bool persistent) {
        body += "{\"t\":"; body += String((unsigned long)e->tsMs);
        body += ",\"lvl\":"; body += String((int)e->level);
        body += ",\"p\":"; body += persistent ? "true" : "false";
        body += ",\"m\":\"";
        for (const char *p = e->msg; *p; p++) {
            if (*p == '\\' || *p == '"') body += '\\';
            body += *p;
        }
        body += "\"}";
    };
    body += ",\"events\":[";
    size_t n = eventLogCount();
    bool first = true;
    for (size_t i = 0; i < n; i++) {
        const EvtEntry *e = eventLogAt(i);
        if (!e) continue;
        if (!first) body += ',';
        first = false;
        appendEntry(e, false);
    }
    body += "],\"persistent\":[";
    size_t pn = persistedEventCount();
    first = true;
    for (size_t i = 0; i < pn; i++) {
        const EvtEntry *e = persistedEventAt(i);
        if (!e) continue;
        if (!first) body += ',';
        first = false;
        appendEntry(e, true);
    }
    body += "]}";
    server.send(200, "application/json", body);
}

// GET /api/events/recent?since=ms&level=N — PSRAM-backed event ring.
// Returns JSONL (one event per line) of the last ~8000 events captured
// in PSRAM. Unlike /api/events (which uses the small 80-entry SRAM
// ring + 16-entry NVS persisted ring), this exposes the full
// post-2026-06-16 ring with INFO included. Query params:
//   since=N    only events with timestampMs >= N (default 0 = all)
//   level=N    only events with level >= N (0=INFO 1=WARN 2=ERROR)
//              default 0 (return all levels)
//   limit=N    cap on rows returned (default 2000, max 8192)
//
// JSONL format keeps memory bounded — one line per event, streamed
// via sendContent so we never allocate the full response body in RAM.
static void handleApiEventsRecent() {
    if (!requireAuth()) return;
    const uint32_t sinceMs = (uint32_t)server.arg("since").toInt();
    const int      minLvl  = server.arg("level").toInt();
    size_t maxN  = (size_t)server.arg("limit").toInt();
    if (maxN == 0)         maxN = 2000;
    if (maxN > 8192)       maxN = 8192;

    server.setContentLength(CONTENT_LENGTH_UNKNOWN);
    server.send(200, "application/x-ndjson", "");

    // Snapshot into a small heap buffer — caller's `limit` bounds it.
    // 144-byte records × 2000 default = 288 KB worst case. That's
    // bigger than internal heap! We'd land in PSRAM via the default
    // allocator at this size. To be safe with the user's `limit` we
    // chunk: snapshot up to 256 records at a time, stream them, repeat.
    // (8192 / 256 = 32 chunks max, each ~37 KB.)
    constexpr size_t CHUNK = 256;
    eventRing::Record *chunk = (eventRing::Record *)heap_caps_malloc(
        CHUNK * sizeof(eventRing::Record), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!chunk) {
        server.sendContent("{\"error\":\"alloc failed\"}\n");
        return;
    }

    // Snapshot the whole ring once into our chunk buffer in passes —
    // but the ring API gives us oldest-first. We'll grab up to maxN
    // most-recent records, then walk them.
    const size_t totalAvail = eventRing::recordCount();
    const size_t toFetch    = totalAvail < maxN ? totalAvail : maxN;
    // Get the most-recent `toFetch` records. We can do this by
    // requesting the full snapshot up to toFetch — internally the
    // ring returns oldest-first of the last `toFetch` records.
    // For chunked streaming, we have to fetch all-at-once then stream
    // in batches. Allocate one big PSRAM buffer for this.
    eventRing::Record *all = (eventRing::Record *)heap_caps_malloc(
        toFetch * sizeof(eventRing::Record), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!all) {
        heap_caps_free(chunk);
        server.sendContent("{\"error\":\"alloc failed\"}\n");
        return;
    }
    const size_t got = eventRing::snapshot(all, toFetch);

    char line[256];
    for (size_t i = 0; i < got; i++) {
        const eventRing::Record &r = all[i];
        if (r.timestampMs < sinceMs) continue;
        if (r.level < minLvl)        continue;
        // Stream-format one line at a time. JSONL is a single object per line.
        int off = snprintf(line, sizeof(line),
                           "{\"t\":%lu,\"l\":%u,\"m\":\"",
                           (unsigned long)r.timestampMs, (unsigned)r.level);
        // Escape just the JSON minimum.
        for (const char *p = r.msg; *p && off < (int)sizeof(line) - 6; p++) {
            if (*p == '\\' || *p == '"') line[off++] = '\\';
            line[off++] = *p;
        }
        if (off < (int)sizeof(line) - 3) {
            line[off++] = '"'; line[off++] = '}'; line[off++] = '\n';
        }
        server.sendContent(line, off);
    }
    heap_caps_free(all);
    heap_caps_free(chunk);
}

// GET /api/history?metric=NAME&since=Nsec&res=auto|sec|min|hr
// Returns binary time-series. Wire format:
//   header: 8 bytes "HSHIST00" + 2 bytes record_count_be
//   then `record_count` × 8-byte records: <ts_be_u32><val_be_i32>
// val is value × 100 fixed-point. Use -2^31 (0x80000000) for "no data".
// Tiny shape minimises ESP CPU and dashboard parse time.
//
// Query params:
//   metric=NAME   required (e.g. flowActual, outdoorTemp)
//   since=Nsec    optional, default 0 = full ring
//   res=auto      auto-pick from `since`, or explicit: sec / min / hr
//   limit=N       cap on rows (default 4096, max 4096 to fit RAM)
static void handleApiHistory() {
    if (!requireAuth()) return;
    String metricStr = server.arg("metric");
    const uint32_t sinceSec = (uint32_t)server.arg("since").toInt();
    String resStr   = server.arg("res");
    size_t maxN     = (size_t)server.arg("limit").toInt();
    if (maxN == 0 || maxN > 4096) maxN = 4096;

    const uint16_t id = telemetry::metricByName(metricStr.c_str());
    if (id == 0) {
        server.send(400, "text/plain", "unknown metric");
        return;
    }
    telemetry::Resolution res;
    if      (resStr == "sec")  res = telemetry::RES_SECOND;
    else if (resStr == "min")  res = telemetry::RES_MINUTE;
    else if (resStr == "hr")   res = telemetry::RES_HOUR;
    else {
        // auto — pick from `since`. If since=0, default to 1h window.
        const uint32_t window = sinceSec ? (uint32_t)(millis()/1000 - sinceSec) : 3600;
        res = telemetry::pickResolution(window);
    }

    // Allocate output buffer in PSRAM (binary, sequential — perfect fit).
    telemetry::Sample *samples = (telemetry::Sample *)heap_caps_malloc(
        maxN * sizeof(telemetry::Sample), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!samples) {
        server.send(503, "text/plain", "alloc failed");
        return;
    }
    const size_t got = telemetry::snapshot(id, res, sinceSec, samples, maxN);

    // Compose binary response. 10 bytes header + 8 bytes per record.
    const size_t bodyLen = 10 + got * 8;
    server.setContentLength(bodyLen);
    server.send(200, "application/octet-stream", "");
    uint8_t hdr[10] = { 'H','S','H','I','S','T','0','0', 0, 0 };
    hdr[8] = (uint8_t)(got >> 8);
    hdr[9] = (uint8_t)(got & 0xff);
    server.sendContent((const char *)hdr, 10);

    // Stream records in 64-record chunks to bound stack use.
    constexpr size_t CHUNK_RECS = 64;
    uint8_t outBuf[CHUNK_RECS * 8];
    for (size_t i = 0; i < got; i += CHUNK_RECS) {
        const size_t n = (got - i) > CHUNK_RECS ? CHUNK_RECS : (got - i);
        for (size_t j = 0; j < n; j++) {
            const telemetry::Sample &s = samples[i + j];
            uint8_t *o = &outBuf[j * 8];
            o[0] = (uint8_t)(s.timestampSec >> 24);
            o[1] = (uint8_t)(s.timestampSec >> 16);
            o[2] = (uint8_t)(s.timestampSec >> 8);
            o[3] = (uint8_t)(s.timestampSec);
            o[4] = (uint8_t)(s.valueScaled >> 24);
            o[5] = (uint8_t)(s.valueScaled >> 16);
            o[6] = (uint8_t)(s.valueScaled >> 8);
            o[7] = (uint8_t)(s.valueScaled);
        }
        server.sendContent((const char *)outBuf, n * 8);
    }
    heap_caps_free(samples);
}



// GET /api/wifi/scan — runs a blocking ~2-3 s scan and returns the
// list of APs visible to the chip, sorted by RSSI desc. Used by the
// /config/device-info Network card to let the user pick which AP to
// lock to on a mesh setup. Blocking is OK for a user-triggered scan.
// GET /api/net/probe?host=api.open-meteo.com — full network-layer
// diagnostic. Separately tests DNS, raw TCP, AND TLS handshake.
// Captures the mbedTLS error code when the handshake fails so we
// can distinguish "server cert problem" from "cipher mismatch" from
// "interception" from "out of memory".
static void handleApiNetProbe() {
    if (!requireAuth()) return;
    String host = server.arg("host");
    if (host.length() == 0) host = "api.open-meteo.com";

    // Phase 1 — DNS resolve via the IDF resolver
    uint32_t t0 = millis();
    IPAddress ip;
    bool dnsOk = WiFi.hostByName(host.c_str(), ip);
    uint32_t dnsMs = millis() - t0;

    // Phase 2 — raw TCP connect to port 443 (no TLS)
    int      tcpResult = 0;
    uint32_t tcpMs     = 0;
    if (dnsOk) {
        WiFiClient client;
        client.setTimeout(5000);
        uint32_t ts = millis();
        if (client.connect(ip, 443)) {
            tcpResult = 1;
            client.stop();
        }
        tcpMs = millis() - ts;
    } else {
        tcpResult = -1;
    }

    // Phase 3 — TLS handshake. We use WiFiClientSecure with
    // setInsecure() so cert validation isn't a confound. The connect
    // call includes both TCP and the full TLS ClientHello / ServerHello
    // / cert exchange / finished. lastError() returns the mbedTLS
    // negative error code on failure; errorMsg decodes it to a string.
    int      tlsResult = -1;
    uint32_t tlsMs     = 0;
    int      tlsErrCode = 0;
    char     tlsErrStr[80] = "";
    int      tlsHeapBefore = 0;
    int      tlsHeapAfter  = 0;
    if (tcpResult == 1) {
        tlsHeapBefore = ESP.getMaxAllocHeap();
        WiFiClientSecure tls;
        security::applyCaBundle(tls);
        tls.setHandshakeTimeout(8);
        tls.setTimeout(5000);
        uint32_t ts = millis();
        // Use hostname (not IP) so SNI works.
        if (tls.connect(host.c_str(), 443)) {
            tlsResult = 1;
            tls.stop();
        } else {
            tlsResult = 0;
            tlsErrCode = tls.lastError(tlsErrStr, sizeof(tlsErrStr));
        }
        tlsMs = millis() - ts;
        tlsHeapAfter = ESP.getMaxAllocHeap();
    }

    IPAddress gw  = WiFi.gatewayIP();
    IPAddress dns = WiFi.dnsIP();
    IPAddress mask = WiFi.subnetMask();

    // Escape any quotes / backslashes in tlsErrStr for valid JSON.
    String errStr(tlsErrStr);
    errStr.replace("\\", "\\\\");
    errStr.replace("\"", "\\\"");

    char buf[720];
    snprintf(buf, sizeof(buf),
        "{\"host\":\"%s\","
        "\"dns\":{\"ok\":%s,\"ip\":\"%s\",\"ms\":%lu},"
        "\"tcp443\":{\"ok\":%s,\"ms\":%lu},"
        "\"tls\":{\"ok\":%s,\"ms\":%lu,\"errCode\":%d,\"errMsg\":\"%s\","
                 "\"heapBefore\":%d,\"heapAfter\":%d},"
        "\"network\":{\"ip\":\"%s\",\"mask\":\"%s\",\"gateway\":\"%s\",\"resolver\":\"%s\"}}",
        host.c_str(),
        dnsOk ? "true" : "false", ip.toString().c_str(), (unsigned long)dnsMs,
        tcpResult == 1 ? "true" : "false", (unsigned long)tcpMs,
        tlsResult == 1 ? "true" : "false", (unsigned long)tlsMs,
        tlsErrCode, errStr.c_str(),
        tlsHeapBefore, tlsHeapAfter,
        WiFi.localIP().toString().c_str(),
        mask.toString().c_str(),
        gw.toString().c_str(),
        dns.toString().c_str());
    server.send(200, "application/json", buf);
}

static void handleApiWifiScan() {
    if (!requireAuth()) return;
    // ESP32's WiFi.scanNetworks() can be slow + briefly stalls the
    // current STA RX. That's fine for a deliberate scan request.
    int n = WiFi.scanNetworks(/*async*/false, /*hidden*/false,
                              /*passive*/false, /*max_per_chan*/300);
    String body; body.reserve(2048);
    body = "{\"results\":[";
    // Sort by RSSI desc — build an index map.
    int idx[24];
    int k = (n > 24) ? 24 : n;
    for (int i = 0; i < k; i++) idx[i] = i;
    for (int i = 0; i < k - 1; i++) {
        for (int j = i + 1; j < k; j++) {
            if (WiFi.RSSI(idx[j]) > WiFi.RSSI(idx[i])) {
                int t = idx[i]; idx[i] = idx[j]; idx[j] = t;
            }
        }
    }
    String currentBssid = WiFi.BSSIDstr();
    bool first = true;
    for (int i = 0; i < k; i++) {
        int p = idx[i];
        String bs = WiFi.BSSIDstr(p);
        if (!first) body += ',';
        first = false;
        body += "{\"ssid\":\""; body += WiFi.SSID(p);
        body += "\",\"bssid\":\""; body += bs;
        body += "\",\"rssi\":"; body += String(WiFi.RSSI(p));
        body += ",\"channel\":"; body += String(WiFi.channel(p));
        body += ",\"current\":"; body += (bs == currentBssid ? "true" : "false");
        body += "}";
    }
    body += "],\"currentBssid\":\""; body += currentBssid;
    body += "\",\"savedSsid\":\""; body += WiFi.SSID();
    body += "\",\"preferredBssid\":\"";
    body += (cfgPtr ? cfgPtr->preferredBssid : "");
    body += "\"}";
    WiFi.scanDelete();
    server.send(200, "application/json", body);
}

// POST /api/wifi/roam — force-evaluate the auto-roam logic right now,
// ignoring the 5-min cool-down. If a stronger same-SSID AP is visible,
// the device hops to it (~3 s outage during the reconnect). Useful as
// a "Try harder to find a closer AP" button.
static void handleApiWifiRoam() {
    if (!requireAuth()) return;
    bool jumped = wifiForceRoam();
    server.send(200, "application/json",
        jumped ? "{\"ok\":true,\"jumped\":true}"
               : "{\"ok\":true,\"jumped\":false}");
}

// POST /api/wifi/select?bssid=AA:BB:CC:DD:EE:FF
// Saves the chosen BSSID to config and reconnects. Pass an empty
// bssid to clear the lock and revert to "auto-pick strongest".
static void handleApiWifiSelect() {
    if (!requireAuth()) return;
    if (!cfgPtr) {
        server.send(500, "application/json", "{\"ok\":false,\"error\":\"no config\"}");
        return;
    }
    String b = server.arg("bssid");
    if (b.length() > 0 && b.length() != 17) {
        server.send(400, "application/json",
            "{\"ok\":false,\"error\":\"bssid must be empty or AA:BB:CC:DD:EE:FF\"}");
        return;
    }
    // Normalise: uppercase, replace dashes with colons.
    String n = b;
    n.toUpperCase();
    n.replace('-', ':');
    strncpy(cfgPtr->preferredBssid, n.c_str(), sizeof(cfgPtr->preferredBssid) - 1);
    cfgPtr->preferredBssid[sizeof(cfgPtr->preferredBssid) - 1] = '\0';
    saveHvacConfig(*cfgPtr);
    EVT_I("wifi · preferred BSSID set to '%s' (reconnect on next boot)",
          cfgPtr->preferredBssid[0] ? cfgPtr->preferredBssid : "(auto)");
    server.send(200, "application/json",
        "{\"ok\":true,\"note\":\"reboot to take effect\"}");
}

// GET /api/dhw-model — cylinder thermal model snapshot. Used by the
// Insights page card and by the scheduler's reheat-duration estimate.
static void handleApiDhwModel() {
    if (!requireAuth()) return;
    auto st = dhw_model::status();
    const char *stateStr =
        st.state == dhw_model::State::Heating ? "heating" :
        st.state == dhw_model::State::Cooling ? "cooling" : "idle";
    const char *confidence =
        st.cycleCount >= 5 ? "high" :
        st.cycleCount >= 3 ? "medium" :
        st.cycleCount >= 1 ? "low" : "none";
    auto fOrNull = [](char *dst, size_t n, const char *key, float v, bool last=false) {
        const char *suffix = last ? "" : ",";
        if (std::isnan(v)) snprintf(dst, n, "\"%s\":null%s", key, suffix);
        else               snprintf(dst, n, "\"%s\":%.2f%s", key, v, suffix);
    };
    char volS[40], uaS[40], lcvS[40], lcdS[50], lctS[40];
    fOrNull(volS, sizeof(volS), "volumeL", st.volumeL);
    fOrNull(uaS,  sizeof(uaS),  "standingLossWperK", st.standingLossWperK);
    fOrNull(lcvS, sizeof(lcvS), "lastCycleVolumeL", st.lastCycleVolumeL);
    fOrNull(lcdS, sizeof(lcdS), "lastCycleDurationMin", st.lastCycleDurationMin);
    fOrNull(lctS, sizeof(lctS), "lastCycleDeltaT", st.lastCycleDeltaT, true);
    char buf[400];
    snprintf(buf, sizeof(buf),
        "{\"state\":\"%s\",\"confidence\":\"%s\","
        "%s%s\"cycleCount\":%lu,\"coolEventCount\":%lu,"
        "%s%s%s}",
        stateStr, confidence,
        volS, uaS,
        (unsigned long)st.cycleCount, (unsigned long)st.coolEventCount,
        lcvS, lcdS, lctS);
    server.send(200, "application/json", buf);
}

// GET /api/baseline — returns the stored baseline + current capture
// state. Used by Device info to render the delta + progress card.
static void handleApiBaselineGet() {
    if (!requireAuth()) return;
    auto st = baseline::status();
    char buf[360];
    const char *stateStr =
        st.state == baseline::State::Settling  ? "settling" :
        st.state == baseline::State::Sampling  ? "sampling" :
        st.state == baseline::State::Persisted ? "persisted" : "idle";
    auto fOrNull = [](char *dst, size_t n, const char *key, float v) {
        if (isnan(v)) snprintf(dst, n, "\"%s\":null", key);
        else          snprintf(dst, n, "\"%s\":%.2f", key, v);
    };
    char stored[120];
    if (st.storedValid) {
        snprintf(stored, sizeof(stored),
            "{\"valid\":true,\"tempC\":%.2f,\"stddev\":%.2f,"
            "\"capturedEpoch\":%lu,\"uptimeAtCapture\":%lu}",
            st.storedTempC, st.storedStddev,
            (unsigned long)st.storedEpoch, (unsigned long)st.storedUptimeSec);
    } else {
        snprintf(stored, sizeof(stored), "{\"valid\":false}");
    }
    char lastResult[80];
    if (st.state == baseline::State::Persisted) {
        snprintf(lastResult, sizeof(lastResult),
            ",\"lastResult\":{\"tempC\":%.2f,\"stddev\":%.2f}",
            st.lastResultC, st.lastResultStddev);
    } else {
        lastResult[0] = '\0';
    }
    snprintf(buf, sizeof(buf),
        "{\"state\":\"%s\",\"remainingSec\":%lu,\"elapsedSec\":%lu,"
        "\"samples\":%lu,\"stored\":%s%s}",
        stateStr,
        (unsigned long)st.remainingSec,
        (unsigned long)st.elapsedSec,
        (unsigned long)st.samplesCollected,
        stored, lastResult);
    server.send(200, "application/json", buf);
    (void)fOrNull;
}

// POST /api/baseline/start — kicks off a capture if none is in progress.
static void handleApiBaselineStart() {
    if (!requireAuth()) return;
    if (!baseline::start()) {
        server.send(409, "application/json",
            "{\"ok\":false,\"error\":\"capture already in progress\"}");
        return;
    }
    server.send(200, "application/json", "{\"ok\":true}");
}

// POST /api/baseline/cancel — abort an in-progress capture.
static void handleApiBaselineCancel() {
    if (!requireAuth()) return;
    baseline::cancel();
    server.send(200, "application/json", "{\"ok\":true}");
}

// Sliding-buffer helpers shared by handleApiDiagnose + handleApiLive.
// Built in a single 2 KB stack buffer; flushed to the WebServer's
// chunked send when near-full. Reduces lwIP pbuf allocations on
// Core 0 by ~6× vs the previous "snprintf + sendContent per field"
// approach. See handleApiDiagnose header comment for the wave-3
// diagnostic that led here (the first chunked rewrite shipped this
// morning still bled heap on Core 0; the buffered-flush version is
// the actual fix).
namespace {

struct ChunkBuffer {
    static constexpr size_t CAP = 2048;
    static constexpr size_t FLUSH_AT = 1792;   // leave ~256 bytes headroom
    char   data[CAP];
    size_t pos = 0;

    // Push pos to the wire and reset.
    void flush() {
        if (pos > 0) {
            server.sendContent(data, pos);
            pos = 0;
        }
    }
    // If we'd overflow the buffer, flush first. Caller's snprintf then
    // has a full buffer's worth of room.
    void reserve(size_t need) {
        if (pos + need + 8 >= CAP) flush();
    }
    // vsnprintf into the tail; flush + retry if it doesn't fit.
    void appendFmtV(const char *fmt, va_list ap) {
        // Copy ap for the retry path — va_list may be single-use.
        va_list ap2;
        va_copy(ap2, ap);
        int n = vsnprintf(data + pos, CAP - pos, fmt, ap);
        if (n < 0) { va_end(ap2); return; }
        if ((size_t)n >= CAP - pos) {
            // Didn't fit: flush + try fresh.
            flush();
            n = vsnprintf(data, CAP, fmt, ap2);
            if (n < 0 || (size_t)n >= CAP) { va_end(ap2); return; }
        }
        pos += n;
        va_end(ap2);
    }
    void appendFmt(const char *fmt, ...) {
        va_list ap;
        va_start(ap, fmt);
        appendFmtV(fmt, ap);
        va_end(ap);
    }
    // Append a null-terminated literal (no formatting cost).
    void appendRaw(const char *s) {
        size_t len = strlen(s);
        reserve(len);
        if (pos + len < CAP) {
            memcpy(data + pos, s, len);
            pos += len;
        }
    }
    // Append an externally-built JSON fragment with known length.
    void appendBytes(const char *src, size_t len) {
        reserve(len);
        if (pos + len < CAP) {
            memcpy(data + pos, src, len);
            pos += len;
        } else {
            // Fragment bigger than our buffer (shouldn't happen for
            // current call sites) — flush ours then send directly.
            flush();
            server.sendContent(src, len);
        }
    }
};

}   // namespace

// One-shot snapshot — aggregates status / live / events / addresses / config
// summary into one JSON. Easiest to paste into chat for diagnosis.
//
// Refactor history:
//   2026-06-07: String body + body += ... (86 ops, ~6 KB temp Strings)
//   2026-06-08 morning: chunked send + per-field sendContent (~20
//     sendContent calls per response → ~20 lwIP pbuf allocations).
//     Better than String += churn but still drove minFree to ~5 KB
//     during sustained polling.
//   2026-06-08 afternoon (this version): buffered sendContent — 2 KB
//     stack buffer flushed only when near-full. ~3 pbuf allocations
//     per response instead of ~20. The actual fix.
static void handleApiDiagnose() {
    if (!requireAuth()) return;

    server.setContentLength(CONTENT_LENGTH_UNKNOWN);
    server.send(200, "application/json", "");

    ChunkBuffer cb;
    char buf[512];   // for sub-helpers that emit into their own buffer

    int n;
    n = snprintf(buf, sizeof(buf),
        "{\"snapshotAt\":\"%lu\","
        "\"endpoints\":{\"status\":\"/api/status\",\"live\":\"/api/live\","
        "\"sniffer\":\"/api/sniffer/recent\",\"events\":\"/api/events\","
        "\"system\":\"/api/system\",\"ble\":\"/api/ble/sensors\"}",
        (unsigned long)millis());
    cb.appendBytes(buf, n);

    // System block
    n = snprintf(buf, sizeof(buf),
        ",\"system\":{\"fw\":\"%s\",\"resetReason\":\"%s\","
        "\"uptimeSec\":%lu,\"heapFree\":%lu,\"heapMinFree\":%lu,"
        "\"heapLargestBlock\":%lu,\"chipTempC\":%.1f,\"wifiRssi\":%d}",
        FW_VERSION,
        resetReasonStr(esp_reset_reason()),
        (unsigned long)(millis() / 1000),
        (unsigned long)ESP.getFreeHeap(),
        (unsigned long)ESP.getMinFreeHeap(),
        (unsigned long)ESP.getMaxAllocHeap(),
        (double)temperatureRead(),
        (int)WiFi.RSSI());
    cb.appendBytes(buf, n);

    // Stack high-water-mark snapshot (cached, no FreeRTOS calls in
    // the web handler — see src/diag/stack_watch.h).
    {
        char stackBuf[1024];
        size_t sn = stackWatchAppendJson(stackBuf, sizeof(stackBuf));
        if (sn > 0) {
            cb.appendRaw(",\"stacks\":");
            cb.appendBytes(stackBuf, sn);
            n = snprintf(buf, sizeof(buf),
                ",\"stackLowestMinFreeBytes\":%lu",
                (unsigned long)stackWatchLowestMinFreeBytes());
            cb.appendBytes(buf, n);
        }
    }

    // Heap-pressure snapshot with phase attribution.
    {
        char heapBuf[480];
        size_t hn = heapWatch::appendJson(heapBuf, sizeof(heapBuf));
        if (hn > 0) {
            cb.appendRaw(",\"heapWatch\":");
            cb.appendBytes(heapBuf, hn);
        }
    }

    // PSRAM rings — telemetry + event ring footprint and fill levels.
    // Useful for confirming the rings are actually allocated and being
    // populated, and how much PSRAM they occupy.
    {
        char ringBuf[320];
        int n = snprintf(ringBuf, sizeof(ringBuf),
            ",\"psramRings\":{"
            "\"telemetry\":{\"bytes\":%u,\"sec\":%u,\"min\":%u,\"hr\":%u},"
            "\"events\":{\"bytes\":%u,\"count\":%u},"
            "\"timeline\":{\"bytes\":%u,\"count\":%u}}",
            (unsigned)telemetry::bytesAllocated(),
            (unsigned)telemetry::recordCount(telemetry::RES_SECOND),
            (unsigned)telemetry::recordCount(telemetry::RES_MINUTE),
            (unsigned)telemetry::recordCount(telemetry::RES_HOUR),
            (unsigned)eventRing::bytesAllocated(),
            (unsigned)eventRing::recordCount(),
            (unsigned)stateTimeline::bytesAllocated(),
            (unsigned)stateTimeline::recordCount());
        if (n > 0) cb.appendBytes(ringBuf, (size_t)n);
    }

    // Reset-reason histogram — counters per raw RTC reset cause +
    // heuristic "suspectedBrownout" tally. Empty {} on a device that's
    // never rebooted; fills out as resets accumulate. See
    // src/diag/boot_log.cpp for the heuristic.
    {
        char rstBuf[320];
        size_t rn = resetHistogramAppendJson(rstBuf, sizeof(rstBuf));
        if (rn > 0) {
            cb.appendRaw(",\"resetHistogram\":");
            cb.appendBytes(rstBuf, rn);
        }
    }

    // Button + display state.
    n = snprintf(buf, sizeof(buf),
        ",\"button\":{\"rawPressed\":%s,\"shortCount\":%lu,"
        "\"longCount\":%lu,\"veryLongCount\":%lu,\"lastEdgeMs\":%lu},"
        "\"display\":{\"page\":%u,\"override\":%u}",
        buttonRawPressed() ? "true" : "false",
        (unsigned long)buttonShortPressCount(),
        (unsigned long)buttonLongPressCount(),
        (unsigned long)buttonVeryLongPressCount(),
        (unsigned long)buttonLastEdgeMs(),
        (unsigned)display::state::currentPage(),
        (unsigned)display::state::currentOverride());
    cb.appendBytes(buf, n);

    // Bus stats — F1/F2 (primary, decode + write)
    const BusStats &bs = getBusStats();
    const uint32_t lastPktAgeS = bs.lastPacketMs
        ? ((millis() - bs.lastPacketMs) / 1000) : 0;
    n = snprintf(buf, sizeof(buf),
        ",\"bus\":{\"packetsOk\":%lu,\"packetsDiscarded\":%lu,"
        "\"packetsPerSec\":%.1f,\"bytesRx\":%lu,\"lastPacketAgeSec\":%lu}",
        (unsigned long)bs.packetsOk,
        (unsigned long)bs.packetsDiscarded,
        (double)bs.packetsPerSec,
        (unsigned long)bs.bytesRx,
        (unsigned long)lastPktAgeS);
    cb.appendBytes(buf, n);

    // Bus stats — F3/F4 (listen-only sniffer). bytesRx is the key signal:
    // 0 = nothing arriving on UART1 (wiring / not connected / silent bus);
    // >0 with packetsOk=0 = bytes coming but not framing (baud mismatch
    // or wrong line polarity); >0 with packetsOk>0 = working sniffer.
    const BusStats &bsf = getBusF3F4Stats();
    const uint32_t lastPktAgeSF = bsf.lastPacketMs
        ? ((millis() - bsf.lastPacketMs) / 1000) : 0;
    n = snprintf(buf, sizeof(buf),
        ",\"busF3F4\":{\"packetsOk\":%lu,\"packetsDiscarded\":%lu,"
        "\"packetsPerSec\":%.1f,\"bytesRx\":%lu,\"lastPacketAgeSec\":%lu}",
        (unsigned long)bsf.packetsOk,
        (unsigned long)bsf.packetsDiscarded,
        (double)bsf.packetsPerSec,
        (unsigned long)bsf.bytesRx,
        (unsigned long)lastPktAgeSF);
    cb.appendBytes(buf, n);

    // MQTT + writes
    const char *mqttState = "error";
    switch (mqtt::getState()) {
        case mqtt::Disabled:   mqttState = "disabled";   break;
        case mqtt::Connecting: mqttState = "connecting"; break;
        case mqtt::Connected:  mqttState = "connected";  break;
        default:               mqttState = "error";      break;
    }
    n = snprintf(buf, sizeof(buf),
        ",\"mqtt\":{\"state\":\"%s\",\"clientId\":\"%s\","
        "\"lastError\":\"%s\",\"host\":\"%s\"},"
        "\"writes\":{\"enabled\":%s,\"txCount\":%lu,\"txBlocked\":%lu}",
        mqttState, mqtt::clientId(),
        mqtt::lastError(), cfgPtr->mqttHost,
        getWritesEnabled() ? "true" : "false",
        (unsigned long)getTxCount(),
        (unsigned long)getTxBlockedCount());
    cb.appendBytes(buf, n);

    // Addresses array
    cb.appendRaw(",\"addresses\":[");
    if (haPtr) {
        bool first = true;
        for (const auto &a : haPtr->addresses()) {
            n = snprintf(buf, sizeof(buf), "%s\"%s\"",
                         first ? "" : ",", a.c_str());
            cb.appendBytes(buf, n);
            first = false;
        }
    }
    cb.appendRaw("]");

    // Live state per address
    cb.appendRaw(",\"live\":[");
    auto addrs = liveAddresses();
    bool firstLive = true;
    for (const auto &a : addrs) {
        const LiveDeviceState *s = liveStateGet(a);
        if (!s) continue;
        n = snprintf(buf, sizeof(buf), "%s{\"addr\":\"%s\"",
                     firstLive ? "" : ",", a.c_str());
        cb.appendBytes(buf, n);
        firstLive = false;

        if (s->modeSet) {
            n = snprintf(buf, sizeof(buf), ",\"mode\":\"%s\"",
                         esphome::samsung_ac::mode_to_str(s->mode).c_str());
            cb.appendBytes(buf, n);
        }
        // One snprintf per optional field — each only fires if the
        // field is set. Avoids the per-field String temp.
        // With the virtual setpoint on, the reference room's reading and
        // target stand in for the controller's (virtual_setpoint.h).
        if (!std::isnan(s->roomTemp))
            { n = snprintf(buf, sizeof(buf), ",\"room\":%.1f",     (double)virtual_setpoint::shownRoom(s->roomTemp));    cb.appendBytes(buf, n); }
        if (!std::isnan(s->targetTemp))
            { n = snprintf(buf, sizeof(buf), ",\"target\":%.1f",   (double)virtual_setpoint::shownTarget(s->targetTemp));  cb.appendBytes(buf, n); }
        if (!std::isnan(s->outdoorTemp))
            { n = snprintf(buf, sizeof(buf), ",\"outdoor\":%.1f",  (double)s->outdoorTemp); cb.appendBytes(buf, n); }
        if (!std::isnan(s->flowTarget))
            { n = snprintf(buf, sizeof(buf), ",\"flowTarget\":%.1f",(double)s->flowTarget); cb.appendBytes(buf, n); }
        if (!std::isnan(s->flowActual))
            { n = snprintf(buf, sizeof(buf), ",\"flowActual\":%.1f",(double)s->flowActual); cb.appendBytes(buf, n); }
        if (!std::isnan(s->tankTemp))
            { n = snprintf(buf, sizeof(buf), ",\"tank\":%.1f",     (double)s->tankTemp);    cb.appendBytes(buf, n); }
        if (!std::isnan(s->powerW))
            { n = snprintf(buf, sizeof(buf), ",\"powerW\":%.0f",   (double)s->powerW);      cb.appendBytes(buf, n); }
        if (!std::isnan(s->compFreq))
            { n = snprintf(buf, sizeof(buf), ",\"compFreq\":%.1f", (double)s->compFreq);    cb.appendBytes(buf, n); }
        if (s->compOnSet)
            { n = snprintf(buf, sizeof(buf), ",\"compOn\":%s",     s->compOn ? "true" : "false"); cb.appendBytes(buf, n); }
        if (s->pumpOnSet)
            { n = snprintf(buf, sizeof(buf), ",\"pumpOn\":%s",     s->pumpOn ? "true" : "false"); cb.appendBytes(buf, n); }
        if (s->defrostSet)
            { n = snprintf(buf, sizeof(buf), ",\"defrost\":%d",    (int)s->defrostState); cb.appendBytes(buf, n); }
        if (!std::isnan(s->waterLawOffset))
            { n = snprintf(buf, sizeof(buf), ",\"wlo\":%.1f",      (double)s->waterLawOffset); cb.appendBytes(buf, n); }
        cb.appendRaw("}");
    }
    cb.appendRaw("]");

    // Sniffer top 20 (most-recently-changed)
    auto sn = sniffSnapshot();
    std::sort(sn.begin(), sn.end(),
        [](const SnifferEntry &a, const SnifferEntry &b) { return a.lastChangedMs > b.lastChangedMs; });
    cb.appendRaw(",\"snifferRecentChanges\":[");
    for (size_t i = 0; i < sn.size() && i < 20; i++) {
        n = snprintf(buf, sizeof(buf),
            "%s{\"src\":\"%s\",\"msg\":\"0x%04X\",\"v\":%.2f,"
            "\"changes\":%lu,\"ageMs\":%lu}",
            i ? "," : "",
            sn[i].source,
            (unsigned)sn[i].msgNo,
            (double)sn[i].value,
            (unsigned long)sn[i].changes,
            (unsigned long)(millis() - sn[i].lastChangedMs));
        cb.appendBytes(buf, n);
    }
    cb.appendRaw("]");

    // BLE state
    auto bs2  = bleSensors();
    auto bsst = bleScannerState();
    uint32_t lastAdvAgeMs =
        (bsst.lastAdvMs && millis() >= bsst.lastAdvMs)
            ? (millis() - bsst.lastAdvMs) : 0;
    n = snprintf(buf, sizeof(buf),
        ",\"ble\":{\"paired\":%lu,\"seen\":%lu,\"scanning\":%s,"
        "\"rawAdvCount\":%lu,\"lastAdvAgeMs\":%lu}",
        (unsigned long)blePairedCount(),
        (unsigned long)bs2.size(),
        bsst.scanning ? "true" : "false",
        (unsigned long)bsst.rawAdvCount,
        (unsigned long)lastAdvAgeMs);
    cb.appendBytes(buf, n);

    // Events — appended to the chunk buffer; flushes happen
    // automatically when the buffer crosses FLUSH_AT.
    cb.appendRaw(",\"events\":[");
    size_t evCount = eventLogCount();
    for (size_t i = 0; i < evCount; i++) {
        const EvtEntry *e = eventLogAt(i);
        if (!e) continue;
        // Escape backslash + double-quote into a 256-byte scratch.
        char esc[256];
        size_t ei = 0;
        for (const char *p = e->msg; *p && ei + 2 < sizeof(esc); p++) {
            if (*p == '\\' || *p == '"') esc[ei++] = '\\';
            esc[ei++] = *p;
        }
        esc[ei] = '\0';
        n = snprintf(buf, sizeof(buf),
            "%s{\"t\":%lu,\"lvl\":%d,\"m\":\"%s\"}",
            i ? "," : "",
            (unsigned long)e->tsMs,
            (int)e->level,
            esc);
        cb.appendBytes(buf, n);
    }
    cb.appendRaw("]}");
    cb.flush();   // final flush — push whatever's left in the buffer
}

// ─── /api/system-check ─────────────────────────────────────────────────
// Generates a shareable diagnostic report — model identity, bus decode
// coverage, system health, redacted config. Intended for users to paste
// into a GitHub issue when reporting a new Samsung model or asking for
// help. Returns markdown (pre-formatted, copy-paste friendly) + a JSON
// summary in one response.
//
// Redaction rules:
//   - Octopus API key: never returned (already excluded from /api/config)
//   - Octopus account number: first 2 chars only ("A-")
//   - MQTT credentials: never returned
//   - WiFi BSSID: masked to "AA:BB:CC:..:..:.." (last 3 octets redacted)
//   - WiFi SSID: shown (helps diagnose mesh issues — same SSID across APs)
//   - Weather lat/lon: rounded to 0.1° (~10 km grid)
//   - Carbon postcode: kept (outward only, already coarse)
//   - Place names from weather geocoding: REDACTED
static void handleApiSystemCheck() {
    if (!requireAuth()) return;
    if (!cfgPtr) {
        server.send(500, "application/json", "{\"ok\":false,\"error\":\"no config\"}");
        return;
    }

    auto formatUptime = [](uint32_t sec) -> String {
        uint32_t d = sec / 86400;
        uint32_t h = (sec % 86400) / 3600;
        uint32_t m = (sec % 3600) / 60;
        String s;
        if (d > 0) { s += d; s += "d "; }
        s += h; s += "h "; s += m; s += "m";
        return s;
    };

    // Walk live state for each known address, collect identity bits.
    String hpModel  = "—";
    String hpProj   = "—";
    String hpComp   = "—";
    String hpCap    = "—";
    int    hpFault  = 0;
    String addrLine;
    {
        auto addrs = liveAddresses();
        for (size_t i = 0; i < addrs.size(); i++) {
            if (i) addrLine += " · ";
            addrLine += String(addrs[i].c_str());
            using namespace esphome::samsung_ac;
            auto kind = get_address_type(addrs[i]);
            const char *kindLbl =
                (kind == AddressType::Indoor)  ? " (Indoor)"  :
                (kind == AddressType::Outdoor) ? " (Outdoor)" :
                "";
            addrLine += kindLbl;
            const LiveDeviceState *s = liveStateGet(addrs[i]);
            if (!s) continue;
            if (!std::isnan(s->productCapaKw))
                hpModel = String(s->productCapaKw, 1) + " kW";
            if (s->projectCode > 0) hpProj = String(s->projectCode);
            if (s->compCount  > 0)  hpComp = String(s->compCount);
            if (s->heatCoolSet) {
                hpCap = (s->heatCool == 1) ? "Heat-only" :
                        (s->heatCool == 0) ? "Cool-only" :
                                             "Heat + cool";
            }
            if (s->errorSet && s->errorCode != 0) hpFault = s->errorCode;
        }
        if (addrLine.length() == 0) addrLine = "(none observed yet)";
    }

    // Sniffer summary — top 10 by change-count gives a quick read on
    // which registers are actively broadcasting + which sit static.
    auto snifSnap = sniffSnapshot();
    uint32_t snifCount = (uint32_t)snifSnap.size();
    // Build a tab-separated tally of every (source,msgNo) tuple — keeps
    // the markdown body compact while still giving the maintainer the
    // full list to diff against the decoder catalogue.
    String snifList;
    snifList.reserve(snifCount * 24);
    for (const auto &e : snifSnap) {
        char line[64];
        snprintf(line, sizeof(line), "%s\t0x%04X\t%lu changes\n",
                 e.source, (unsigned)e.msgNo,
                 (unsigned long)e.changes);
        snifList += line;
    }

    // BSSID mask — keep manufacturer (first 3 octets), redact last 3.
    String bssid;
    {
        String full = WiFi.BSSIDstr();
        if (full.length() >= 17) {
            bssid = full.substring(0, 9) + "XX:XX:XX";
        }
    }

    // Lat/lon rounded — 0.1° → ~10 km grid. Anonymises to "near
    // Southampton" not "your front door".
    auto roundLatLon = [](float v) -> String {
        if (std::isnan(v) || v < -180 || v > 180) return "—";
        return String(round(v * 10.0f) / 10.0f, 1);
    };

    // Octopus account — keep prefix "A-" only.
    String octAcctMasked = "(not set)";
    if (cfgPtr->octopusAccountNumber[0]) {
        octAcctMasked = "A-XXXXXXXX";
    }
    bool octKeySet = (cfgPtr->octopusApiKey[0] != '\0');

    // DHW mode label
    const char *dhwModeLbl =
        cfgPtr->dhwSchedMode == 0 ? "Tariff (0)" :
        cfgPtr->dhwSchedMode == 1 ? "Carbon (1)" :
        cfgPtr->dhwSchedMode == 2 ? "Efficiency (2)" :
        cfgPtr->dhwSchedMode == 3 ? "Combo (3)" :
        cfgPtr->dhwSchedMode == 4 ? "Agile (4)" : "?";

    // ── Build markdown body ────────────────────────────────────────
    String md;
    md.reserve(6144);
    md += "# HeatSync system check\n\n";
    md += "| | |\n|---|---|\n";
    md += "| Firmware | `"; md += FW_VERSION; md += "` |\n";
    md += "| Hardware | ESP32-PICO-D4 (4 MB) |\n";
    md += "| Uptime | "; md += formatUptime((uint32_t)(millis()/1000)); md += " |\n";
    md += "| Boot reason | "; md += resetReasonStr(esp_reset_reason()); md += " |\n\n";

    md += "## Heat pump\n\n";
    md += "| | |\n|---|---|\n";
    md += "| Capacity | "; md += hpModel; md += " |\n";
    md += "| Project code | "; md += hpProj; md += " |\n";
    md += "| Compressors | "; md += hpComp; md += " |\n";
    md += "| Bus addresses | "; md += addrLine; md += " |\n";
    md += "| Capability | "; md += hpCap; md += " |\n";
    md += "| Active fault | ";
    if (hpFault == 0) md += "None"; else { md += "E"; md += String(hpFault); }
    md += " |\n\n";

    md += "## Bus health\n\n";
    const BusStats &busStats = getBusStats();
    md += "- Packets OK: "; md += String((unsigned long)busStats.packetsOk); md += "\n";
    md += "- Packets discarded: "; md += String((unsigned long)busStats.packetsDiscarded); md += "\n";
    md += "- Decode rate: "; md += String(busStats.packetsPerSec, 1); md += " pkt/s\n";
    md += "- Unique msgNo tuples seen: "; md += String(snifCount); md += " / 256\n\n";

    md += "## System\n\n";
    md += "- Heap free: "; md += String((unsigned)ESP.getFreeHeap()/1024); md += " KB";
    md += " (min seen: "; md += String((unsigned)ESP.getMinFreeHeap()/1024); md += " KB)\n";
    md += "- Largest contiguous: "; md += String((unsigned)ESP.getMaxAllocHeap()/1024); md += " KB\n";
    md += "- Chip temp: "; md += String(temperatureRead(), 1); md += " °C\n";
    md += "- WiFi: SSID `"; md += WiFi.SSID(); md += "`, BSSID `";
    md += bssid; md += "`, "; md += String(WiFi.RSSI()); md += " dBm\n";
    md += "- MQTT: ";
    md += (haPtr ? "configured" : "not configured"); md += "\n";
    md += "- Bus writes: ";
    md += (cfgPtr->writesEnabled ? "enabled" : "disabled"); md += "\n\n";

    md += "## Configuration (redacted)\n\n";
    md += "- DHW schedule: "; md += dhwModeLbl;
    md += (cfgPtr->dhwSchedEnabled ? ", enabled" : ", disabled");
    md += ". Full "; md += String(cfgPtr->dhwSchedFullTarget, 0);
    md += "°C / Mid "; md += String(cfgPtr->dhwSchedMidTarget, 0);
    md += "°C / Hard "; md += String(cfgPtr->dhwSchedHardLimit, 0); md += "°C\n";
    md += "- Tariff windows: ";
    {
        bool any = false;
        for (int i = 0; i < TARIFF_WINDOW_MAX; i++) {
            const auto &w = cfgPtr->tariffWindows[i];
            if (w.startHour == w.endHour) continue;
            if (any) md += ", ";
            char buf[12];
            snprintf(buf, sizeof(buf), "%02d–%02d", w.startHour, w.endHour);
            md += buf;
            any = true;
        }
        if (!any) md += "(none)";
    }
    md += "\n";
    md += "- Glycol: "; md += String((unsigned)cfgPtr->glycolPercent); md += "%\n";
    md += "- Octopus: ";
    if (octKeySet) {
        md += "configured (key redacted, account "; md += octAcctMasked; md += ")";
        if (cfgPtr->octopusHalfHourly) md += " · half-hourly tariff";
    } else {
        md += "not configured";
    }
    md += "\n";
    md += "- Carbon: ";
    if (cfgPtr->carbonEnabled) {
        md += "`"; md += cfgPtr->carbonPostcode; md += "` (outward postcode only)";
    } else {
        md += "disabled";
    }
    md += "\n";
    md += "- Weather: lat "; md += roundLatLon(cfgPtr->weatherLat);
    md += ", lon "; md += roundLatLon(cfgPtr->weatherLon);
    md += " (rounded to 0.1° / ~10 km)\n";
    md += "- HA discovery: ";
    md += (cfgPtr->haEnabled ? "enabled" : "disabled"); md += "\n\n";

    md += "## Bus traffic — every observed register\n\n";
    md += "Source · MsgNo · Changes since boot. Copy this list into a ";
    md += "fresh issue for new-model support requests so the maintainer ";
    md += "can diff against the decoded register catalogue.\n\n";
    md += "```\n";
    md += snifList;
    md += "```\n\n";
    md += "---\n\n";
    md += "_Generated by HeatSync `";
    md += FW_VERSION;
    md += "` /api/system-check._\n";

    // ── Wrap in JSON for the page-side fetch ───────────────────────
    String body;
    body.reserve(md.length() + 512);
    body = "{\"ok\":true,\"summary\":\"";
    body += hpModel; body += " · "; body += hpComp; body += "x compressor · ";
    body += String(snifCount); body += " msgNos · fw "; body += FW_VERSION;
    body += "\",\"markdown\":";
    // JSON-encode the markdown body
    body += '"';
    for (size_t i = 0; i < md.length(); i++) {
        char c = md[i];
        switch (c) {
            case '\\': body += "\\\\"; break;
            case '"':  body += "\\\""; break;
            case '\n': body += "\\n";  break;
            case '\r': body += "\\r";  break;
            case '\t': body += "\\t";  break;
            default:
                if ((unsigned char)c < 0x20) {
                    char buf[8];
                    snprintf(buf, sizeof(buf), "\\u%04x", (unsigned)c);
                    body += buf;
                } else {
                    body += c;
                }
        }
    }
    body += "\"}";
    server.send(200, "application/json", body);
}

// The on-device FSV reference page was removed in v0.8.11 to free
// ~8 KB of flash for BLE on the 4 MB Atom Lite. Same content lives
// on the docs site, kept up to date alongside the firmware. Existing
// engineer-tab bookmarks land via 302; the live FSV-value API
// endpoints (/api/fsv/*) are unchanged — they're the small ones.
static void handleFsvPage() {
    server.sendHeader("Location",
                      "https://heatsync.dev/reference/fsv/");
    server.send(302, "text/plain", "Moved to the docs site.");
}



static void handleApiHeatLossState() {
    if (!requireAuth()) return;
    HeatLossSnapshot s = heatLossGetSnapshot();
    String body;
    body.reserve(256);
    body += "{\"ready\":";   body += s.ready ? "true" : "false";
    body += ",\"U\":";       if (isnan(s.U_WperK)) body += "null"; else body += String(s.U_WperK, 1);
    body += ",\"tau\":";     if (isnan(s.tau_hours)) body += "null"; else body += String(s.tau_hours, 2);
    body += ",\"C\":";       if (isnan(s.C_MJperK)) body += "null"; else body += String(s.C_MJperK, 2);
    body += ",\"confidence_U\":";   body += String(s.confidence_U, 2);
    body += ",\"confidence_tau\":"; body += String(s.confidence_tau, 2);
    body += ",\"totalSamples\":";   body += String((unsigned long)s.totalSamples);
    body += ",\"eventCount\":";     body += String((unsigned)s.eventCount);
    body += ",\"firstSampleEpoch\":"; body += String((unsigned long)s.firstSampleEpoch);
    body += "}";
    server.send(200, "application/json", body);
}

static void handleApiHeatLossBins() {
    if (!requireAuth()) return;
    int n = 0;
    const HeatLossBin *bins = heatLossGetBins(&n);
    HeatLossSnapshot s = heatLossGetSnapshot();
    String body;
    body.reserve(1024);
    body += "{\"U\":";
    if (isnan(s.U_WperK)) body += "null"; else body += String(s.U_WperK, 2);
    body += ",\"bins\":[";
    for (int i = 0; i < n; i++) {
        if (i) body += ',';
        body += "{\"count\":"; body += String((unsigned long)bins[i].count);
        body += ",\"sumW\":";  body += String((float)bins[i].sumThermalW, 1);
        body += "}";
    }
    body += "]}";
    server.send(200, "application/json", body);
}

static void handleApiHeatLossEvents() {
    if (!requireAuth()) return;
    int n = 0, head = 0;
    const CoolDownEvent *evs = heatLossGetEvents(&n, &head);
    String body;
    body.reserve(2048);
    body += "{\"events\":[";
    bool first = true;
    for (int i = 0; i < n; i++) {
        const CoolDownEvent &e = evs[i];
        if (e.startEpoch == 0) continue;
        if (!first) body += ',';
        first = false;
        body += "{\"startEpoch\":";   body += String((unsigned long)e.startEpoch);
        body += ",\"durationSec\":";  body += String((unsigned)e.durationSec);
        body += ",\"startIndoor\":";  body += String(e.startIndoor, 1);
        body += ",\"endIndoor\":";    body += String(e.endIndoor, 1);
        body += ",\"avgOutdoor\":";   body += String(e.avgOutdoor, 1);
        body += ",\"fittedTauHours\":";
        if (isnan(e.fittedTauHours)) body += "null";
        else body += String(e.fittedTauHours, 2);
        body += ",\"samples\":";      body += String((unsigned)e.samples);
        body += "}";
    }
    body += "]}";
    server.send(200, "application/json", body);
}

static void handleApiHeatLossReset() {
    if (!requireAuth()) return;
    heatLossReset();
    server.send(200, "application/json", "{\"ok\":true}");
}

// POST /api/control/water-law-offset?value=<float -5..+5>
// Writes the heating-curve offset (0x4248) to the first indoor unit found
// on the bus. Requires writesEnabled + at least one observed indoor address.
static void handleApiWaterLawOffset() {
    if (!requireAuth()) return;
    if (!getWritesEnabled()) {
        server.send(400, "application/json",
            "{\"ok\":false,\"error\":\"bus writes disabled — enable in Config\"}");
        return;
    }
    String vs = server.arg("value");
    if (vs.length() == 0) {
        server.send(400, "application/json", "{\"ok\":false,\"error\":\"missing value\"}");
        return;
    }
    float v = vs.toFloat();
    if (v < -5.0f || v > 5.0f) {
        server.send(400, "application/json", "{\"ok\":false,\"error\":\"value out of range [-5, +5]\"}");
        return;
    }
    if (!haPtr) {
        server.send(500, "application/json", "{\"ok\":false,\"error\":\"bridge unavailable\"}");
        return;
    }
    // Find an indoor unit
    std::string target;
    for (const auto &addr : haPtr->addresses()) {
        if (esphome::samsung_ac::get_address_type(addr) ==
            esphome::samsung_ac::AddressType::Indoor && addr.size() != 2) {
            target = addr; break;
        }
    }
    if (target.empty()) {
        server.send(400, "application/json",
            "{\"ok\":false,\"error\":\"no indoor unit seen on bus yet\"}");
        return;
    }
    esphome::samsung_ac::ProtocolRequest req;
    req.water_law_offset = v;
    auto *p = esphome::samsung_ac::get_protocol(target);
    if (!p) {
        server.send(500, "application/json", "{\"ok\":false,\"error\":\"no protocol\"}");
        return;
    }
    p->publish_request(haPtr, target, req);
    Serial.printf("[wlo] write %.1f °C → %s\n", v, target.c_str());
    server.send(200, "application/json", "{\"ok\":true}");
}

// Programmatic write helpers — used by both the HTTP handlers and the
// Away / Boost tick logic. Return true on a successful publish.
static bool writeHeatingTargetC(float v) {
    if (v < 14.0f || v > 32.0f) return false;
    if (!haPtr || !getWritesEnabled()) return false;
    // Virtual setpoint on: v is the reference room's target; it writes
    // v + offset to the unit itself.
    if (virtual_setpoint::enabled()) return virtual_setpoint::setDesired(v);
    std::string target;
    for (const auto &a : haPtr->addresses()) {
        if (esphome::samsung_ac::get_address_type(a) ==
            esphome::samsung_ac::AddressType::Indoor && a.size() != 2) {
            target = a; break;
        }
    }
    if (target.empty()) return false;
    esphome::samsung_ac::ProtocolRequest req;
    req.target_temp = v;
    auto *p = esphome::samsung_ac::get_protocol(target);
    if (!p) return false;
    p->publish_request(haPtr, target, req);
    return true;
}
static bool writeDhwTargetC(float v) {
    if (v < 30.0f || v > 65.0f) return false;
    if (!haPtr || !getWritesEnabled()) return false;
    std::string target;
    for (const auto &a : haPtr->addresses()) {
        if (esphome::samsung_ac::get_address_type(a) ==
            esphome::samsung_ac::AddressType::Indoor && a.size() != 2) {
            target = a; break;
        }
    }
    if (target.empty()) return false;
    esphome::samsung_ac::ProtocolRequest req;
    req.target_water_temp = v;
    auto *p = esphome::samsung_ac::get_protocol(target);
    if (!p) return false;
    p->publish_request(haPtr, target, req);
    return true;
}
static float currentHeatingTargetC() {
    if (!haPtr) return NAN;
    float desired = virtual_setpoint::desiredC();
    if (!std::isnan(desired)) return desired;
    for (const auto &addr : haPtr->addresses()) {
        const LiveDeviceState *s = liveStateGet(addr);
        if (s && !std::isnan(s->targetTemp)) return s->targetTemp;
    }
    return NAN;
}
static float currentDhwTargetC() {
    if (!haPtr) return NAN;
    for (const auto &addr : haPtr->addresses()) {
        const LiveDeviceState *s = liveStateGet(addr);
        if (s && !std::isnan(s->dhwTarget)) return s->dhwTarget;
    }
    return NAN;
}

// POST /api/control/heating-target?value=<float 14..32>
// Sets the room target temperature on the indoor unit. Range matches
// the Samsung wired remote's UI (16–30 typically; we allow 14–32 to
// be permissive of regional firmware variants).
static void handleApiHeatingTarget() {
    if (!requireAuth()) return;
    if (!getWritesEnabled()) {
        server.send(400, "application/json",
            "{\"ok\":false,\"error\":\"bus writes disabled — enable in Config\"}");
        return;
    }
    String vs = server.arg("value");
    if (vs.length() == 0) {
        server.send(400, "application/json", "{\"ok\":false,\"error\":\"missing value\"}");
        return;
    }
    float v = vs.toFloat();
    if (v < 14.0f || v > 32.0f) {
        server.send(400, "application/json",
            "{\"ok\":false,\"error\":\"value out of range [14, 32] °C\"}");
        return;
    }
    if (!haPtr) {
        server.send(500, "application/json", "{\"ok\":false,\"error\":\"bridge unavailable\"}");
        return;
    }
    if (virtual_setpoint::enabled()) {
        if (!virtual_setpoint::setDesired(v)) {
            server.send(400, "application/json",
                "{\"ok\":false,\"error\":\"virtual setpoint could not write the unit yet\"}");
            return;
        }
        server.send(200, "application/json", "{\"ok\":true}");
        return;
    }
    std::string target;
    for (const auto &a : haPtr->addresses()) {
        if (esphome::samsung_ac::get_address_type(a) ==
            esphome::samsung_ac::AddressType::Indoor && a.size() != 2) {
            target = a; break;
        }
    }
    if (target.empty()) {
        server.send(400, "application/json",
            "{\"ok\":false,\"error\":\"no indoor unit seen on bus yet\"}");
        return;
    }
    esphome::samsung_ac::ProtocolRequest req;
    req.target_temp = v;
    auto *p = esphome::samsung_ac::get_protocol(target);
    if (!p) {
        server.send(500, "application/json", "{\"ok\":false,\"error\":\"no protocol\"}");
        return;
    }
    p->publish_request(haPtr, target, req);
    EVT_I("heating · target=%.1f °C → %s", v, target.c_str());
    server.send(200, "application/json", "{\"ok\":true}");
}

// POST /api/control/away?on=1|0
// Quick "I'm out" toggle. On entry: stashes the current heating
// target into config.awayPriorTarget, writes target − setback. On exit:
// writes the stashed target back. Persists state.
static void handleApiAwayToggle() {
    if (!requireAuth()) return;
    if (!cfgPtr) { server.send(500, "application/json", "{\"ok\":false,\"error\":\"no config\"}"); return; }
    if (!getWritesEnabled()) {
        server.send(400, "application/json",
            "{\"ok\":false,\"error\":\"bus writes disabled — enable in Settings\"}");
        return;
    }
    bool wantOn = (server.arg("on") == "1");
    if (wantOn && !cfgPtr->awayActive) {
        float cur = currentHeatingTargetC();
        if (std::isnan(cur)) {
            server.send(400, "application/json",
                "{\"ok\":false,\"error\":\"no heating target seen on bus yet\"}");
            return;
        }
        float setback = cfgPtr->awaySetbackC;
        if (setback <= 0 || setback > 10) setback = 3.0f;
        float v = cur - setback;
        if (v < 14.0f) v = 14.0f;
        if (!writeHeatingTargetC(v)) {
            server.send(500, "application/json", "{\"ok\":false,\"error\":\"write failed\"}");
            return;
        }
        cfgPtr->awayPriorTarget = cur;
        cfgPtr->awayActive = true;
        saveHvacConfig(*cfgPtr);
        EVT_I("away on · %.1f → %.1f °C (setback %.1f)", cur, v, setback);
    } else if (!wantOn && cfgPtr->awayActive) {
        float restore = cfgPtr->awayPriorTarget;
        if (!std::isnan(restore)) {
            if (!writeHeatingTargetC(restore)) {
                server.send(500, "application/json", "{\"ok\":false,\"error\":\"write failed\"}");
                return;
            }
        }
        cfgPtr->awayActive = false;
        saveHvacConfig(*cfgPtr);
        EVT_I("away off · restored %.1f °C", restore);
    }
    server.send(200, "application/json", "{\"ok\":true}");
}

// POST /api/control/heating-boost — +1 °C for 1 hour. Stashes the
// pre-boost target so the boost ticker can restore it.
static void handleApiHeatingBoost() {
    if (!requireAuth()) return;
    if (!cfgPtr) { server.send(500, "application/json", "{\"ok\":false,\"error\":\"no config\"}"); return; }
    if (!getWritesEnabled()) {
        server.send(400, "application/json",
            "{\"ok\":false,\"error\":\"bus writes disabled\"}");
        return;
    }
    float cur = currentHeatingTargetC();
    if (std::isnan(cur)) {
        server.send(400, "application/json", "{\"ok\":false,\"error\":\"no target seen yet\"}");
        return;
    }
    float v = cur + 1.0f;
    if (v > 32.0f) v = 32.0f;
    if (!writeHeatingTargetC(v)) {
        server.send(500, "application/json", "{\"ok\":false,\"error\":\"write failed\"}");
        return;
    }
    if (!cfgPtr->boostHeatingActive) cfgPtr->boostHeatingPriorTarget = cur;
    cfgPtr->boostHeatingActive = true;
    cfgPtr->boostHeatingUntilEpoch = (uint32_t)(time(nullptr) + 3600);
    saveHvacConfig(*cfgPtr);
    EVT_I("boost · heating +1 °C for 1 h (%.1f → %.1f)", cur, v);
    server.send(200, "application/json", "{\"ok\":true}");
}

// POST /api/control/dhw-boost — +5 °C for 1 hour on the tank target.
static void handleApiDhwBoost() {
    if (!requireAuth()) return;
    if (!cfgPtr) { server.send(500, "application/json", "{\"ok\":false,\"error\":\"no config\"}"); return; }
    if (!getWritesEnabled()) {
        server.send(400, "application/json",
            "{\"ok\":false,\"error\":\"bus writes disabled\"}");
        return;
    }
    float cur = currentDhwTargetC();
    if (std::isnan(cur)) {
        server.send(400, "application/json", "{\"ok\":false,\"error\":\"no target seen yet\"}");
        return;
    }
    float v = cur + 5.0f;
    if (v > 65.0f) v = 65.0f;
    if (!writeDhwTargetC(v)) {
        server.send(500, "application/json", "{\"ok\":false,\"error\":\"write failed\"}");
        return;
    }
    if (!cfgPtr->boostDhwActive) cfgPtr->boostDhwPriorTarget = cur;
    cfgPtr->boostDhwActive = true;
    cfgPtr->boostDhwUntilEpoch = (uint32_t)(time(nullptr) + 3600);
    saveHvacConfig(*cfgPtr);
    EVT_I("boost · DHW +5 °C for 1 h (%.1f → %.1f)", cur, v);
    server.send(200, "application/json", "{\"ok\":true}");
}

// Shared helper for the simple "set one field on the first indoor
// unit" endpoints below. Caller hands in a lambda that mutates the
// ProtocolRequest. Returns true on success (response already sent),
// false if any precondition failed (response already sent in that
// case too — callers can early-return).
template <typename Apply>
static bool publishIndoorRequest(const char *auditTag, Apply &&apply) {
    if (!getWritesEnabled()) {
        server.send(400, "application/json",
            "{\"ok\":false,\"error\":\"bus writes disabled — enable in Settings → Device\"}");
        return false;
    }
    if (!haPtr) {
        server.send(500, "application/json", "{\"ok\":false,\"error\":\"bridge unavailable\"}");
        return false;
    }
    std::string target;
    for (const auto &addr : haPtr->addresses()) {
        if (esphome::samsung_ac::get_address_type(addr) ==
            esphome::samsung_ac::AddressType::Indoor && addr.size() != 2) {
            target = addr; break;
        }
    }
    if (target.empty()) {
        server.send(400, "application/json",
            "{\"ok\":false,\"error\":\"no indoor unit seen on bus yet\"}");
        return false;
    }
    esphome::samsung_ac::ProtocolRequest req;
    apply(req);
    auto *p = esphome::samsung_ac::get_protocol(target);
    if (!p) {
        server.send(500, "application/json", "{\"ok\":false,\"error\":\"no protocol\"}");
        return false;
    }
    p->publish_request(haPtr, target, req);
    EVT_I("%s → %s", auditTag, target.c_str());
    server.send(200, "application/json", "{\"ok\":true}");
    return true;
}

// POST /api/control/quiet-mode?value=<0|1|on|off>
// Sets the indoor unit's quiet mode (0x4046). Caps compressor max RPM
// for lower noise at the cost of capacity. MQTT-parity endpoint
// (matches `<prefix>/<addr>/set/quiet_mode`).
static void handleApiQuietMode() {
    if (!requireAuth()) return;
    if (!server.hasArg("value")) {
        server.send(400, "application/json", "{\"ok\":false,\"error\":\"missing value\"}");
        return;
    }
    String v = server.arg("value");
    const bool on = (v == "1" || v == "on" || v == "ON" || v == "true");
    char tag[40];
    snprintf(tag, sizeof(tag), "quiet · write %s", on ? "on" : "off");
    publishIndoorRequest(tag, [&](esphome::samsung_ac::ProtocolRequest &r){
        r.quiet_mode = on;
    });
}

// POST /api/control/flow-target?value=<float 15..65>
// Writes the heating flow temperature target (0x4247). Sits between
// the water-law's computed target and the actual flow — used for
// manual override of the curve. MQTT-parity endpoint.
static void handleApiFlowTarget() {
    if (!requireAuth()) return;
    if (!server.hasArg("value")) {
        server.send(400, "application/json", "{\"ok\":false,\"error\":\"missing value\"}");
        return;
    }
    float t = server.arg("value").toFloat();
    if (t < 15.0f || t > 65.0f) {
        server.send(400, "application/json", "{\"ok\":false,\"error\":\"value out of range (15..65)\"}");
        return;
    }
    char tag[40];
    snprintf(tag, sizeof(tag), "flow · write target %.1f °C", t);
    publishIndoorRequest(tag, [&](esphome::samsung_ac::ProtocolRequest &r){
        r.water_outlet_target = t;
    });
}

// POST /api/control/fan-mode?value=<auto|low|medium|high>
// Sets fan-mode on the indoor unit (0x4006). Mostly relevant on
// ducted / AC-style units rather than monobloc EHS — included for
// MQTT-parity completeness; silently no-ops on units that don't
// expose a fan stage.
static void handleApiFanMode() {
    if (!requireAuth()) return;
    if (!server.hasArg("value")) {
        server.send(400, "application/json", "{\"ok\":false,\"error\":\"missing value\"}");
        return;
    }
    String v = server.arg("value");
    using esphome::samsung_ac::FanMode;
    FanMode m;
    if      (v == "auto")   m = FanMode::Auto;
    else if (v == "low")    m = FanMode::Low;
    else if (v == "medium" || v == "mid") m = FanMode::Mid;
    else if (v == "high")   m = FanMode::High;
    else {
        server.send(400, "application/json",
            "{\"ok\":false,\"error\":\"value must be auto|low|medium|high\"}");
        return;
    }
    char tag[40];
    snprintf(tag, sizeof(tag), "fan · write mode %s", v.c_str());
    publishIndoorRequest(tag, [&](esphome::samsung_ac::ProtocolRequest &r){
        r.fan_mode = m;
    });
}

// POST /api/control/legionella
// Writes the FSV3041–3045 anti-legionella cluster. Bypasses Samsung's
// installer-menu PIN, so we bounds-check every field and audit-log
// the write. Any missing arg is omitted from the publish_request,
// so partial saves work (e.g. toggle enabled without touching the
// time/temp). Missing args are NOT written; absent keys preserve
// the device's current value.
static void handleApiLegionella() {
    if (!requireAuth()) return;
    if (!getWritesEnabled()) {
        server.send(400, "application/json",
            "{\"ok\":false,\"error\":\"bus writes disabled — enable in Settings\"}");
        return;
    }
    if (!haPtr) {
        server.send(500, "application/json", "{\"ok\":false,\"error\":\"bridge unavailable\"}");
        return;
    }
    // Find the first indoor address.
    std::string target;
    for (const auto &a : haPtr->addresses()) {
        if (esphome::samsung_ac::get_address_type(a) ==
            esphome::samsung_ac::AddressType::Indoor && a.size() != 2) {
            target = a; break;
        }
    }
    if (target.empty()) {
        server.send(400, "application/json",
            "{\"ok\":false,\"error\":\"no indoor unit seen on bus yet\"}");
        return;
    }

    esphome::samsung_ac::ProtocolRequest req;
    String summary;     // human-readable line for the event log

    if (server.hasArg("enabled")) {
        bool on = (server.arg("enabled") == "1");
        req.disinfection_enabled = on;
        summary += String(on ? "on " : "off ");
    }
    if (server.hasArg("day")) {
        int d = server.arg("day").toInt();
        if (d < 0 || d > 7) {
            server.send(400, "application/json",
                "{\"ok\":false,\"error\":\"day out of range [0,7]\"}");
            return;
        }
        req.disinfection_day = (uint8_t)d;
        summary += String("day=") + d + " ";
    }
    if (server.hasArg("hour")) {
        int h = server.arg("hour").toInt();
        if (h < 0 || h > 23) {
            server.send(400, "application/json",
                "{\"ok\":false,\"error\":\"hour out of range [0,23]\"}");
            return;
        }
        req.disinfection_hour = (uint8_t)h;
        summary += String("hour=") + h + " ";
    }
    if (server.hasArg("targetC")) {
        float t = server.arg("targetC").toFloat();
        if (t < 50.0f || t > 70.0f) {
            server.send(400, "application/json",
                "{\"ok\":false,\"error\":\"targetC out of range [50,70] °C\"}");
            return;
        }
        req.disinfection_target_c = t;
        summary += String("target=") + String(t, 1) + "°C ";
    }
    if (server.hasArg("durationMin")) {
        int m = server.arg("durationMin").toInt();
        if (m < 5 || m > 60) {
            server.send(400, "application/json",
                "{\"ok\":false,\"error\":\"durationMin out of range [5,60]\"}");
            return;
        }
        req.disinfection_duration_min = (uint8_t)m;
        summary += String("dur=") + m + "min ";
    }

    // Nothing to write? Treat as a no-op, not an error.
    if (!req.disinfection_enabled && !req.disinfection_day &&
        !req.disinfection_hour && !req.disinfection_target_c &&
        !req.disinfection_duration_min) {
        server.send(400, "application/json",
            "{\"ok\":false,\"error\":\"no fields provided\"}");
        return;
    }

    auto *p = esphome::samsung_ac::get_protocol(target);
    if (!p) {
        server.send(500, "application/json", "{\"ok\":false,\"error\":\"no protocol\"}");
        return;
    }
    p->publish_request(haPtr, target, req);
    EVT_I("legionella · wrote %s→ %s", summary.c_str(), target.c_str());
    server.send(200, "application/json", "{\"ok\":true}");
}

// ─── Weather endpoints ────────────────────────────────────────────────────
// GET  /api/weather                — cached forecast (next 48h hourly)
// POST /api/weather/config         — save lat/lon/place to NVS
// GET  /api/weather/geocode?q=…    — resolve a place name to lat/lon via
//                                    Open-Meteo's free geocoding API
static void handleApiWeather() {
    if (!requireAuth()) return;
    const WeatherCache *w = weatherGet();
    String body;
    body.reserve(1024);
    body += "{\"valid\":";   body += w->valid ? "true" : "false"; body += ',';
    body += "\"lat\":";      body += String(cfgPtr ? cfgPtr->weatherLat : 1000.0f, 4); body += ',';
    body += "\"lon\":";      body += String(cfgPtr ? cfgPtr->weatherLon : 1000.0f, 4); body += ',';
    body += "\"place\":\"";  body += cfgPtr ? cfgPtr->weatherPlace : "";              body += "\",";
    body += "\"fetchedAt\":";body += String((unsigned long)w->fetchedAtEpoch);         body += ',';
    body += "\"lastError\":";body += String((int)w->lastError);                        body += ',';
    body += "\"firstHourEpoch\":"; body += String((unsigned long)w->firstHourEpoch);   body += ',';
    body += "\"timezone\":\""; body += w->timezone; body += "\",";
    body += "\"hourly\":[";
    for (uint8_t i = 0; i < w->hours; i++) {
        if (i) body += ',';
        if (isnan(w->hourly[i])) body += "null";
        else                     body += String(w->hourly[i], 1);
    }
    body += "]}";
    server.send(200, "application/json", body);
}

static void handleApiWeatherConfig() {
    if (!requireAuth()) return;
    if (!cfgPtr) {
        server.send(500, "application/json", "{\"ok\":false,\"error\":\"no config\"}");
        return;
    }
    if (!server.hasArg("lat") || !server.hasArg("lon")) {
        server.send(400, "application/json", "{\"ok\":false,\"error\":\"lat and lon required\"}");
        return;
    }
    float lat = server.arg("lat").toFloat();
    float lon = server.arg("lon").toFloat();
    if (lat < -90.0f || lat > 90.0f || lon < -180.0f || lon > 180.0f) {
        server.send(400, "application/json", "{\"ok\":false,\"error\":\"out of range\"}");
        return;
    }
    cfgPtr->weatherLat = lat;
    cfgPtr->weatherLon = lon;
    if (server.hasArg("place")) {
        String pl = server.arg("place");
        if (pl.length() > 0) {
            strncpy(cfgPtr->weatherPlace, pl.c_str(), sizeof(cfgPtr->weatherPlace) - 1);
            cfgPtr->weatherPlace[sizeof(cfgPtr->weatherPlace) - 1] = '\0';
        }
    }
    saveHvacConfig(*cfgPtr);
    weatherForceRefresh();
    EVT_I("weather · location set %.4f,%.4f (%s)", lat, lon, cfgPtr->weatherPlace);
    server.send(200, "application/json", "{\"ok\":true}");
}

// ─── Updater endpoints ────────────────────────────────────────────────────
// GET    /api/update/status   current version, latest seen, install state
// POST   /api/update/check    trigger a manifest fetch on the next tick
// POST   /api/update/install  start downloading + flashing on the next tick
// POST   /api/update/config   save auto-check / auto-install / window
//
// All four are compiled out when HEATSYNC_OTA_ENABLED=0 — see the route
// registrations + lambda stubs further down for the disabled-mode shims.
#if HEATSYNC_OTA_ENABLED
static void handleApiUpdateStatus() {
    if (!requireAuth()) return;
    const UpdateInfo *u = updaterGetInfo();
    String body;
    body.reserve(600);
    body += "{\"current\":\"";        body += u->currentVersion; body += "\",";
    body += "\"latest\":\"";           body += u->latestVersion;  body += "\",";
    body += "\"checked\":";            body += u->checked ? "true" : "false"; body += ',';
    body += "\"newAvailable\":";       body += u->newAvailable ? "true" : "false"; body += ',';
    body += "\"installing\":";         body += u->installing ? "true" : "false"; body += ',';
    body += "\"installPct\":";         body += String(u->installPct); body += ',';
    body += "\"size\":";               body += String(u->binarySize); body += ',';
    body += "\"released\":\"";         body += u->released;  body += "\",";
    body += "\"notesUrl\":\"";         body += u->notesUrl;  body += "\",";
    // Inline highlight bullets from the manifest. JSON-escape newlines
    // + quotes so the wire payload is valid; the client renders bullets
    // by splitting on \n.
    body += "\"notes\":\"";
    for (const char *p = u->notesBody; *p; p++) {
        if      (*p == '\n') body += "\\n";
        else if (*p == '\r') {} // skip
        else if (*p == '"')  body += "\\\"";
        else if (*p == '\\') body += "\\\\";
        else                 body += *p;
    }
    body += "\",";
    body += "\"lastCheckedEpoch\":";   body += String(u->lastCheckedEpoch); body += ',';
    body += "\"lastError\":\"";        body += u->lastError; body += "\",";
    if (cfgPtr) {
        body += "\"autoCheck\":";      body += cfgPtr->updateAutoCheck   ? "true" : "false"; body += ',';
        body += "\"autoInstall\":";    body += cfgPtr->updateAutoInstall ? "true" : "false"; body += ',';
        body += "\"windowStart\":";    body += String((unsigned)cfgPtr->updateWindowStartHour); body += ',';
        body += "\"windowEnd\":";      body += String((unsigned)cfgPtr->updateWindowEndHour);   body += ',';
        body += "\"channel\":\"";      body += cfgPtr->updateChannel; body += "\"";
    } else {
        body += "\"channel\":\"stable\"";
    }
    body += "}";
    server.send(200, "application/json", body);
}

static void handleApiUpdateCheck() {
    if (!requireAuth()) return;
    updaterRequestCheck();
    server.send(200, "application/json", "{\"ok\":true,\"queued\":true}");
}

static void handleApiUpdateInstall() {
    if (!requireAuth()) return;
    const UpdateInfo *u = updaterGetInfo();
    if (!u->checked) {
        server.send(400, "application/json", "{\"ok\":false,\"error\":\"no manifest fetched — run /api/update/check first\"}");
        return;
    }
    if (!u->newAvailable) {
        server.send(400, "application/json", "{\"ok\":false,\"error\":\"already on latest version\"}");
        return;
    }
    if (u->installing) {
        server.send(409, "application/json", "{\"ok\":false,\"error\":\"install already in progress\"}");
        return;
    }
    EVT_W("update · install queued by user from %s → %s",
          u->currentVersion, u->latestVersion);
    updaterRequestInstall();
    // Returns immediately; the next loopWebServer tick fires the install.
    // After ~30-60 s of blocked main loop the device reboots into the new
    // firmware. Caller's HTTP request will fail at that point — that's
    // the normal end state, not an error.
    server.send(200, "application/json", "{\"ok\":true,\"queued\":true}");
}

#endif // HEATSYNC_OTA_ENABLED — closing the UpdateStatus/Check/Install group

// ─── Carbon-intensity endpoints ──────────────────────────────────────────
// GET  /api/carbon/status   current intensity + forecast + region
// POST /api/carbon/config   toggle + (optionally) resolve postcode from
//                           current weather lat/lon
static void handleApiCarbonStatus() {
    if (!requireAuth()) return;
    const CarbonCache *c = carbonGet();
    String body;
    body.reserve(900);
    body += "{\"enabled\":";       body += c->enabled ? "true" : "false"; body += ',';
    body += "\"valid\":";          body += c->valid   ? "true" : "false"; body += ',';
    body += "\"postcode\":\"";     body += c->postcode; body += "\",";
    body += "\"region\":\"";       body += c->regionShortname; body += "\",";
    body += "\"currentG\":";       body += String(c->currentG); body += ',';
    body += "\"firstSlotEpoch\":"; body += String((unsigned long)c->firstSlotEpoch); body += ',';
    body += "\"lastFetchEpoch\":"; body += String((unsigned long)c->lastFetchEpoch); body += ',';
    body += "\"lastError\":\"";    body += c->lastError; body += "\",";
    body += "\"forecast\":[";
    for (int i = 0; i < c->forecastCount; i++) {
        if (i) body += ',';
        body += String(c->forecastG[i]);
    }
    body += "]}";
    server.send(200, "application/json", body);
}

static void handleApiCarbonConfig() {
    if (!requireAuth()) return;
    if (!cfgPtr) {
        server.send(500, "application/json", "{\"ok\":false,\"error\":\"no config\"}");
        return;
    }
    bool resolveRequested = server.hasArg("resolve") && server.arg("resolve") == "1";

    if (server.hasArg("enabled")) {
        cfgPtr->carbonEnabled = (server.arg("enabled") == "1");
    }
    if (server.hasArg("postcode")) {
        String pc = server.arg("postcode");
        pc.toUpperCase();
        pc.replace(" ", "");
        if (pc.length() < sizeof(cfgPtr->carbonPostcode)) {
            strncpy(cfgPtr->carbonPostcode, pc.c_str(), sizeof(cfgPtr->carbonPostcode) - 1);
            cfgPtr->carbonPostcode[sizeof(cfgPtr->carbonPostcode) - 1] = '\0';
        }
    }
    // Resolve from current weather lat/lon (one-shot, on settings save).
    if (resolveRequested) {
        if (cfgPtr->weatherLat < -90 || cfgPtr->weatherLat > 90) {
            server.send(400, "application/json",
                "{\"ok\":false,\"error\":\"set weather location first\"}");
            return;
        }
        char pc[8] = {};
        if (!carbonResolvePostcode(cfgPtr->weatherLat, cfgPtr->weatherLon, pc, sizeof(pc))) {
            server.send(502, "application/json",
                "{\"ok\":false,\"error\":\"postcode lookup failed\"}");
            return;
        }
        strncpy(cfgPtr->carbonPostcode, pc, sizeof(cfgPtr->carbonPostcode) - 1);
        cfgPtr->carbonPostcode[sizeof(cfgPtr->carbonPostcode) - 1] = '\0';
    }
    saveHvacConfig(*cfgPtr);
    carbonForceRefresh();
    String body = String("{\"ok\":true,\"postcode\":\"") + cfgPtr->carbonPostcode +
                  "\",\"enabled\":" + (cfgPtr->carbonEnabled ? "true" : "false") + "}";
    server.send(200, "application/json", body);
}

// ─── Octopus tariff auto-detect endpoints ──────────────────────────────
//  GET  /api/octopus/status — what's persisted (masked) + last result.
//  POST /api/octopus/lookup — fire the two HTTPS calls (~3-8 s),
//                              return proposed windows + rates. Does
//                              NOT persist anything by itself.
//  POST /api/octopus/apply  — apply proposed windows from the most
//                              recent lookup to cfgPtr->tariffWindows.
//
// The two-step lookup → apply flow is deliberate: the UI shows the
// proposed result and the user confirms before we overwrite their
// existing tariff windows. Octopus may auto-renew a customer to a new
// tariff version with slightly different windows, and silently
// overwriting their config would be surprising.

// Most-recent lookup result, kept in RAM between lookup + apply. Not
// persisted — if the device reboots between lookup and apply, the
// user clicks Look up again. This keeps the apply step honest about
// what's currently selected.
static octopus::LookupResult octLastResult;
static bool                  octLastValid = false;

static void handleApiOctopusStatus() {
    if (!requireAuth()) return;
    if (!cfgPtr) { server.send(500, "application/json", "{\"ok\":false}"); return; }
    char masked[24] = {0};
    octopus::maskKey(cfgPtr->octopusApiKey, masked, sizeof(masked));
    String body = "{";
    body += "\"hasKey\":";   body += (cfgPtr->octopusApiKey[0] ? "true" : "false");
    body += ",\"keyMasked\":\""; body += masked; body += "\"";
    body += ",\"account\":\"";   body += cfgPtr->octopusAccountNumber; body += "\"";
    body += ",\"lastValid\":";   body += (octLastValid ? "true" : "false");
    if (octLastValid) {
        body += ",\"tariffName\":\"";   body += octLastResult.tariffName;   body += "\"";
        body += ",\"productSlug\":\"";  body += octLastResult.productSlug;  body += "\"";
        body += ",\"peakPence\":";      body += String(octLastResult.peakPence, 2);
        body += ",\"offPeakPence\":";   body += String(octLastResult.offPeakPence, 2);
        body += ",\"windows\":[";
        for (int i = 0; i < octLastResult.windowCount; i++) {
            if (i > 0) body += ',';
            body += "{\"startHour\":"; body += octLastResult.windows[i].startHour;
            body += ",\"endHour\":";   body += octLastResult.windows[i].endHour;
            body += "}";
        }
        body += "]";
    }
    body += "}";
    server.send(200, "application/json", body);
}

static void handleApiOctopusLookup() {
    if (!requireAuth()) return;
    if (!cfgPtr) { server.send(500, "application/json", "{\"ok\":false,\"error\":\"no config\"}"); return; }

    // Accept key + account from POST args; fall back to persisted values
    // for the resync case. If neither path supplies them, refuse.
    String key  = server.hasArg("apiKey")  ? server.arg("apiKey")  : String(cfgPtr->octopusApiKey);
    String acct = server.hasArg("account") ? server.arg("account") : String(cfgPtr->octopusAccountNumber);
    if (key.length() == 0 || acct.length() == 0) {
        server.send(400, "application/json",
            "{\"ok\":false,\"error\":\"apiKey + account required\"}");
        return;
    }

    // Persist the credentials BEFORE firing — even if the lookup fails,
    // we want them stored so the user can fix one field and retry
    // without re-typing the other. Trim whitespace first.
    key.trim();
    acct.trim();
    strncpy(cfgPtr->octopusApiKey,        key.c_str(),  sizeof(cfgPtr->octopusApiKey)  - 1);
    cfgPtr->octopusApiKey[sizeof(cfgPtr->octopusApiKey) - 1] = '\0';
    strncpy(cfgPtr->octopusAccountNumber, acct.c_str(), sizeof(cfgPtr->octopusAccountNumber) - 1);
    cfgPtr->octopusAccountNumber[sizeof(cfgPtr->octopusAccountNumber) - 1] = '\0';
    saveHvacConfig(*cfgPtr);

    octLastResult = octopus::lookup(key, acct);
    octLastValid  = octLastResult.ok;
    // Persist half-hourly state + tariff_code so the Agile cache
    // fetcher knows what to fetch on each refresh. Cleared (false / "")
    // when the lookup lands on a static tariff or fails.
    cfgPtr->octopusHalfHourly = octLastResult.halfHourly;
    if (octLastResult.tariffCode[0]) {
        strncpy(cfgPtr->octopusTariffCode, octLastResult.tariffCode,
                sizeof(cfgPtr->octopusTariffCode) - 1);
        cfgPtr->octopusTariffCode[sizeof(cfgPtr->octopusTariffCode) - 1] = '\0';
    } else {
        cfgPtr->octopusTariffCode[0] = '\0';
    }
    saveHvacConfig(*cfgPtr);
    if (octLastResult.halfHourly) {
        octopus_agile::requestRefresh();   // start filling the cache immediately
    }

    String body = "{";
    body += "\"ok\":";          body += (octLastResult.ok ? "true" : "false");
    if (!octLastResult.ok) {
        body += ",\"error\":\""; body += octLastResult.errorMsg; body += "\"";
    } else {
        body += ",\"tariffName\":\"";   body += octLastResult.tariffName;   body += "\"";
        body += ",\"productSlug\":\"";  body += octLastResult.productSlug;  body += "\"";
        body += ",\"peakPence\":";      body += String(octLastResult.peakPence, 2);
        body += ",\"offPeakPence\":";   body += String(octLastResult.offPeakPence, 2);
        body += ",\"windows\":[";
        for (int i = 0; i < octLastResult.windowCount; i++) {
            if (i > 0) body += ',';
            body += "{\"startHour\":"; body += octLastResult.windows[i].startHour;
            body += ",\"endHour\":";   body += octLastResult.windows[i].endHour;
            body += "}";
        }
        body += "]";
    }
    body += "}";
    server.send(200, "application/json", body);
}

static void handleApiOctopusApply() {
    if (!requireAuth()) return;
    if (!cfgPtr) { server.send(500, "application/json", "{\"ok\":false,\"error\":\"no config\"}"); return; }
    if (!octLastValid) {
        server.send(400, "application/json",
            "{\"ok\":false,\"error\":\"no lookup result to apply — click Look up first\"}");
        return;
    }
    octopus::applyToConfig(*cfgPtr, octLastResult);
    saveHvacConfig(*cfgPtr);
    EVT_I("octopus · applied tariff '%s' → %d windows · peak=%.2fp off=%.2fp",
          octLastResult.tariffName, (int)octLastResult.windowCount,
          octLastResult.peakPence, octLastResult.offPeakPence);
    server.send(200, "application/json", "{\"ok\":true}");
}

// /api/octopus/agile/status — diagnostic view of the half-hourly
// price cache. Used by the schedule preview and as the canonical
// reference when someone reports "Agile mode picked a weird hour".
static void handleApiOctopusAgileStatus() {
    if (!requireAuth()) return;
    const octopus_agile::Cache *c = octopus_agile::get();
    String body = "{";
    body += "\"valid\":";     body += (c->valid ? "true" : "false");
    body += ",\"slotCount\":"; body += String((unsigned)c->slotCount);
    body += ",\"lastFetchEpoch\":"; body += String((unsigned long)c->lastFetchEpoch);
    body += ",\"lastError\":\""; body += c->lastError; body += "\"";
    // Cap exported slots at 48 (24 h) — enough for the chart, keeps
    // the JSON small even when the cache holds 96.
    uint16_t cap = c->slotCount;
    if (cap > 48) cap = 48;
    body += ",\"slots\":[";
    for (uint16_t i = 0; i < cap; i++) {
        if (i) body += ',';
        body += "{\"epoch\":"; body += String((unsigned long)c->slots[i].epochStart);
        body += ",\"pence\":"; body += String(c->slots[i].pence, 2);
        body += "}";
    }
    body += "]}";
    server.send(200, "application/json", body);
}

// POST /api/octopus/agile/refresh — force a refresh on the next tick.
// Used by the UI when the user wants to verify cache health.
static void handleApiOctopusAgileRefresh() {
    if (!requireAuth()) return;
    octopus_agile::requestRefresh();
    server.send(200, "application/json", "{\"ok\":true}");
}

#if HEATSYNC_OTA_ENABLED
static void handleApiUpdateConfig() {
    if (!requireAuth()) return;
    if (!cfgPtr) {
        server.send(500, "application/json", "{\"ok\":false,\"error\":\"no config\"}");
        return;
    }
    if (server.hasArg("autoCheck"))   cfgPtr->updateAutoCheck   = (server.arg("autoCheck")   == "1");
    if (server.hasArg("autoInstall")) cfgPtr->updateAutoInstall = (server.arg("autoInstall") == "1");
    if (server.hasArg("windowStart")) {
        int v = server.arg("windowStart").toInt();
        if (v >= 0 && v <= 23) cfgPtr->updateWindowStartHour = (uint8_t)v;
    }
    if (server.hasArg("windowEnd")) {
        int v = server.arg("windowEnd").toInt();
        if (v >= 0 && v <= 23) cfgPtr->updateWindowEndHour = (uint8_t)v;
    }
    if (server.hasArg("channel")) {
        String ch = server.arg("channel");
        if (ch == "stable" || ch == "beta") {
            strncpy(cfgPtr->updateChannel, ch.c_str(), sizeof(cfgPtr->updateChannel) - 1);
            cfgPtr->updateChannel[sizeof(cfgPtr->updateChannel) - 1] = '\0';
        }
    }
    saveHvacConfig(*cfgPtr);
    EVT_I("update · config saved (autoCheck=%d autoInstall=%d window=%u-%u channel=%s)",
          cfgPtr->updateAutoCheck, cfgPtr->updateAutoInstall,
          cfgPtr->updateWindowStartHour, cfgPtr->updateWindowEndHour,
          cfgPtr->updateChannel);
    server.send(200, "application/json", "{\"ok\":true}");
}
#endif // HEATSYNC_OTA_ENABLED — closing handleApiUpdateConfig

static void handleApiWeatherGeocode() {
    if (!requireAuth()) return;
    if (!server.hasArg("q")) {
        server.send(400, "application/json", "{\"ok\":false,\"error\":\"q required\"}");
        return;
    }
    String q = server.arg("q");
    float lat = 0, lon = 0;
    char place[40] = {};
    if (!weatherGeocode(q, lat, lon, place, sizeof(place))) {
        server.send(404, "application/json", "{\"ok\":false,\"error\":\"no match\"}");
        return;
    }
    String body;
    body.reserve(160);
    body += "{\"ok\":true,\"lat\":"; body += String(lat, 4);
    body += ",\"lon\":";             body += String(lon, 4);
    body += ",\"place\":\"";         body += place;
    body += "\"}";
    server.send(200, "application/json", body);
}


// ─── API token endpoints ──────────────────────────────────────────────────
// GET    returns {hasToken, prefix}  — prefix is the first 8 chars of
//        the PLAINTEXT, only available between generate+dismiss (held
//        in RAM, never persisted). After a reboot, hasToken is true
//        but prefix is empty — we no longer remember the plaintext.
// POST   creates a fresh 32-byte random token. The plaintext is
//        returned ONCE in the response — the user must save it now.
//        The SHA-256 hash is what we keep.
// DELETE revokes the token entirely.

static void handleApiTokenStatus() {
    if (!requireAuth()) return;
    String body = "{\"hasToken\":";
    body += (apiTokenHash[0] ? "true" : "false");
    body += ",\"prefix\":\"";
    body += apiTokenPrefix;
    body += "\"}";
    server.send(200, "application/json", body);
}

static void handleApiTokenGenerate() {
    if (!requireAuth()) return;
    // 32 bytes of entropy → 64 hex chars. esp_random() is hardware-RNG
    // backed on the ESP32, so this is fine for credential generation.
    char plain[65];
    for (int i = 0; i < 32; i++) snprintf(&plain[i * 2], 3, "%02x", (unsigned)(esp_random() & 0xFF));
    plain[64] = '\0';
    char hash[65];
    sha256Hex(plain, 64, hash);
    saveApiTokenHash(hash);
    // Stash the prefix so the UI can show it until the user dismisses
    // the "I've saved my token" confirmation. Plaintext-prefix is
    // visible to anyone who hits GET /api/auth/token from now until
    // either a reboot or a revoke — that's fine, the prefix alone
    // can't be used to authenticate.
    strncpy(apiTokenPrefix, plain, 8);
    apiTokenPrefix[8] = '\0';
    EVT_I("api-token · generated (prefix %s…)", apiTokenPrefix);
    char body[128];
    snprintf(body, sizeof(body), "{\"ok\":true,\"token\":\"%s\",\"prefix\":\"%s\"}", plain, apiTokenPrefix);
    server.send(200, "application/json", body);
}

static void handleApiTokenRevoke() {
    if (!requireAuth()) return;
    saveApiTokenHash("");
    apiTokenPrefix[0] = '\0';
    EVT_I("api-token · revoked");
    server.send(200, "application/json", "{\"ok\":true}");
}

// Runs once per minute. If either boost has expired, restore the
// pre-boost target and clear the flag.
static void boostExpiryTick() {
    if (!cfgPtr) return;
    static uint32_t lastMs = 0;
    if (millis() - lastMs < 60000) return;
    lastMs = millis();
    time_t now = time(nullptr);
    if (now < 24 * 3600) return;
    if (cfgPtr->boostHeatingActive && now >= (time_t)cfgPtr->boostHeatingUntilEpoch) {
        if (!std::isnan(cfgPtr->boostHeatingPriorTarget))
            writeHeatingTargetC(cfgPtr->boostHeatingPriorTarget);
        cfgPtr->boostHeatingActive = false;
        saveHvacConfig(*cfgPtr);
        EVT_I("boost · heating restored to %.1f °C", cfgPtr->boostHeatingPriorTarget);
    }
    if (cfgPtr->boostDhwActive && now >= (time_t)cfgPtr->boostDhwUntilEpoch) {
        if (!std::isnan(cfgPtr->boostDhwPriorTarget))
            writeDhwTargetC(cfgPtr->boostDhwPriorTarget);
        cfgPtr->boostDhwActive = false;
        saveHvacConfig(*cfgPtr);
        EVT_I("boost · DHW restored to %.1f °C", cfgPtr->boostDhwPriorTarget);
    }
}

// POST /api/control/heating-mode?mode=heat|cool|auto|off
// Sets the indoor unit's operation mode. "off" sends power=false; the
// other three send power=true plus the corresponding Mode enum so the
// unit always turns ON when the user picks a heating direction.
static void handleApiHeatingMode() {
    if (!requireAuth()) return;
    if (!getWritesEnabled()) {
        server.send(400, "application/json",
            "{\"ok\":false,\"error\":\"bus writes disabled — enable in Config\"}");
        return;
    }
    String m = server.arg("mode");
    if (m.length() == 0) {
        server.send(400, "application/json", "{\"ok\":false,\"error\":\"missing mode\"}");
        return;
    }
    if (!haPtr) {
        server.send(500, "application/json", "{\"ok\":false,\"error\":\"bridge unavailable\"}");
        return;
    }
    std::string target;
    for (const auto &addr : haPtr->addresses()) {
        if (esphome::samsung_ac::get_address_type(addr) ==
            esphome::samsung_ac::AddressType::Indoor && addr.size() != 2) {
            target = addr; break;
        }
    }
    if (target.empty()) {
        server.send(400, "application/json",
            "{\"ok\":false,\"error\":\"no indoor unit seen on bus yet\"}");
        return;
    }
    using esphome::samsung_ac::Mode;
    esphome::samsung_ac::ProtocolRequest req;
    if      (m == "off")  req.power = false;
    else if (m == "heat") { req.power = true; req.mode = Mode::Heat; }
    else if (m == "cool") { req.power = true; req.mode = Mode::Cool; }
    else if (m == "auto") { req.power = true; req.mode = Mode::Auto; }
    else {
        server.send(400, "application/json",
            "{\"ok\":false,\"error\":\"invalid mode (expected off|heat|cool|auto)\"}");
        return;
    }
    auto *p = esphome::samsung_ac::get_protocol(target);
    if (!p) {
        server.send(500, "application/json", "{\"ok\":false,\"error\":\"no protocol\"}");
        return;
    }
    p->publish_request(haPtr, target, req);
    EVT_I("mode · heating=%s → %s", m.c_str(), target.c_str());
    server.send(200, "application/json", "{\"ok\":true}");
}

// POST /api/control/dhw-mode?mode=eco|standard|power|force
static void handleApiDhwMode() {
    if (!requireAuth()) return;
    if (!getWritesEnabled()) {
        server.send(400, "application/json",
            "{\"ok\":false,\"error\":\"bus writes disabled — enable in Config\"}");
        return;
    }
    String m = server.arg("mode");
    if (m.length() == 0) {
        server.send(400, "application/json", "{\"ok\":false,\"error\":\"missing mode\"}");
        return;
    }
    if (!haPtr) {
        server.send(500, "application/json", "{\"ok\":false,\"error\":\"bridge unavailable\"}");
        return;
    }
    std::string target;
    for (const auto &addr : haPtr->addresses()) {
        if (esphome::samsung_ac::get_address_type(addr) ==
            esphome::samsung_ac::AddressType::Indoor && addr.size() != 2) {
            target = addr; break;
        }
    }
    if (target.empty()) {
        server.send(400, "application/json",
            "{\"ok\":false,\"error\":\"no indoor unit seen on bus yet\"}");
        return;
    }
    using esphome::samsung_ac::WaterHeaterMode;
    esphome::samsung_ac::ProtocolRequest req;
    if      (m == "eco")      req.waterheatermode = WaterHeaterMode::Eco;
    else if (m == "standard") req.waterheatermode = WaterHeaterMode::Standard;
    else if (m == "power")    req.waterheatermode = WaterHeaterMode::Power;
    else if (m == "force")    req.waterheatermode = WaterHeaterMode::Force;
    else {
        server.send(400, "application/json",
            "{\"ok\":false,\"error\":\"invalid mode (expected eco|standard|power|force)\"}");
        return;
    }
    auto *p = esphome::samsung_ac::get_protocol(target);
    if (!p) {
        server.send(500, "application/json", "{\"ok\":false,\"error\":\"no protocol\"}");
        return;
    }
    p->publish_request(haPtr, target, req);
    EVT_I("mode · dhw=%s → %s", m.c_str(), target.c_str());
    server.send(200, "application/json", "{\"ok\":true}");
}

// POST /api/control/dhw-power?on=1|0
// Toggles ENUM_in_water_heater_power (0x4065) on the first indoor unit.
static void handleApiDhwPower() {
    if (!requireAuth()) return;
    if (!getWritesEnabled()) {
        server.send(400, "application/json",
            "{\"ok\":false,\"error\":\"bus writes disabled — enable in Config\"}");
        return;
    }
    String os = server.arg("on");
    if (os.length() == 0) {
        server.send(400, "application/json", "{\"ok\":false,\"error\":\"missing on\"}");
        return;
    }
    bool on = (os == "1" || os == "true" || os == "on");
    if (!haPtr) {
        server.send(500, "application/json", "{\"ok\":false,\"error\":\"bridge unavailable\"}");
        return;
    }
    std::string target;
    for (const auto &addr : haPtr->addresses()) {
        if (esphome::samsung_ac::get_address_type(addr) ==
            esphome::samsung_ac::AddressType::Indoor && addr.size() != 2) {
            target = addr; break;
        }
    }
    if (target.empty()) {
        server.send(400, "application/json",
            "{\"ok\":false,\"error\":\"no indoor unit seen on bus yet\"}");
        return;
    }
    esphome::samsung_ac::ProtocolRequest req;
    req.water_heater_power = on;
    auto *p = esphome::samsung_ac::get_protocol(target);
    if (!p) {
        server.send(500, "application/json", "{\"ok\":false,\"error\":\"no protocol\"}");
        return;
    }
    p->publish_request(haPtr, target, req);
    EVT_I("dhw · write power=%s → %s", on ? "on" : "off", target.c_str());
    server.send(200, "application/json", "{\"ok\":true}");
}

// POST /api/control/dhw-target?value=<float 30..65>
// Writes the DHW (hot-water cylinder) target temperature (0x4235) to the
// first indoor unit on the bus. Mirrors the water-law-offset write path.
// Range matches typical EHS limits — adjust if your FSV 4011 differs.
static void handleApiDhwTarget() {
    if (!requireAuth()) return;
    if (!getWritesEnabled()) {
        server.send(400, "application/json",
            "{\"ok\":false,\"error\":\"bus writes disabled — enable in Config\"}");
        return;
    }
    String vs = server.arg("value");
    if (vs.length() == 0) {
        server.send(400, "application/json", "{\"ok\":false,\"error\":\"missing value\"}");
        return;
    }
    float v = vs.toFloat();
    if (v < 30.0f || v > 65.0f) {
        server.send(400, "application/json",
            "{\"ok\":false,\"error\":\"value out of range [30, 65] °C\"}");
        return;
    }
    if (!haPtr) {
        server.send(500, "application/json", "{\"ok\":false,\"error\":\"bridge unavailable\"}");
        return;
    }
    std::string target;
    for (const auto &addr : haPtr->addresses()) {
        if (esphome::samsung_ac::get_address_type(addr) ==
            esphome::samsung_ac::AddressType::Indoor && addr.size() != 2) {
            target = addr; break;
        }
    }
    if (target.empty()) {
        server.send(400, "application/json",
            "{\"ok\":false,\"error\":\"no indoor unit seen on bus yet\"}");
        return;
    }
    esphome::samsung_ac::ProtocolRequest req;
    req.target_water_temp = v;
    auto *p = esphome::samsung_ac::get_protocol(target);
    if (!p) {
        server.send(500, "application/json", "{\"ok\":false,\"error\":\"no protocol\"}");
        return;
    }
    p->publish_request(haPtr, target, req);
    EVT_I("dhw · write target=%.1f °C → %s", v, target.c_str());
    server.send(200, "application/json", "{\"ok\":true}");
}

static void handleApiSnifferRecent() {
    if (!requireAuth()) return;
    auto rows = sniffSnapshot();

    // Previous implementation called server.sendContent() once per entry
    // — up to 256 calls per response, each requiring an lwIP pbuf
    // allocation. Under heap pressure, one of those allocations would
    // fail; sendContent returns void so the failure was silent; the
    // handler kept iterating and emitting bytes that went nowhere; the
    // final sendContent("]}") also failed silently. Client received a
    // well-formed prefix that just stopped mid-array.
    //
    // Confirmed via repro harness in /tmp/heatsync-repro/: 7/142 requests
    // failed across 10 min of polling, every failure was truncation
    // (entries array left unclosed). See commit msg for details.
    //
    // Fix: aggregate into ChunkBuffer (≤10 sendContent calls regardless
    // of entry count) AND check connection state after each flush, so a
    // disconnect during the response logs and short-circuits instead of
    // wasting CPU on bytes nobody will receive.
    server.sendHeader("Cache-Control", "no-cache");
    server.setContentLength(CONTENT_LENGTH_UNKNOWN);
    server.send(200, "application/json", "");

    ChunkBuffer cb;
    char buf[256];

    // Track flush failures via the only signal available — WiFiClient's
    // connected() state. sendContent itself returns void so we can't
    // check it directly; the connection going away is the proxy.
    auto flushAndCheck = [&]() -> bool {
        cb.flush();
        return server.client().connected();
    };

    // Opening: totalSamples + entries array start.
    cb.appendFmt("{\"totalSamples\":%lu,\"entries\":[",
                 (unsigned long)sniffTotalSamples());

    uint32_t now = millis();
    bool   first = true;
    size_t emitted = 0;
    for (const auto &e : rows) {
        uint32_t sinceChange = now - e.lastChangedMs;
        const char *name = nasa_names::messageName(e.msgNo);
        const char *busTag = (e.bus == SnifferBus::F3F4) ? "f3" : "f1";
        int n = snprintf(buf, sizeof(buf),
            "%s{\"bus\":\"%s\",\"source\":\"%s\",\"msgNo\":%u,\"name\":%s%s%s,\"value\":%.3f,\"prevValue\":%.3f,"
            "\"samples\":%lu,\"changes\":%lu,\"sinceChangeMs\":%lu,"
            "\"lastChangedMsAbs\":%lu,\"wellKnown\":%s}",
            first ? "" : ",",
            busTag,
            e.source,
            (unsigned)e.msgNo,
            name ? "\"" : "null",  name ? name : "",  name ? "\"" : "",
            (double)e.value,
            (double)e.prevValue,
            (unsigned long)e.samples,
            (unsigned long)e.changes,
            (unsigned long)sinceChange,
            (unsigned long)(now - sinceChange),
            isWellKnownMessage(e.msgNo) ? "true" : "false");
        // Per-entry buf overflow has been observed in profiling — a long
        // message name + maxed-out integer fields can exceed 256 bytes.
        // Skip the entry rather than emit a partial JSON object.
        if (n <= 0 || n >= (int)sizeof(buf)) {
            EVT_W("sniffer · entry msgNo=0x%04x snprintf overflow (n=%d) — skipped",
                  (unsigned)e.msgNo, n);
            continue;
        }
        cb.appendBytes(buf, n);
        first = false;
        emitted++;

        // ChunkBuffer flushes when near-full; only the buffered-flush
        // boundaries can fail. Peek at the connection state at those
        // moments so we abort cleanly instead of looping uselessly.
        if (cb.pos >= ChunkBuffer::FLUSH_AT) {
            if (!flushAndCheck()) {
                EVT_W("sniffer · aborted after %u/%u entries — connection gone",
                      (unsigned)emitted, (unsigned)rows.size());
                return;   // Don't try to send closing brackets — they'd
                          // fail too and the client already saw a broken
                          // response. Letting the WebServer finish its
                          // chunked-encoding state machine on next request
                          // is cleaner than fighting it here.
            }
        }
    }

    // Closing brackets — only if connection is still alive. If the final
    // flush fails after this, the response will still be truncated but
    // we've done what we can.
    cb.appendRaw("]}");
    cb.flush();
}

// ─── Live heat-pump state ─────────────────────────────────────────────────

static void appendOptFloat(String &s, float v, int decimals = 1) {
    if (std::isnan(v)) { s += "null"; return; }
    s += String(v, decimals);
}

static const char *modeStrLive(esphome::samsung_ac::Mode m) {
    using esphome::samsung_ac::Mode;
    switch (m) {
        case Mode::Auto: return "auto";
        case Mode::Cool: return "cool";
        case Mode::Dry:  return "dry";
        case Mode::Fan:  return "fan_only";
        case Mode::Heat: return "heat";
        default:         return "unknown";
    }
}
static const char *fanStrLive(esphome::samsung_ac::FanMode m) {
    using esphome::samsung_ac::FanMode;
    switch (m) {
        case FanMode::Low:   return "low";
        case FanMode::Mid:   return "medium";
        case FanMode::High:  return "high";
        case FanMode::Auto:  return "auto";
        case FanMode::Turbo: return "turbo";
        case FanMode::Off:   return "off";
        default:             return "unknown";
    }
}

static void handleApiLive() {
    if (!requireAuth()) return;
    // Refactor history (heap audit):
    //   v1: String body + body += (93 ops, ~150 temp Strings per call)
    //   v2: chunked sendContent per field (~150 sendContent calls →
    //       ~150 lwIP pbuf allocations on Core 0 = different shape of
    //       the same heap problem)
    //   v3 (this version): ChunkBuffer aggregator — accumulate into a
    //       2 KB stack buffer, flush only when near-full. ~3
    //       sendContent calls per response, ~3 pbuf allocations. The
    //       actual fix that survives sustained dashboard polling.
    server.setContentLength(CONTENT_LENGTH_UNKNOWN);
    server.send(200, "application/json", "");

    ChunkBuffer cb;
    char buf[256];

    // Helpers — same shape as v2 but they now feed into `cb` instead
    // of going straight to server.sendContent. The buffered flush
    // pattern keeps lwIP pbuf allocs proportional to RESPONSE size,
    // not FIELD COUNT.
    auto emitRaw = [&](const char *literal) {
        cb.appendRaw(literal);
    };
    auto emitFmt = [&](const char *fmt, ...) {
        va_list ap;
        va_start(ap, fmt);
        int n = vsnprintf(buf, sizeof(buf), fmt, ap);
        va_end(ap);
        if (n > 0) cb.appendBytes(buf, n);
    };
    // 2026-06-16: skip unset fields rather than emitting null. The
    // dashboard JS (and faults/system_check pages) uses `v == null`
    // double-equals everywhere, which is true for both `null` AND
    // `undefined`, so omitting the field behaves identically for
    // every existing consumer (no `in object` checks anywhere in the
    // codebase as of audit on 2026-06-16). Payload shrinks ~30-50%
    // on partial-data devices like outdoor units where most fields
    // are null. Smaller payload → smaller TCP window → less PSRAM
    // serialization → faster /api/live polls.
    auto emitOptFloatKV = [&](const char *key, float v, int dec) {
        if (std::isnan(v)) return;
        int n = snprintf(buf, sizeof(buf), ",\"%s\":%.*f", key, dec, (double)v);
        if (n > 0) cb.appendBytes(buf, n);
    };
    auto emitOptBoolKV = [&](const char *key, bool v, bool isSet) {
        if (!isSet) return;
        int n = snprintf(buf, sizeof(buf), ",\"%s\":%s", key, v ? "true" : "false");
        if (n > 0) cb.appendBytes(buf, n);
    };
    auto emitOptIntKV = [&](const char *key, int v, bool isSet) {
        if (!isSet) return;
        int n = snprintf(buf, sizeof(buf), ",\"%s\":%d", key, v);
        if (n > 0) cb.appendBytes(buf, n);
    };
    auto emitOptFloatSetKV = [&](const char *key, float v, int dec, bool isSet) {
        if (!isSet) return;
        int n = snprintf(buf, sizeof(buf), ",\"%s\":%.*f", key, dec, (double)v);
        if (n > 0) cb.appendBytes(buf, n);
    };

    emitRaw("{\"devices\":[");
    auto addrs = liveAddresses();
    bool first = true;
    for (const auto &a : addrs) {
        const LiveDeviceState *s = liveStateGet(a);
        if (!s) continue;

        String name = device_names::get(a);
        if (!name.length()) name = a.c_str();
        auto type = esphome::samsung_ac::get_address_type(a);
        const char *typeStr =
            type == esphome::samsung_ac::AddressType::Indoor  ? "indoor"  :
            type == esphome::samsung_ac::AddressType::Outdoor ? "outdoor" : "other";

        uint32_t ageMs = millis() - s->lastUpdateMs;
        emitFmt("%s{\"address\":\"%s\",\"name\":\"%s\",\"type\":\"%s\",\"ageMs\":%lu",
                first ? "" : ",", a.c_str(), name.c_str(), typeStr,
                (unsigned long)ageMs);
        first = false;

        emitOptBoolKV("power", s->power, s->powerSet);
        if (s->modeSet) emitFmt(",\"mode\":\"%s\"", modeStrLive(s->mode));
        if (s->fanSet)  emitFmt(",\"fan\":\"%s\"",  fanStrLive(s->fan));

        // With the virtual setpoint on, roomTemp / targetTemp are the
        // reference room's; the unit's own stay alongside.
        if (virtual_setpoint::enabled() && !std::isnan(s->targetTemp)) {
            emitOptFloatKV("unitRoomTemp",   s->roomTemp,   1);
            emitOptFloatKV("unitTargetTemp", s->targetTemp, 1);
        }
        emitOptFloatKV("roomTemp",    std::isnan(s->roomTemp)   ? s->roomTemp   : virtual_setpoint::shownRoom(s->roomTemp),     1);
        emitOptFloatKV("targetTemp",  std::isnan(s->targetTemp) ? s->targetTemp : virtual_setpoint::shownTarget(s->targetTemp), 1);
        emitOptFloatKV("outdoorTemp", s->outdoorTemp, 1);
        emitOptFloatKV("evaIn",       s->evaIn,       1);
        emitOptFloatKV("evaOut",      s->evaOut,      1);

        emitOptFloatKV("flowTarget",  s->flowTarget,  1);
        emitOptFloatKV("flowActual",  s->flowActual,  1);
        emitOptFloatKV("waterInlet",  s->waterInlet,  1);

        emitOptFloatKV("tankTemp",    s->tankTemp,    1);
        emitOptFloatKV("dhwTarget",   s->dhwTarget,   1);
        emitOptBoolKV ("dhwPower",    s->dhwPower,    s->dhwPowerSet);
        if (s->dhwModeSet) emitFmt(",\"dhwMode\":\"%s\"",
            esphome::samsung_ac::water_heater_mode_to_str(s->dhwMode).c_str());

        emitOptFloatKV("powerW",      s->powerW,      0);
        emitOptFloatKV("energyKwh",   s->energyKwh,   1);
        emitOptFloatKV("currentA",    s->currentA,    2);
        emitOptFloatKV("voltageV",    s->voltageV,    1);
        emitOptIntKV  ("oduMode",     s->oduMode,     s->oduModeSet);
        emitOptIntKV  ("heatCool",    s->heatCool,    s->heatCoolSet);
        emitOptIntKV  ("errorCode",   s->errorCode,   s->errorSet);
        // Human-readable description from the PROGMEM lookup shipped in
        // commit 1738a44 (ha_bridge fault descriptions). Emit as a JSON
        // string key so the dashboard fault callout can render
        // "Fault E455 — Outdoor fan motor stuck" instead of a bare
        // number. Empty string when the code is 0 or unknown.
        if (s->errorSet && s->errorCode != 0) {
            const char *desc = samsungErrorDescription(s->errorCode);
            emitFmt(",\"errorDescription\":\"%s\"", desc ? desc : "");
        }
        emitOptFloatKV("humidity",    s->humidity,    0);
        emitOptIntKV  ("altMode",     s->altMode,     s->altModeSet);
        emitOptBoolKV ("swingV",      s->swingV,      s->swingVSet);
        emitOptBoolKV ("swingH",      s->swingH,      s->swingHSet);

        emitOptFloatKV("productCapaKw", s->productCapaKw, 1);
        emitOptIntKV  ("compCount",     s->compCount,     s->compCount   >= 0);
        emitOptIntKV  ("projectCode",   s->projectCode,   s->projectCode >= 0);

        emitOptBoolKV ("disinfectionEnabled",     s->disinfectionEnabled,
                                                  s->disinfectionEnabledSet);
        emitOptIntKV  ("disinfectionDay",         s->disinfectionDay,
                                                  s->disinfectionDaySet);
        emitOptIntKV  ("disinfectionHour",        s->disinfectionHour,
                                                  s->disinfectionHourSet);
        emitOptFloatKV("disinfectionTargetC",     s->disinfectionTargetC, 1);
        emitOptIntKV  ("disinfectionDurationMin", s->disinfectionDurationMin,
                                                  s->disinfectionDurationSet);

        emitOptBoolKV ("backupHeater",  s->backupHeater,  s->backupHeaterSet);
        emitOptBoolKV ("boosterHeater", s->boosterHeater, s->boosterHeaterSet);
        emitOptBoolKV ("pumpOn",        s->pumpOn,        s->pumpOnSet);
        emitOptIntKV  ("pumpPwm",       s->pumpPwm,       s->pumpPwmSet);
        emitOptFloatKV("flowRate",      s->flowRate,      2);
        emitOptFloatKV("flowSensorV",   s->flowSensorV,   2);
        emitOptIntKV  ("valve3Way",     s->valve3Way,     s->valve3WaySet);
        emitOptIntKV  ("defrostState",  s->defrostState,  s->defrostSet);
        emitOptFloatKV("compFreq",       s->compFreq,       1);
        emitOptFloatKV("compFreqTarget", s->compFreqTarget, 1);
        emitOptFloatKV("compFreqOrder",  s->compFreqOrder,  1);
        emitOptBoolKV ("compOn",        s->compOn,        s->compOnSet);
        // Short-cycling metric — compressor 0→1 edges in the last
        // hour. 0 is meaningful (= no starts this hour), so we always
        // emit a number, not null.
        emitFmt(",\"cyclesPerHour\":%d", compressorCyclesLastHour());
        emitOptIntKV  ("fanRpm",        s->fanRpm,        s->fanRpmSet);
        emitOptIntKV  ("eevMain",       s->eevMain,       s->eevMainSet);
        emitOptIntKV  ("eevIndoor",     s->eevIndoor,     s->eevIndoorSet);
        emitOptFloatKV("dischargeTemp", s->dischargeTemp, 1);
        emitOptFloatKV("suctionTemp",   s->suctionTemp,   1);
        emitOptFloatKV("highSatTemp",   s->highSatTemp,   1);
        emitOptFloatKV("lowSatTemp",    s->lowSatTemp,    1);
        emitOptFloatKV("waterLawOffset",s->waterLawOffset,1);
        emitOptFloatKV("waterLawTarget",s->waterLawTarget,1);

        emitOptIntKV  ("curveType",       s->curveType,    s->curveTypeSet);
        emitOptFloatKV("curveAmbMax",     s->curveAmbMax,     1);
        emitOptFloatKV("curveAmbMin",     s->curveAmbMin,     1);
        emitOptFloatKV("curveWl1FlowMax", s->curveWl1FlowMax, 1);
        emitOptFloatKV("curveWl1FlowMin", s->curveWl1FlowMin, 1);
        emitOptFloatKV("curveWl2FlowMax", s->curveWl2FlowMax, 1);
        emitOptFloatKV("curveWl2FlowMin", s->curveWl2FlowMin, 1);

        emitOptFloatKV("indoorOuterTemp",   s->indoorOuterTemp,   1);
        emitOptFloatKV("indoorCapacityKw",  s->indoorCapacityKw,  1);
        emitOptIntKV  ("indoorModelCode",   s->indoorModelCode,
                                            s->indoorModelCodeSet);
        emitOptFloatSetKV("fsvHeatTargetMax", s->fsvHeatTargetMax, 1, s->fsvHeatTargetMaxSet);
        emitOptFloatSetKV("fsvHeatTargetMin", s->fsvHeatTargetMin, 1, s->fsvHeatTargetMinSet);
        emitOptFloatSetKV("fsvDhwTargetMax",  s->fsvDhwTargetMax,  1, s->fsvDhwTargetMaxSet);
        emitOptFloatSetKV("fsvDhwTargetMin",  s->fsvDhwTargetMin,  1, s->fsvDhwTargetMinSet);
        emitOptFloatKV("tempRoomZone2",   s->tempRoomZone2,   1);
        emitOptFloatKV("tempTargetZone2", s->tempTargetZone2, 1);
        emitOptFloatKV("tempWaterOutletTargetZone2",
                                          s->tempWaterOutletTargetZone2, 1);
        emitOptFloatKV("tempWaterOutletZone1",
                                          s->tempWaterOutletZone1, 1);
        emitOptFloatKV("tempWaterOutletZone2",
                                          s->tempWaterOutletZone2, 1);

        emitOptBoolKV ("quietMode",     s->quietMode,    s->quietModeSet);
        emitOptBoolKV ("quietModeAlt",  s->quietModeAlt, s->quietModeAltSet);
        emitOptIntKV  ("quietLevel",    s->quietLevel,   s->quietLevelSet);
        {
            auto qa = quiet_state::isActive(
                s->quietMode,    s->quietModeSet,
                s->quietModeAlt, s->quietModeAltSet,
                s->quietLevel,   s->quietLevelSet);
            if (qa) emitFmt(",\"quietActive\":%s", *qa ? "true" : "false");
            else    emitRaw (",\"quietActive\":null");
        }

        emitOptFloatKV("thermalW", s->thermalW, 0);
        emitRaw("}");
    }
    emitRaw("]}");
    cb.flush();
}

static void handleApiSnifferReset() {
    if (!requireAuth()) return;
    // Reset sample/change counters but keep latest values — the user wants
    // to baseline-from-now after touching the remote.
    auto rows = sniffSnapshot();
    setupBusSniffer();
    for (auto &e : rows) sniffRecord(e.bus, e.source, e.msgNo, e.value);
    server.send(200, "application/json", "{\"ok\":true}");
}

// ─── API ───────────────────────────────────────────────────────────────────

static void handleApiStatus() {
    if (!requireAuth()) return;

    uint32_t up = millis() / 1000;
    uint32_t d = up / 86400, h = (up % 86400) / 3600, m = (up % 3600) / 60;

    const BusStats &bs = getBusStats();
    uint32_t lastAgeS = bs.lastPacketMs ? (millis() - bs.lastPacketMs) / 1000 : 0;
    size_t addrCount = busTargetPtr ? busTargetPtr->addresses().size() : 0;

    const char *mqttStateStr;
    switch (mqtt::getState()) {
        case mqtt::Disabled:   mqttStateStr = "disabled";   break;
        case mqtt::Connecting: mqttStateStr = "connecting"; break;
        case mqtt::Connected:  mqttStateStr = "connected";  break;
        default:               mqttStateStr = "error";      break;
    }

    char buf[768];
    snprintf(buf, sizeof(buf),
        "{\"version\":\"%s\","
        "\"uptime\":\"%lud %luh %lum\","
        "\"freeHeap\":%lu,"
        "\"ssid\":\"%s\","
        "\"ip\":\"%s\","
        "\"deviceName\":\"%s\","
        "\"bus\":{\"packetsOk\":%lu,\"packetsDiscarded\":%lu,"
        "\"packetsPerSec\":%.1f,\"bytesRx\":%lu,"
        "\"lastPacketAgeSec\":%lu,\"addressCount\":%u},"
        "\"mqtt\":{\"state\":\"%s\",\"clientId\":\"%s\","
        "\"lastError\":\"%s\",\"host\":\"%s\"},"
        "\"writes\":{\"enabled\":%s,\"txCount\":%lu,\"txBlocked\":%lu},"
        "\"safeMode\":{\"active\":%s,\"bootCounter\":%lu},"
        "\"inject\":{\"state\":\"%s\",\"lastC\":%s,\"count\":%lu,\"target\":\"%s\"}}",
        FW_VERSION,
        (unsigned long)d, (unsigned long)h, (unsigned long)m,
        (unsigned long)ESP.getFreeHeap(),
        WiFi.SSID().c_str(),
        WiFi.localIP().toString().c_str(),
        cfgPtr->deviceName,
        (unsigned long)bs.packetsOk, (unsigned long)bs.packetsDiscarded,
        bs.packetsPerSec, (unsigned long)bs.bytesRx,
        (unsigned long)lastAgeS, (unsigned)addrCount,
        mqttStateStr, mqtt::clientId(),
        mqtt::lastError(), cfgPtr->mqttHost,
        getWritesEnabled() ? "true" : "false",
        (unsigned long)getTxCount(), (unsigned long)getTxBlockedCount(),
        safeMode::active() ? "true" : "false",
        (unsigned long)safeMode::bootCounter(),
        [] {
            switch (getInjectStatus().state) {
                case InjectState::Disabled:       return "disabled";
                case InjectState::NoSensor:       return "no_sensor";
                case InjectState::Stale:          return "stale";
                case InjectState::RemoteConflict: return "remote_conflict";
                case InjectState::WaitingForBus:  return "waiting_for_bus";
                case InjectState::Active:         return "active";
                case InjectState::InjectFailed:   return "failed";
            }
            return "unknown";
        }(),
        std::isnan(getInjectStatus().lastInjectedC) ? "null" :
            (String(getInjectStatus().lastInjectedC, 1)).c_str(),
        (unsigned long)getInjectStatus().injectCount,
        getInjectStatus().targetAddress.c_str());
    server.send(200, "application/json", buf);
}

static void handleApiConfigGet() {
    if (!requireAuth()) return;
    char buf[1536];
    // Password is intentionally never returned.
    snprintf(buf, sizeof(buf),
        "{\"deviceName\":\"%s\",\"zoneLabel\":\"%s\","
        "\"mqttHost\":\"%s\",\"mqttPort\":%u,\"mqttUser\":\"%s\","
        "\"mqttTopicPrefix\":\"%s\",\"haDiscoveryPrefix\":\"%s\","
        "\"mqttDeviceTag\":\"%s\","
        "\"haEnabled\":%s,\"writesEnabled\":%s,\"roomTempInject\":%s,"
        "\"glycolPercent\":%u,"
        "\"dhwSchedEnabled\":%s,\"dhwSchedMode\":%u,"
        "\"dhwSchedFullTarget\":%.1f,\"dhwSchedMidTarget\":%.1f,"
        "\"dhwSchedHardLimit\":%.1f,"
        "\"dhwTankVolumeL\":%u,"
        "\"tariffWindows\":["
          "{\"startHour\":%u,\"endHour\":%u},"
          "{\"startHour\":%u,\"endHour\":%u},"
          "{\"startHour\":%u,\"endHour\":%u}"
        "],"
        "\"loadCompEnabled\":%s,\"loadCompKp\":%.1f,\"loadCompKd\":%.1f,"
        "\"loadCompTariffBoost\":%s,\"loadCompTariffAmount\":%.1f,"
        "\"tariffPeakPence\":%.1f,\"tariffOffPeakPence\":%.1f,"
        "\"heatNightEnabled\":%s,\"heatNightOffset\":%.1f,"
        "\"awayActive\":%s,\"awaySetbackC\":%.1f,"
        "\"boostHeatingActive\":%s,\"boostHeatingUntilEpoch\":%lu,"
        "\"boostDhwActive\":%s,\"boostDhwUntilEpoch\":%lu,"
        "\"vsEnabled\":%s,\"vsMaxOffsetC\":%.1f,\"vsSource\":%u,"
        "\"vsMqttTopic\":\"%s\"}",
        cfgPtr->deviceName, cfgPtr->zoneLabel,
        cfgPtr->mqttHost, (unsigned)cfgPtr->mqttPort, cfgPtr->mqttUser,
        cfgPtr->mqttTopicPrefix, cfgPtr->haDiscoveryPrefix,
        cfgPtr->mqttDeviceTag,
        cfgPtr->haEnabled ? "true" : "false",
        cfgPtr->writesEnabled ? "true" : "false",
        cfgPtr->roomTempInject ? "true" : "false",
        (unsigned)cfgPtr->glycolPercent,
        cfgPtr->dhwSchedEnabled ? "true" : "false",
        (unsigned)cfgPtr->dhwSchedMode,
        cfgPtr->dhwSchedFullTarget, cfgPtr->dhwSchedMidTarget,
        cfgPtr->dhwSchedHardLimit,
        (unsigned)cfgPtr->dhwTankVolumeL,
        (unsigned)cfgPtr->tariffWindows[0].startHour, (unsigned)cfgPtr->tariffWindows[0].endHour,
        (unsigned)cfgPtr->tariffWindows[1].startHour, (unsigned)cfgPtr->tariffWindows[1].endHour,
        (unsigned)cfgPtr->tariffWindows[2].startHour, (unsigned)cfgPtr->tariffWindows[2].endHour,
        cfgPtr->loadCompEnabled ? "true" : "false",
        cfgPtr->loadCompKp,
        cfgPtr->loadCompKd,
        cfgPtr->loadCompTariffBoost ? "true" : "false",
        cfgPtr->loadCompTariffAmount,
        cfgPtr->tariffPeakPence,
        cfgPtr->tariffOffPeakPence,
        cfgPtr->heatNightEnabled ? "true" : "false",
        cfgPtr->heatNightOffset,
        cfgPtr->awayActive ? "true" : "false",
        cfgPtr->awaySetbackC,
        cfgPtr->boostHeatingActive ? "true" : "false",
        (unsigned long)cfgPtr->boostHeatingUntilEpoch,
        cfgPtr->boostDhwActive ? "true" : "false",
        (unsigned long)cfgPtr->boostDhwUntilEpoch,
        cfgPtr->vsEnabled ? "true" : "false",
        cfgPtr->vsMaxOffsetC,
        (unsigned)cfgPtr->vsSource,
        cfgPtr->vsMqttTopic);
    server.send(200, "application/json", buf);
}

static void copyArg(const char *name, char *dst, size_t dstSize) {
    if (!server.hasArg(name)) return;
    String v = server.arg(name);
    strncpy(dst, v.c_str(), dstSize - 1);
    dst[dstSize - 1] = '\0';
}

static void handleApiConfigPost() {
    if (!requireAuth()) return;

    copyArg("deviceName",        cfgPtr->deviceName,        sizeof(cfgPtr->deviceName));
    copyArg("zoneLabel",         cfgPtr->zoneLabel,         sizeof(cfgPtr->zoneLabel));
    copyArg("mqttHost",          cfgPtr->mqttHost,          sizeof(cfgPtr->mqttHost));
    copyArg("mqttUser",          cfgPtr->mqttUser,          sizeof(cfgPtr->mqttUser));
    copyArg("mqttTopicPrefix",   cfgPtr->mqttTopicPrefix,   sizeof(cfgPtr->mqttTopicPrefix));
    copyArg("haDiscoveryPrefix", cfgPtr->haDiscoveryPrefix, sizeof(cfgPtr->haDiscoveryPrefix));
    copyArg("mqttDeviceTag",     cfgPtr->mqttDeviceTag,     sizeof(cfgPtr->mqttDeviceTag));

    // Only overwrite password if user submitted a non-empty value.
    if (server.hasArg("mqttPass") && server.arg("mqttPass").length() > 0) {
        copyArg("mqttPass", cfgPtr->mqttPass, sizeof(cfgPtr->mqttPass));
    }

    if (server.hasArg("mqttPort")) {
        int p = server.arg("mqttPort").toInt();
        if (p < 1 || p > 65535) {
            server.send(400, "application/json",
                "{\"ok\":false,\"error\":\"invalid port\"}");
            return;
        }
        cfgPtr->mqttPort = (uint16_t)p;
    }
    if (server.hasArg("haEnabled")) {
        cfgPtr->haEnabled = (server.arg("haEnabled") == "1");
    }
    if (server.hasArg("dhwSchedEnabled")) {
        cfgPtr->dhwSchedEnabled = (server.arg("dhwSchedEnabled") == "1");
    }
    if (server.hasArg("dhwSchedMode")) {
        int m = server.arg("dhwSchedMode").toInt();
        if (m >= 0 && m <= 4) cfgPtr->dhwSchedMode = (uint8_t)m;
    }
    if (server.hasArg("dhwTankVolumeL")) {
        int v = server.arg("dhwTankVolumeL").toInt();
        // 0 = auto-learn; otherwise 50..500 L (covers small electric to
        // large megaflo unvented). Out-of-range silently clamps to 0.
        if (v == 0 || (v >= 50 && v <= 500)) cfgPtr->dhwTankVolumeL = (uint16_t)v;
    }
    if (server.hasArg("loadCompEnabled")) {
        cfgPtr->loadCompEnabled = (server.arg("loadCompEnabled") == "1");
    }
    if (server.hasArg("loadCompKp")) {
        float v = server.arg("loadCompKp").toFloat();
        if (v >= 0.5f && v <= 5.0f) cfgPtr->loadCompKp = v;
    }
    if (server.hasArg("loadCompKd")) {
        float v = server.arg("loadCompKd").toFloat();
        if (v >= 0.0f && v <= 5.0f) cfgPtr->loadCompKd = v;
    }
    if (server.hasArg("loadCompTariffBoost")) {
        cfgPtr->loadCompTariffBoost = (server.arg("loadCompTariffBoost") == "1");
    }
    if (server.hasArg("loadCompTariffAmount")) {
        float v = server.arg("loadCompTariffAmount").toFloat();
        if (v >= 0.0f && v <= 5.0f) cfgPtr->loadCompTariffAmount = v;
    }
    if (server.hasArg("tariffPeakPence")) {
        float v = server.arg("tariffPeakPence").toFloat();
        if (v >= 0.0f && v <= 200.0f) cfgPtr->tariffPeakPence = v;
    }
    if (server.hasArg("tariffOffPeakPence")) {
        float v = server.arg("tariffOffPeakPence").toFloat();
        if (v >= 0.0f && v <= 200.0f) cfgPtr->tariffOffPeakPence = v;
    }
    if (server.hasArg("heatNightEnabled")) {
        cfgPtr->heatNightEnabled = (server.arg("heatNightEnabled") == "1");
    }
    if (server.hasArg("heatNightOffset")) {
        float v = server.arg("heatNightOffset").toFloat();
        if (v >= -5.0f && v <= 5.0f) cfgPtr->heatNightOffset = v;
    }
    auto getFloatArg = [](const char *n, float &dst, float lo, float hi) {
        if (!server.hasArg(n)) return;
        float v = server.arg(n).toFloat();
        if (v >= lo && v <= hi) dst = v;
    };
    auto getHourArg = [](const char *n, uint8_t &dst) {
        if (!server.hasArg(n)) return;
        int v = server.arg(n).toInt();
        if (v >= 0 && v <= 23) dst = (uint8_t)v;
    };
    getFloatArg("dhwSchedFullTarget", cfgPtr->dhwSchedFullTarget, 30.0f, 65.0f);
    getFloatArg("dhwSchedMidTarget",  cfgPtr->dhwSchedMidTarget,  30.0f, 65.0f);
    getFloatArg("dhwSchedHardLimit",  cfgPtr->dhwSchedHardLimit,  20.0f, 60.0f);
    // Tariff windows — three pairs (start, end). Argument names match
    // the JSON shape: tw0Start, tw0End, tw1Start, …
    for (int i = 0; i < TARIFF_WINDOW_MAX; i++) {
        char ns[12], ne[12];
        snprintf(ns, sizeof(ns), "tw%dStart", i);
        snprintf(ne, sizeof(ne), "tw%dEnd",   i);
        getHourArg(ns, cfgPtr->tariffWindows[i].startHour);
        getHourArg(ne, cfgPtr->tariffWindows[i].endHour);
    }

    if (server.hasArg("writesEnabled")) {
        cfgPtr->writesEnabled = (server.arg("writesEnabled") == "1");
        setWritesEnabled(cfgPtr->writesEnabled);
    }
    if (server.hasArg("roomTempInject")) {
        cfgPtr->roomTempInject = (server.arg("roomTempInject") == "1");
    }
    if (server.hasArg("vsEnabled")) {
        cfgPtr->vsEnabled = (server.arg("vsEnabled") == "1");
    }
    if (server.hasArg("vsMaxOffsetC")) {
        float v = server.arg("vsMaxOffsetC").toFloat();
        if (v >= 1.0f && v <= virtual_setpoint::MAX_LIMIT) cfgPtr->vsMaxOffsetC = v;
    }
    if (server.hasArg("vsSource")) {
        int v = server.arg("vsSource").toInt();
        if (v >= 0 && v <= 2) cfgPtr->vsSource = (uint8_t)v;
    }
    if (server.hasArg("vsMqttTopic")) {
        String t = server.arg("vsMqttTopic");
        t.trim();
        // A plain topic that fits and is safe in the config JSON.
        if (t.length() < sizeof(cfgPtr->vsMqttTopic) && virtual_setpoint::validReferenceTopic(t.c_str())) {
            strncpy(cfgPtr->vsMqttTopic, t.c_str(), sizeof(cfgPtr->vsMqttTopic) - 1);
            cfgPtr->vsMqttTopic[sizeof(cfgPtr->vsMqttTopic) - 1] = '\0';
        }
    }
    if (server.hasArg("glycolPercent")) {
        // Accept only the supported steps so the lookup table in
        // ha_bridge stays in sync. Anything else falls back to 0.
        int g = server.arg("glycolPercent").toInt();
        if (g == 0 || g == 10 || g == 20 || g == 30 || g == 40) {
            cfgPtr->glycolPercent = (uint8_t)g;
        }
    }

    saveHvacConfig(*cfgPtr);
    mqtt::shutdown();
    if (haPtr) haPtr->setup(*cfgPtr);
    mqtt::setup(*cfgPtr);
    virtual_setpoint::subscribe();
    server.send(200, "application/json", "{\"ok\":true}");
}

static void handleApiBus() {
    if (!requireAuth()) return;
    if (!busTargetPtr) {
        server.send(200, "application/json", "{\"addresses\":[]}");
        return;
    }
    String json = "{\"addresses\":[";
    bool first = true;
    for (const auto &addr : busTargetPtr->addresses()) {
        if (!first) json += ',';
        json += '"';
        json += addr.c_str();
        json += '"';
        first = false;
    }
    json += "]}";
    server.send(200, "application/json", json);
}

static void handleApiRestart() {
    if (!requireAuth()) return;
    server.send(200, "application/json", "{\"ok\":true}");
    delay(500);
    ESP.restart();
}

// Debug endpoints for the display state machine — used while
// diagnosing "tap on the screen doesn't seem to do anything".
//   POST /api/_test/display-cycle  → simulate a button short-press
//   POST /api/_test/display-redraw → force a full redraw next tick
//   POST /api/_test/display-page?n=N → jump directly to page N (0..3)
// All three return the same shape: {"ok":true,"page":N}.

static void handleApiTestDisplayCycle() {
    if (!requireAuth()) return;
    display::state::onButtonShortPress();
    char buf[48];
    snprintf(buf, sizeof(buf), "{\"ok\":true,\"page\":%u}",
             (unsigned)display::state::currentPage());
    server.send(200, "application/json", buf);
}

static void handleApiTestDisplayRedraw() {
    if (!requireAuth()) return;
    display::state::forceRedraw();
    server.send(200, "application/json", "{\"ok\":true}");
}

static void handleApiTestDisplayPage() {
    if (!requireAuth()) return;
    int n = -1;
    if (server.hasArg("n")) n = server.arg("n").toInt();
    if (n < 0 || n >= static_cast<int>(display::state::Page::_Count)) {
        server.send(400, "application/json", "{\"error\":\"bad_page\"}");
        return;
    }
    display::state::setPage(static_cast<display::state::Page>(n));
    // Read back the actual state — proves setPage took effect (or
    // didn't). If `actual != n` we have a real bug in setPage or
    // state.cpp's s_currentPage visibility.
    char buf[64];
    snprintf(buf, sizeof(buf),
        "{\"ok\":true,\"requested\":%d,\"actual\":%u}",
        n, (unsigned)display::state::currentPage());
    server.send(200, "application/json", buf);
}

// ─── Display config (ADR-009 phase 5c custom) ──────────────────────────────
// Per-page visibility + headline-value choice + backlight brightness.
// Persisted in HvacConfig (NVS). Applied live via display::state::applyConfig().

static void handleApiDisplayConfigGet() {
    if (!requireAuth() || !cfgPtr) return;
    char buf[320];
    snprintf(buf, sizeof(buf),
        "{\"showGlance\":%s,\"showDhw\":%s,\"showEnergy\":%s,\"showSystem\":%s,"
        "\"headlineGlance\":%u,\"headlineDhw\":%u,\"headlineEnergy\":%u,"
        "\"headlineSystem\":%u,\"brightness\":%u}",
        cfgPtr->displayShowGlance     ? "true" : "false",
        cfgPtr->displayShowDhw        ? "true" : "false",
        cfgPtr->displayShowEnergy     ? "true" : "false",
        cfgPtr->displayShowSystem     ? "true" : "false",
        (unsigned)cfgPtr->displayHeadlineGlance,
        (unsigned)cfgPtr->displayHeadlineDhw,
        (unsigned)cfgPtr->displayHeadlineEnergy,
        (unsigned)cfgPtr->displayHeadlineSystem,
        (unsigned)cfgPtr->displayBrightness);
    server.send(200, "application/json", buf);
}

static void handleApiDisplayConfigPost() {
    if (!requireAuth() || !cfgPtr) return;
    // Each field optional — omitted args keep their current value
    // (same partial-update pattern as /api/config).
    auto getBool = [](const char *k, bool dflt) -> bool {
        if (!server.hasArg(k)) return dflt;
        const String &v = server.arg(k);
        return (v == "1" || v == "true" || v == "on");
    };
    auto getU8 = [](const char *k, uint8_t dflt,
                    uint8_t minVal, uint8_t maxVal) -> uint8_t {
        if (!server.hasArg(k)) return dflt;
        int v = server.arg(k).toInt();
        if (v < minVal) v = minVal;
        if (v > maxVal) v = maxVal;
        return (uint8_t)v;
    };

    cfgPtr->displayShowGlance     = getBool("showGlance",     cfgPtr->displayShowGlance);
    cfgPtr->displayShowDhw        = getBool("showDhw",        cfgPtr->displayShowDhw);
    cfgPtr->displayShowEnergy     = getBool("showEnergy",     cfgPtr->displayShowEnergy);
    cfgPtr->displayShowSystem     = getBool("showSystem",     cfgPtr->displayShowSystem);
    cfgPtr->displayHeadlineGlance = getU8("headlineGlance",   cfgPtr->displayHeadlineGlance, 0, 3);
    cfgPtr->displayHeadlineDhw    = getU8("headlineDhw",      cfgPtr->displayHeadlineDhw,    0, 1);
    cfgPtr->displayHeadlineEnergy = getU8("headlineEnergy",   cfgPtr->displayHeadlineEnergy, 0, 2);
    cfgPtr->displayHeadlineSystem = getU8("headlineSystem",   cfgPtr->displayHeadlineSystem, 0, 2);
    // Brightness floor at 5: prevents a slider-all-the-way-left from
    // making the screen invisible. The operator can always read it
    // well enough to navigate back to /config/display and recover.
    cfgPtr->displayBrightness     = getU8("brightness",       cfgPtr->displayBrightness,     5, 255);

    saveHvacConfig(*cfgPtr);
    display::state::applyConfig();   // live-apply brightness + page-mask changes
    display::state::clearPreview();  // a save commits whatever was staged
    server.send(200, "application/json", "{\"ok\":true}");
}

// POST /api/display/preview — stage values in-memory + arm the 30s
// auto-revert. Same body shape as /api/display/config. Lets the
// operator see proposed changes on the device before committing.
// Skipping the saveHvacConfig() means a reboot or 30s timeout
// reverts to whatever was last persisted.
static void handleApiDisplayPreviewPost() {
    if (!requireAuth() || !cfgPtr) return;
    auto getBool = [](const char *k, bool dflt) -> bool {
        if (!server.hasArg(k)) return dflt;
        const String &v = server.arg(k);
        return (v == "1" || v == "true" || v == "on");
    };
    auto getU8 = [](const char *k, uint8_t dflt,
                    uint8_t minVal, uint8_t maxVal) -> uint8_t {
        if (!server.hasArg(k)) return dflt;
        int v = server.arg(k).toInt();
        if (v < minVal) v = minVal;
        if (v > maxVal) v = maxVal;
        return (uint8_t)v;
    };
    // Update in-memory cfg fields — display::state::startPreview()
    // calls applyConfig() which reads these. Same clamps as the
    // save path so a preview can't sneak around the brightness
    // floor or out-of-range headline indices.
    cfgPtr->displayShowGlance     = getBool("showGlance",     cfgPtr->displayShowGlance);
    cfgPtr->displayShowDhw        = getBool("showDhw",        cfgPtr->displayShowDhw);
    cfgPtr->displayShowEnergy     = getBool("showEnergy",     cfgPtr->displayShowEnergy);
    cfgPtr->displayShowSystem     = getBool("showSystem",     cfgPtr->displayShowSystem);
    cfgPtr->displayHeadlineGlance = getU8("headlineGlance",   cfgPtr->displayHeadlineGlance, 0, 3);
    cfgPtr->displayHeadlineDhw    = getU8("headlineDhw",      cfgPtr->displayHeadlineDhw,    0, 1);
    cfgPtr->displayHeadlineEnergy = getU8("headlineEnergy",   cfgPtr->displayHeadlineEnergy, 0, 2);
    cfgPtr->displayHeadlineSystem = getU8("headlineSystem",   cfgPtr->displayHeadlineSystem, 0, 2);
    cfgPtr->displayBrightness     = getU8("brightness",       cfgPtr->displayBrightness,     5, 255);

    display::state::startPreview();

    // Optional `page` parameter — jump to a specific page so the
    // operator immediately sees the previewed page rather than
    // whatever Glance currently shows. 0..3 valid.
    if (server.hasArg("page")) {
        int n = server.arg("page").toInt();
        if (n >= 0 && n < static_cast<int>(display::state::Page::_Count)) {
            display::state::setPage(static_cast<display::state::Page>(n));
        }
    }

    server.send(200, "application/json",
        "{\"ok\":true,\"expiresSec\":30}");
}

// /config/display page. Inline (not gzipped) — single small form, the
// extra ~3 KB unzipped delta is fine for a config page used rarely.
static const char CONFIG_DISPLAY_HTML[] PROGMEM =
R"H(<!DOCTYPE html><html><head><meta charset=utf-8>
<meta name=viewport content="width=device-width,initial-scale=1">
<title>Display — HeatSync</title>
<link rel=stylesheet href="/style.css">
</head><body><div class=app>
<nav class="brand-nav"><a href="/" style="color:var(--text);text-decoration:none;font-weight:600">HeatSync</a></nav>
<p style="margin:.4rem 0 1rem"><a href="/config" style="color:var(--text-2);text-decoration:none;font-size:.88rem">&larr; Settings</a></p>
<h1 class=hero>Display</h1>
<p class=hero-sub>Customise what shows on the device's on-board screen.</p>
<form id=f>
 <div class=card>
  <h3>Cycle pages</h3>
  <p class=hint>Tap the screen face to cycle. Disabled pages are skipped.</p>
  <label class=row><input type=checkbox id=showGlance><span>Glance &mdash; room temp, mode</span></label>
  <label class=row><input type=checkbox id=showDhw><span>Hot water &mdash; tank temp, mode</span></label>
  <label class=row><input type=checkbox id=showEnergy><span>Energy &mdash; kW, today's cost</span></label>
  <label class=row><input type=checkbox id=showSystem><span>System &mdash; IP, uptime</span></label>
 </div>

 <div class=card>
  <h3>Headline values</h3>
  <p class=hint>The big number at the top of each page. "Preview" shows it on the device for 30 s without saving.</p>
  <label class=row><span>Glance</span>
   <select id=headlineGlance>
    <option value=0>Room temp</option>
    <option value=1>Flow target</option>
    <option value=2>Flow actual</option>
    <option value=3>Outdoor temp</option>
   </select>
   <button type=button class=btn-secondary data-preview-page=0>Preview</button></label>
  <label class=row><span>Hot water</span>
   <select id=headlineDhw>
    <option value=0>Tank temp</option>
    <option value=1>DHW target</option>
   </select>
   <button type=button class=btn-secondary data-preview-page=1>Preview</button></label>
  <label class=row><span>Energy</span>
   <select id=headlineEnergy>
    <option value=0>Instant kW</option>
    <option value=1>Today's &pound;</option>
    <option value=2>Today's kWh</option>
   </select>
   <button type=button class=btn-secondary data-preview-page=2>Preview</button></label>
 </div>

 <div class=card>
  <h3>Brightness</h3>
  <p class=hint>5 = faint, 255 = max. Default 140 (~55%). Floor at 5 — the screen stays just visible enough for you to find this page again.</p>
  <label class=row><span>Level: <output id=brightnessOut>140</output></span>
   <input type=range id=brightness min=5 max=255 step=5></label>
 </div>

 <button type=submit class=btn-primary>Save</button>
 <div id=msg class=callout hidden></div>
</form>

<script>
const $=id=>document.getElementById(id);
async function load(){
 const r=await fetch('/api/display/config');
 const j=await r.json();
 $('showGlance').checked     = j.showGlance;
 $('showDhw').checked        = j.showDhw;
 $('showEnergy').checked     = j.showEnergy;
 $('showSystem').checked     = j.showSystem;
 $('headlineGlance').value   = j.headlineGlance;
 $('headlineDhw').value      = j.headlineDhw;
 $('headlineEnergy').value   = j.headlineEnergy;
 $('brightness').value       = j.brightness;
 $('brightnessOut').textContent = j.brightness;
}
$('brightness').addEventListener('input',e=>{ $('brightnessOut').textContent=e.target.value; });
function currentFormData(){
 const fd=new FormData();
 fd.append('showGlance',     $('showGlance').checked?'1':'0');
 fd.append('showDhw',        $('showDhw').checked?'1':'0');
 fd.append('showEnergy',     $('showEnergy').checked?'1':'0');
 fd.append('showSystem',     $('showSystem').checked?'1':'0');
 fd.append('headlineGlance', $('headlineGlance').value);
 fd.append('headlineDhw',    $('headlineDhw').value);
 fd.append('headlineEnergy', $('headlineEnergy').value);
 fd.append('brightness',     $('brightness').value);
 return fd;
}
// Preview buttons — POST staged values to /api/display/preview with
// a page index. Device jumps to that page for 30 s; if no save lands,
// it reloads the persisted values from NVS and reverts.
document.querySelectorAll('button[data-preview-page]').forEach(btn=>{
 btn.addEventListener('click',async ()=>{
  const fd=currentFormData();
  fd.append('page',btn.dataset.previewPage);
  const r=await fetch('/api/display/preview',{method:'POST',body:fd});
  const j=await r.json();
  const m=$('msg');m.hidden=false;
  m.className='callout '+(j.ok?'ok':'bad');
  m.textContent=j.ok?'Previewing on device for '+j.expiresSec+' s. Click Save to keep.':'Preview failed.';
  setTimeout(()=>{m.hidden=true;},4500);
 });
});
$('f').addEventListener('submit',async e=>{
 e.preventDefault();
 const r=await fetch('/api/display/config',{method:'POST',body:currentFormData()});
 const j=await r.json();
 const m=$('msg');m.hidden=false;
 m.className='callout '+(j.ok?'ok':'bad');
 m.textContent=j.ok?'Saved — screen updated.':'Failed.';
 setTimeout(()=>{m.hidden=true;},3500);
});
load();
</script>
</div></body></html>)H";

static void handleConfigDisplayPage() {
    if (!requireAuth()) return;
    server.send_P(200, "text/html", CONFIG_DISPLAY_HTML);
}

// ─── Coredump endpoints ─────────────────────────────────────────────────────
// Read the post-panic ELF backtrace stored in the coredump partition.
// See src/diag/coredump.h for the why. Decode the binary blob locally
// with `scripts/decode-coredump.sh` against the matching firmware .elf.

static void handleApiCoredumpInfo() {
    if (!requireAuth()) return;
    char buf[160];
    snprintf(buf, sizeof(buf),
        "{\"hasDump\":%s,\"size\":%lu,\"fwVersion\":\"%s\"}",
        coredumpHasDump() ? "true" : "false",
        (unsigned long)coredumpDumpSize(),
        FW_VERSION);
    server.send(200, "application/json", buf);
}

static void handleApiCoredumpGet() {
    if (!requireAuth()) return;
    if (!coredumpHasDump()) {
        server.send(404, "application/json",
            "{\"error\":\"no_dump\",\"message\":\"no coredump present\"}");
        return;
    }
    const uint32_t size = coredumpDumpSize();
    if (size == 0 || size > 96 * 1024) {
        // Defensive cap: our partition is 64 KB, anything bigger means
        // we mis-read the IDF API. Refuse rather than blow heap.
        server.send(500, "application/json",
            "{\"error\":\"size_out_of_range\"}");
        return;
    }
    // Stream the dump from flash in 1 KB chunks via a stack buffer.
    // The old implementation malloc'd the whole dump (31 KB) up front
    // — but that's exactly the allocation that fails when the heap is
    // fragmented, which is the heap state that often produced the
    // crash we're trying to investigate. Stack buffer + per-chunk
    // partition reads keep the worst-case heap impact ≈ 0.
    //
    // Suggest a filename that pins the firmware version, so the
    // decode script can find the matching .elf without guessing.
    String dispo = "attachment; filename=\"heatsync-coredump-";
    dispo += FW_VERSION;
    dispo += ".elf\"";
    server.sendHeader("Content-Disposition", dispo);
    server.setContentLength(size);
    server.send(200, "application/octet-stream", "");

    constexpr size_t CHUNK = 1024;
    uint8_t chunkBuf[CHUNK];
    size_t sent = 0;
    while (sent < size) {
        size_t take = coredumpReadChunk(chunkBuf, sent, CHUNK);
        if (take == 0) {
            // Partial response — the client will see a short read and
            // know to retry. Log so we can spot a flash-read regression.
            EVT_E("coredump · partial: sent %u of %u then chunk read failed",
                  (unsigned)sent, (unsigned)size);
            break;
        }
        server.sendContent((const char *)chunkBuf, take);
        sent += take;
    }
    EVT_I("coredump · served %u bytes to %s",
          (unsigned)sent, server.client().remoteIP().toString().c_str());
}

static void handleApiCoredumpErase() {
    if (!requireAuth()) return;
    if (coredumpErase()) {
        server.send(200, "application/json", "{\"ok\":true}");
    } else {
        server.send(500, "application/json", "{\"error\":\"erase_failed\"}");
    }
}

// ─── OTA ───────────────────────────────────────────────────────────────────
#if HEATSYNC_OTA_ENABLED

static void handleUpdateResult() {
    if (!requireAuth()) return;
    if (Update.hasError()) {
        server.send(200, "text/html",
                    "<h2>Update failed</h2><p><a href='/update'>Back</a></p>");
        return;
    }
    server.send(200, "text/html", "<h2>Update OK — rebooting…</h2>");
    delay(500);   // let the HTTP response hit the wire before we tear anything down

    // Peripheral teardown before ESP.restart(). The v0.10.0 OTA on
    // 2026-07-03 completed successfully but ESP.restart() from this
    // handler hung silently for 22 min (device power-cycled to
    // recover; image was fine — booted clean on power-on). The
    // hypothesis is a race in esp_restart_noos() when WiFi / lwIP /
    // MQTT are mid-operation: interrupts + cache + peripheral resets
    // can get wedged. Explicit shutdown of network peripherals
    // before restart is the industry-standard workaround and matches
    // what most ESP32-Arduino OTA projects do.
    //
    // Order matters: MQTT first (LWT publish + disconnect) so HA
    // sees "offline" cleanly; server.close() drops the HTTP
    // listener so no incoming connection can wedge lwIP mid-shutdown;
    // WiFi last so all its dependent stacks are quiesced first.
    mqtt::shutdown();
    server.close();
    WiFi.disconnect(true);
    WiFi.mode(WIFI_OFF);
    delay(500);   // let the disassoc + LWT propagate
    ESP.restart();
}

static void handleUpdateUpload() {
    if (!isAuthenticated()) return;
    HTTPUpload &upload = server.upload();
    if (upload.status == UPLOAD_FILE_START) {
        // OTA quiesce — see src/core/ota_state.h. Tells publishField,
        // the 30s MQTT burst-publish, and any other heap-hungry path
        // to bail out during the upload window. Frees ~3-5 KB of
        // transient heap that the upload needs for lwIP buffers +
        // Update.write() internal state.
        ota_state::g_inProgress = true;
#if HEATSYNC_BLE_ENABLED
        // Pause the BLE scanner — frees the radio so WiFi has full duty
        // cycle for the duration of the upload AND prevents NimBLE
        // scan-result allocations from competing for heap.
        NimBLEDevice::getScan()->stop();
#endif
        // Push the per-client read timeout way up. Default is 5 s which
        // isn't enough headroom when Update.write() blocks on a long flash
        // erase. 30 s is generous and still kills truly dead connections.
        server.client().setTimeout(30000);
        EVT_I("ota · start %s (BLE paused, MQTT pubs quiesced, timeout 30s)",
              upload.filename.c_str());
        if (!Update.begin(UPDATE_SIZE_UNKNOWN)) {
            Update.printError(Serial);
            EVT_E("ota · begin failed");
        }
    } else if (upload.status == UPLOAD_FILE_WRITE) {
        if (Update.write(upload.buf, upload.currentSize) != upload.currentSize) {
            Update.printError(Serial);
        }
    } else if (upload.status == UPLOAD_FILE_END) {
        if (Update.end(true)) {
            EVT_I("ota · success, %u bytes written", (unsigned)upload.totalSize);
            // Quiesce stays on; success path reboots from handleUpdateResult.
        } else {
            Update.printError(Serial);
            EVT_E("ota · end failed — restoring BLE + MQTT pubs");
            // On failure we'll continue running; clear the quiesce + restart
            // the scanner so the device is fully alive again.
            ota_state::g_inProgress = false;
#if HEATSYNC_BLE_ENABLED
            NimBLEDevice::getScan()->start(0, false);
#endif
        }
    } else if (upload.status == UPLOAD_FILE_ABORTED) {
        EVT_W("ota · aborted — restoring BLE + MQTT pubs");
        Update.abort();
        ota_state::g_inProgress = false;
#if HEATSYNC_BLE_ENABLED
        NimBLEDevice::getScan()->start(0, false);
#endif
    }
}
#endif // HEATSYNC_OTA_ENABLED — closing /update upload + result handlers

// Forward decls for handlers defined below loopWebServer (so the route
// table here can reference them).
static void handleApiFsvPoll();
static void handleApiFsvStatus();
static void handleApiFsvProbe();
static void handleApiDhwScheduleStatus();
static void handleApiLoadCompStatus();
static void handleApiCostStatus();
static void handleApiEnergyDaily();
static void handleApiEventsPersisted();
static void handleApiScheduleHeatingGet();
static void handleApiScheduleHeatingPost();
static void handleApiAwayToggle();
static void handleApiHeatingBoost();
static void handleApiDhwBoost();
static void handleApiQuietMode();
static void handleApiFlowTarget();
static void handleApiFanMode();
static void handleApiLegionella();
static void handleApiTokenStatus();
static void handleApiTokenGenerate();
static void handleApiTokenRevoke();

// ─── Setup ─────────────────────────────────────────────────────────────────

void setupWebServer(HvacConfig &cfg, HaBridge &haBridge) {
    cfgPtr = &cfg;
    haPtr  = &haBridge;
    loadSession();
    loadApiToken();

    const char *headerKeys[] = {"Cookie"};
    server.collectHeaders(headerKeys, 1);

    server.on("/",            HTTP_GET, handleDashboard);
    routes::room_reference::registerRoutes(server);
    routes::dashboard::registerRoutes(server);   // /dashboard.js ("/" stays as handleDashboard above)
    routes::heating::registerRoutes(server);     // /heating + /heating.js
    routes::hot_water::registerRoutes(server);   // /hot-water + /hot-water.js
    routes::schedule::registerRoutes(server);    // /schedule + /schedule.js
    routes::diagnostics::registerRoutes(server); // /diagnostics + /diagnostics.js
    routes::system::registerRoutes(server);      // /config/device-info + /system.js
    routes::wizard::registerRoutes(server);      // /wizard + /wizard.js
    server.on("/style.css",   HTTP_GET, handleStyle);
    server.on("/demo.js",     HTTP_GET, handleDemoJs);
    server.on("/heatsync.js", HTTP_GET, handleHeatsyncJs);
    routes::system_check::registerRoutes(server);   // /config/troubleshooting + /system-check.js
    routes::sniffer::registerRoutes(server);        // /sniffer + /sniffer.js
    routes::ble::registerRoutes(server);            // /config/sensors + /ble.js
    routes::update::registerRoutes(server);         // /config/firmware + /update.js
    routes::faults::registerRoutes(server);         // /faults + /faults.js
    routes::insights::registerRoutes(server);       // /insights + /insights.js
    routes::trends::registerRoutes(server);         // /trends + /trends.js + /uplot.{js,css}
    server.on("/icons.svg",   HTTP_GET, handleIconsSvg);
    server.on("/favicon.svg", HTTP_GET, handleFavicon);
    server.on("/favicon.ico", HTTP_GET, handleFavicon);
    server.on("/login",  HTTP_GET,  handleLoginPage);
    server.on("/login",  HTTP_POST, handleLoginPost);
    server.on("/logout", HTTP_GET,  handleLogout);
    routes::config_landing::registerRoutes(server);          // /config + /config.js
    routes::config_device::registerRoutes(server);           // /config/device + /config-device.js
    routes::config_energy::registerRoutes(server);           // /config/energy + /config-energy.js
    routes::config_home_assistant::registerRoutes(server);   // /config/home-assistant + /config-home-assistant.js
    routes::config_data_sources::registerRoutes(server);     // /config/data-sources + /config-data-sources.js
    routes::config_api::registerRoutes(server);              // /config/api (HTML-only)
    server.on("/config/general",        HTTP_GET, [](){ redirectTo("/config/device"); });          // pre-v0.9.0 URL
    // Legacy URL aliases — kept so /update POST upload-handler still
    // works for the existing release workflow + bookmarks. GET issues
    // 301 to the new URL; POST stays.
    server.on("/update", HTTP_GET, [](){ redirectTo("/config/firmware"); });
#if HEATSYNC_OTA_ENABLED
    // Browser firmware upload (POST). Disabled when OTA is off — there's
    // no inactive OTA partition to write to under huge_app layout, so
    // Update.begin would fail anyway. USB flash is the only path then.
    server.on("/update", HTTP_POST, handleUpdateResult, handleUpdateUpload);
#endif

    server.on("/api/status",  HTTP_GET,  handleApiStatus);
    server.on("/api/bus",     HTTP_GET,  handleApiBus);
    server.on("/api/config",  HTTP_GET,  handleApiConfigGet);
    server.on("/api/config",  HTTP_POST, handleApiConfigPost);
    server.on("/api/restart", HTTP_POST, handleApiRestart);

    server.on("/api/wizard/mqtt-test", HTTP_POST, handleApiWizardMqttTest);
    server.on("/api/wizard/ha-check",  HTTP_GET,  handleApiWizardHaCheck);
    server.on("/api/wizard/names",     HTTP_POST, handleApiWizardNames);
    server.on("/api/wizard/complete",  HTTP_POST, handleApiWizardComplete);

    server.on("/ble",             HTTP_GET, [](){ redirectTo("/config/sensors"); });
    server.on("/api/ble/sensors", HTTP_GET,  handleApiBleSensors);
    server.on("/api/ble/pair",    HTTP_POST, handleApiBlePair);
    server.on("/api/ble/unpair",  HTTP_POST, handleApiBleUnpair);

    server.on("/api/sniffer/recent", HTTP_GET,  handleApiSnifferRecent);
    server.on("/api/sniffer/reset",  HTTP_POST, handleApiSnifferReset);
    server.on("/api/registers/known", HTTP_GET, [](){
        if (!requireAuth()) return;
        // Stream the full TABLE so the shell tool + agents can resolve
        // names to hex without baking the list in client-side.
        server.sendHeader("Cache-Control", "public, max-age=300");
        server.setContentLength(CONTENT_LENGTH_UNKNOWN);
        server.send(200, "application/json", "");
        server.sendContent("{\"count\":");
        server.sendContent(String((unsigned)nasa_names::TABLE_LEN));
        server.sendContent(",\"entries\":[");
        char buf[80];
        for (size_t i = 0; i < nasa_names::TABLE_LEN; ++i) {
            int n = snprintf(buf, sizeof(buf),
                "%s{\"msgNo\":\"0x%04x\",\"name\":\"%s\"}",
                i ? "," : "",
                (unsigned)nasa_names::TABLE[i].msgNo,
                nasa_names::TABLE[i].name);
            if (n > 0 && n < (int)sizeof(buf)) server.sendContent(buf);
        }
        server.sendContent("]}");
    });

    server.on("/system",          HTTP_GET, [](){ redirectTo("/config/device-info"); });
    server.on("/fsv",             HTTP_GET,  handleFsvPage);
    server.on("/api/heat-loss/state",    HTTP_GET,  handleApiHeatLossState);
    server.on("/api/heat-loss/bins",     HTTP_GET,  handleApiHeatLossBins);
    server.on("/api/heat-loss/events",   HTTP_GET,  handleApiHeatLossEvents);
    server.on("/api/heat-loss/reset",    HTTP_POST, handleApiHeatLossReset);
    server.on("/api/live",        HTTP_GET,  handleApiLive);
    server.on("/api/control/water-law-offset", HTTP_POST, handleApiWaterLawOffset);
    server.on("/api/control/dhw-target",       HTTP_POST, handleApiDhwTarget);
    server.on("/api/control/dhw-power",        HTTP_POST, handleApiDhwPower);
    server.on("/api/control/dhw-mode",         HTTP_POST, handleApiDhwMode);
    server.on("/api/control/heating-mode",     HTTP_POST, handleApiHeatingMode);
    server.on("/api/control/heating-target",   HTTP_POST, handleApiHeatingTarget);
    server.on("/api/control/away",             HTTP_POST, handleApiAwayToggle);
    server.on("/api/control/heating-boost",    HTTP_POST, handleApiHeatingBoost);
    server.on("/api/control/legionella",       HTTP_POST, handleApiLegionella);
    routes::heating_curve::registerRoutes(server);
    server.on("/api/control/quiet-mode",       HTTP_POST, handleApiQuietMode);
    server.on("/api/control/flow-target",      HTTP_POST, handleApiFlowTarget);
    server.on("/api/control/fan-mode",         HTTP_POST, handleApiFanMode);
    server.on("/api/weather",                  HTTP_GET,  handleApiWeather);
    server.on("/api/weather/config",           HTTP_POST, handleApiWeatherConfig);
    server.on("/api/weather/geocode",          HTTP_GET,  handleApiWeatherGeocode);
#if HEATSYNC_OTA_ENABLED
    server.on("/api/update/status",            HTTP_GET,  handleApiUpdateStatus);
    server.on("/api/update/check",             HTTP_POST, handleApiUpdateCheck);
    server.on("/api/update/install",           HTTP_POST, handleApiUpdateInstall);
    server.on("/api/update/config",            HTTP_POST, handleApiUpdateConfig);
#else
    // OTA disabled — return a stable payload so the dashboard's update
    // card can display "USB-only mode" without 404-spamming the log.
    server.on("/api/update/status", HTTP_GET, [](){
        if (!requireAuth()) return;
        server.send(200, "application/json",
          "{\"otaEnabled\":false,\"current\":\"" FW_VERSION "\",\"latest\":\"" FW_VERSION
          "\",\"newAvailable\":false,\"installing\":false,\"lastError\":\"OTA disabled (USB-only mode)\"}");
    });
    server.on("/api/update/check",   HTTP_POST, [](){ if (requireAuth())
        server.send(400, "application/json", "{\"ok\":false,\"error\":\"OTA disabled\"}"); });
    server.on("/api/update/install", HTTP_POST, [](){ if (requireAuth())
        server.send(400, "application/json", "{\"ok\":false,\"error\":\"OTA disabled\"}"); });
    server.on("/api/update/config",  HTTP_POST, [](){ if (requireAuth())
        server.send(400, "application/json", "{\"ok\":false,\"error\":\"OTA disabled\"}"); });
#endif
    server.on("/api/carbon/status",            HTTP_GET,  handleApiCarbonStatus);
    server.on("/api/carbon/config",            HTTP_POST, handleApiCarbonConfig);
    server.on("/api/octopus/status",           HTTP_GET,  handleApiOctopusStatus);
    server.on("/api/octopus/lookup",           HTTP_POST, handleApiOctopusLookup);
    server.on("/api/octopus/apply",            HTTP_POST, handleApiOctopusApply);
    server.on("/api/octopus/agile/status",     HTTP_GET,  handleApiOctopusAgileStatus);
    server.on("/api/octopus/agile/refresh",    HTTP_POST, handleApiOctopusAgileRefresh);
    server.on("/api/auth/token",               HTTP_GET,  handleApiTokenStatus);
    server.on("/api/auth/token",               HTTP_POST, handleApiTokenGenerate);
    server.on("/api/auth/token",               HTTP_DELETE,handleApiTokenRevoke);
    server.on("/api/control/dhw-boost",        HTTP_POST, handleApiDhwBoost);
    routes::bus_probe::registerRoutes(server);
    server.on("/api/fsv/poll",                 HTTP_POST, handleApiFsvPoll);
    server.on("/api/fsv/status",               HTTP_GET,  handleApiFsvStatus);
    server.on("/api/fsv/probe",                HTTP_POST, handleApiFsvProbe);
    server.on("/api/dhw-schedule/status",      HTTP_GET,  handleApiDhwScheduleStatus);
    server.on("/api/load-comp/status",         HTTP_GET,  handleApiLoadCompStatus);
    server.on("/api/cost/status",              HTTP_GET,  handleApiCostStatus);
    server.on("/api/energy/daily",             HTTP_GET,  handleApiEnergyDaily);
    server.on("/api/events/persisted",         HTTP_GET,  handleApiEventsPersisted);
    server.on("/api/schedule/heating",         HTTP_GET,  handleApiScheduleHeatingGet);
    server.on("/api/schedule/heating",         HTTP_POST, handleApiScheduleHeatingPost);

    server.on("/api/system",      HTTP_GET,  handleApiSystem);
    server.on("/api/events",      HTTP_GET,  handleApiEvents);
    server.on("/api/events/recent", HTTP_GET, handleApiEventsRecent);
    server.on("/api/history",     HTTP_GET,  handleApiHistory);
    routes::cop::registerRoutes(server);
    routes::timeline::registerRoutes(server);
    routes::energy_monthly::registerRoutes(server);
    routes::export_::registerRoutes(server);
    // ADR-013 chunk 4 — device-side /app/* handler PARKED (task #212).
    // Implementation is in git history: `git show HEAD~15:src/web/routes/embedded_ui.cpp`.
    // Cold-boot heap regression traced to compiling the file at all;
    // root cause not yet identified. Legacy PROGMEM pages continue to
    // serve on the device.
    server.on("/api/diagnose",    HTTP_GET,  handleApiDiagnose);
    server.on("/api/system-check", HTTP_GET, handleApiSystemCheck);
    server.on("/api/coredump/info",  HTTP_GET,  handleApiCoredumpInfo);
    server.on("/api/coredump",       HTTP_GET,  handleApiCoredumpGet);
    server.on("/api/coredump/erase", HTTP_POST, handleApiCoredumpErase);

    server.on("/api/_test/display-cycle",  HTTP_POST, handleApiTestDisplayCycle);
    server.on("/api/_test/display-redraw", HTTP_POST, handleApiTestDisplayRedraw);
    server.on("/api/_test/display-page",   HTTP_POST, handleApiTestDisplayPage);

    server.on("/api/display/config",       HTTP_GET,  handleApiDisplayConfigGet);
    server.on("/api/display/config",       HTTP_POST, handleApiDisplayConfigPost);
    server.on("/api/display/preview",      HTTP_POST, handleApiDisplayPreviewPost);
    server.on("/config/display",           HTTP_GET,  handleConfigDisplayPage);
    server.on("/api/dhw-model",       HTTP_GET,  handleApiDhwModel);
    server.on("/api/net/probe",       HTTP_GET,  handleApiNetProbe);
    server.on("/api/wifi/scan",       HTTP_GET,  handleApiWifiScan);
    server.on("/api/wifi/select",     HTTP_POST, handleApiWifiSelect);
    server.on("/api/wifi/roam",       HTTP_POST, handleApiWifiRoam);
    server.on("/api/baseline",        HTTP_GET,  handleApiBaselineGet);
    server.on("/api/baseline/start",  HTTP_POST, handleApiBaselineStart);
    server.on("/api/baseline/cancel", HTTP_POST, handleApiBaselineCancel);

    server.begin();
    Serial.println(F("[web] HTTP server listening on :80"));
}

// ─── FSV poller ───────────────────────────────────────────────────────────
// Samsung's NASA bus doesn't broadcast FSV (installer-menu) values by
// default — they're set once at install and only travel on the wire when
// someone requests them. We send NASA Read packets for each register in
// rotation; the unit responds with the current value, our sniffer captures
// it, and the /fsv page populates.
//
// Driven from loopWebServer() so we tick on every server poll (~once per
// loop()). Bandwidth-light: one read every FSV_POLL_TICK_MS.

static const uint16_t FSV_POLL_REGS[] = {
    // Heating curve / DHW / installer parameters that /fsv knows about.
    0x4248, 0x427F, 0x4093, 0x4254, 0x4255, 0x4256, 0x4257,
    0x4258, 0x4259, 0x425a, 0x425b, 0x425c, 0x425d, 0x425e, 0x425f,
    0x4260, 0x4261, 0x4262, 0x4263, 0x4264, 0x4265, 0x4266, 0x4267,
    0x4269, 0x426a, 0x426b, 0x426c, 0x426d, 0x426e, 0x4270, 0x4271,
    0x4272, 0x4273, 0x4274, 0x4275, 0x4276, 0x4277, 0x4278, 0x4279,
    0x427a, 0x427b, 0x427c, 0x427d, 0x427e, 0x4286, 0x4287, 0x4288,
    0x4289, 0x428a, 0x4127, 0x4096, 0x424a, 0x424b, 0x424c, 0x424d,
    0x424e, 0x424f, 0x4250, 0x4251, 0x4252, 0x4253,
    // Anti-legionella cluster (FSV 3041–3046). Pulled in so the hot-water
    // page can show the schedule plainly. 0x4269/426A/426B already
    // included above; the enums (4099/409A) + max-heat (42CE) didn't
    // travel with the original heating-curve set.
    0x4099, 0x409A, 0x42CE,
    // Quiet / silence mode cluster. None are temperature-shaped so the
    // sniffer's "curve-shaped" highlight on /fsv won't flag them — we
    // poll explicitly to surface their values.
    0x4046, 0x406E, 0x4129,
};
static constexpr int FSV_POLL_TOTAL    = sizeof(FSV_POLL_REGS) / sizeof(FSV_POLL_REGS[0]);
static constexpr uint32_t FSV_POLL_TICK_MS = 250;   // ~15 s for a full cycle

static bool     fsvPollActive   = false;
static int      fsvPollIndex    = 0;
static uint32_t fsvPollLastMs   = 0;
static uint32_t fsvPollStartMs  = 0;

static void fsvPollerTick() {
    if (!fsvPollActive) return;
    if (baseline::isActive()) return;   // pause bus polling during calibration
    if (!haPtr || !getWritesEnabled()) {
        // Can't read without bus writes. Stop, leave state visible so the
        // page can render a useful error.
        fsvPollActive = false;
        return;
    }
    if (fsvPollIndex >= FSV_POLL_TOTAL) {
        EVT_I("fsv-poll · cycle complete (%d regs)", FSV_POLL_TOTAL);
        fsvPollActive = false;
        return;
    }
    uint32_t now = millis();
    if (now - fsvPollLastMs < FSV_POLL_TICK_MS) return;
    fsvPollLastMs = now;

    std::string indoor;
    for (const auto &a : haPtr->addresses()) {
        if (esphome::samsung_ac::get_address_type(a) ==
            esphome::samsung_ac::AddressType::Indoor && a.size() != 2) {
            indoor = a; break;
        }
    }
    if (indoor.empty()) return;
    using namespace esphome::samsung_ac;
    Address da = Address::parse(indoor);
    if (da.klass == AddressClass::Undefined) return;

    Packet packet = Packet::createa_partial(da, DataType::Read);
    MessageSet ms(static_cast<MessageNumber>(FSV_POLL_REGS[fsvPollIndex]));
    packet.messages.push_back(ms);

    auto bytes = packet.encode();
    haPtr->publish_data(packet.command.packetNumber, std::move(bytes));
    fsvPollIndex++;
}

static void handleApiFsvPoll() {
    if (!requireAuth()) return;
    if (!getWritesEnabled()) {
        server.send(400, "application/json",
            "{\"ok\":false,\"error\":\"bus writes disabled — needed for FSV reads\"}");
        return;
    }
    fsvPollActive  = true;
    fsvPollIndex   = 0;
    fsvPollLastMs  = 0;
    fsvPollStartMs = millis();
    EVT_I("fsv-poll · started (%d regs)", FSV_POLL_TOTAL);
    server.send(200, "application/json", "{\"ok\":true}");
}

static void handleApiFsvStatus() {
    if (!requireAuth()) return;
    String body = "{";
    body += "\"active\":";  body += (fsvPollActive ? "true" : "false");
    body += ",\"index\":";  body += String(fsvPollIndex);
    body += ",\"total\":";  body += String(FSV_POLL_TOTAL);
    body += ",\"elapsedMs\":"; body += String((unsigned long)(millis() - fsvPollStartMs));
    body += "}";
    server.send(200, "application/json", body);
}

// ─── FSV source-address probe ──────────────────────────────────────────────
// Sends ONE Read Request for a single register, with a caller-specified
// source AddressClass impersonating something other than our usual
// JIGTester (0x80). Waits up to ~1 s for the indoor unit to respond, and
// reports whether the sniffer cache saw a fresh value for the target
// register. Diagnostic only — does not change normal fsvPoller behaviour.
//
// Args:
//   target=<hex>   register to probe (e.g. 4254 for FSV2011)
//   source=<hex>   AddressClass byte to spoof (e.g. 50 for WiredRemote,
//                  60 for OnOffController, 20 for Indoor, 10 for Outdoor).
//                  Default: 80 (JIGTester, our normal behaviour).
//
// Returns the value seen (if any) and latency, plus the entry's age.
// Used to test the "indoor refuses Requests from JIGTester for some FSVs
// but accepts them from WiredRemote" theory.
static void handleApiFsvProbe() {
    if (!requireAuth()) return;
    if (!getWritesEnabled()) {
        server.send(400, "application/json",
            "{\"ok\":false,\"error\":\"bus writes disabled — needed for probe\"}");
        return;
    }
    if (!haPtr) {
        server.send(500, "application/json", "{\"ok\":false,\"error\":\"bridge unavailable\"}");
        return;
    }
    if (!server.hasArg("target")) {
        server.send(400, "application/json",
            "{\"ok\":false,\"error\":\"target=<hex msgno> required\"}");
        return;
    }

    uint16_t target = (uint16_t)strtol(server.arg("target").c_str(), nullptr, 16);
    uint8_t  srcKlass = 0x80;   // JIGTester default
    if (server.hasArg("source")) {
        srcKlass = (uint8_t)strtol(server.arg("source").c_str(), nullptr, 16);
    }

    std::string indoor;
    for (const auto &a : haPtr->addresses()) {
        if (esphome::samsung_ac::get_address_type(a) ==
            esphome::samsung_ac::AddressType::Indoor && a.size() != 2) {
            indoor = a; break;
        }
    }
    if (indoor.empty()) {
        server.send(400, "application/json",
            "{\"ok\":false,\"error\":\"no indoor unit seen on bus yet\"}");
        return;
    }
    using namespace esphome::samsung_ac;
    Address da = Address::parse(indoor);
    if (da.klass == AddressClass::Undefined) {
        server.send(500, "application/json", "{\"ok\":false,\"error\":\"invalid indoor address\"}");
        return;
    }

    // Snapshot the sniffer cache *before* sending so we can detect a
    // response landing as a new "lastSeenMs" advance for msgNo=target.
    uint32_t preSendMs = millis();
    uint32_t baselineLastSeen = 0;
    for (const auto &e : sniffSnapshot()) {
        if (e.msgNo == target && e.lastSeenMs > baselineLastSeen) {
            baselineLastSeen = e.lastSeenMs;
        }
    }

    // Build the packet, override source class, send.
    Packet packet = Packet::createa_partial(da, DataType::Read);
    packet.sa.klass = (AddressClass)srcKlass;
    // Channel + address kept at our defaults (0xFF/0). The indoor's
    // whitelist test is widely understood to key on the class byte alone.
    MessageSet ms(static_cast<MessageNumber>(target));
    packet.messages.push_back(ms);
    haPtr->publish_data(packet.command.packetNumber, packet.encode());
    EVT_I("fsv-probe · sent target=0x%04X source-klass=0x%02X", target, srcKlass);

    // Poll the sniffer for ~1.5 s looking for a fresh entry. CRUCIAL:
    // we have to keep loopBus() running ourselves — handleClient is
    // single-threaded so the main loop's loopBus() never fires while
    // we're stuck here, and any indoor response would just sit in the
    // UART buffer until we return. Calling loopBus() each iteration
    // drains incoming bytes and feeds them to the NASA decoder, which
    // then routes to set_custom_sensor → sniffRecord.
    const uint32_t deadline = millis() + 1500;
    bool   responded = false;
    float  value = 0;
    uint32_t respMs = 0;
    std::string respSource;
    while (millis() < deadline) {
        loopBus();
        delay(20);
        for (const auto &e : sniffSnapshot()) {
            if (e.msgNo == target && e.lastSeenMs > preSendMs) {
                responded = true;
                value = e.value;
                respMs = e.lastSeenMs;
                respSource = e.source;
                break;
            }
        }
        if (responded) break;
    }
    uint32_t latencyMs = responded ? (respMs - preSendMs) : 0;

    String body;
    body.reserve(256);
    body += "{\"ok\":true,";
    body += "\"target\":\"0x"; body += String(target, HEX); body += "\",";
    body += "\"sourceKlass\":\"0x"; body += String(srcKlass, HEX); body += "\",";
    body += "\"responded\":"; body += responded ? "true" : "false";
    if (responded) {
        body += ",\"value\":"; body += String(value, 1);
        body += ",\"latencyMs\":"; body += String((unsigned long)latencyMs);
        body += ",\"respSource\":\""; body += respSource.c_str(); body += "\"";
    }
    body += "}";
    server.send(200, "application/json", body);
}

// ─── DHW schedule ─────────────────────────────────────────────────────────
// Scheduler tick + MQTT publish live in src/dhw/scheduler.cpp now —
// see Phase A architecture pass (2026-05-29). The /api/dhw-schedule/
// status handler stays here as a thin wrapper that reads the module's
// accessors. loopWebServer() calls dhw_scheduler::tick() + ::publish()
// instead of the old in-file Tick functions.


// Night-uplift formerly had its own tick that nudged target_temp at the
// off-peak boundary and remembered the prior value for restoration.
// That fought with the user's slider, the new heating schedule, and the
// Away mode. It's been folded into the load-comp tick as an additive
// water-law-offset term (register 0x4248), so it shifts the *flow*
// curve instead of touching the room setpoint. heatNightStatus stays
// declared so callers can still query it.
static const char *heatNightStatus = "disabled";

static void handleApiDhwScheduleStatus() {
    if (!requireAuth()) return;
    char body[420];
    int hourNow = -1;
    time_t epoch = time(nullptr);
    if (epoch >= 24 * 3600) {
        struct tm tmv; localtime_r(&epoch, &tmv); hourNow = tmv.tm_hour;
    }
    bool offPeak = cfgPtr && tariff::isOffPeakHour(hourNow, *cfgPtr);
    uint8_t mode = cfgPtr ? cfgPtr->dhwSchedMode : 0;
    uint16_t reheatMin = dhw_scheduler::reheatMinutes();
    const char *volSource = dhw_scheduler::tankVolumeSource();
    // Modes 2 (EFFICIENCY), 3 (COMBO), 4 (AGILE) all populate the
    // effWindow accessor (mode 2/3 from computeEfficiencyWindow,
    // mode 4 from octopus_agile::cheapestBlock). Modes 0/1 leave it null.
    //
    // forecastPeakC is overloaded: degrees for modes 2/3, average
    // pence/kWh for mode 4. The DHW page JS picks the right label.
    char effBlock[180]; effBlock[0] = '\0';
    // Force a fresh recompute for modes 2/3 so an ad-hoc status poll
    // sees current data, not a value up to 60 s stale.
    dhw_scheduler::recomputeEfficiencyWindow(mode);
    if (mode == 2 || mode == 3 || mode == 4) {
        auto w = dhw_scheduler::effWindow();
        if (w.endEpoch > 0) {
            snprintf(effBlock, sizeof(effBlock),
                ",\"effWindow\":{\"startEpoch\":%lu,\"endEpoch\":%lu,\"forecastPeakC\":%.1f}",
                (unsigned long)w.startEpoch,
                (unsigned long)w.endEpoch,
                w.forecastPeak);
        } else {
            snprintf(effBlock, sizeof(effBlock),
                ",\"effWindow\":null");
        }
    }
    snprintf(body, sizeof(body),
        "{\"enabled\":%s,\"mode\":%u,\"hour\":%d,\"offPeak\":%s,\"status\":\"%s\","
        "\"reheatMin\":%u,\"tankVolumeSource\":\"%s\"%s}",
        cfgPtr && cfgPtr->dhwSchedEnabled ? "true" : "false",
        (unsigned)mode,
        hourNow,
        offPeak ? "true" : "false",
        dhw_scheduler::statusText(),
        (unsigned)reheatMin,
        volSource,
        effBlock);
    server.send(200, "application/json", body);
}

// ─── Load compensation ────────────────────────────────────────────────────
// Tick + state live in src/heat/load_comp.cpp now. The handler stays
// here as a thin wrapper that reads the module's accessors.
static void handleApiLoadCompStatus() {
    if (!requireAuth()) return;
    char body[320];
    float err   = load_comp::lastErr();
    float slope = load_comp::lastSlope();
    snprintf(body, sizeof(body),
        "{\"enabled\":%s,\"kp\":%.1f,\"kd\":%.1f,\"err\":%s,\"slope\":%s,"
        "\"offset\":%.1f,\"cyclesLastHour\":%d,\"status\":\"%s\"}",
        cfgPtr && cfgPtr->loadCompEnabled ? "true" : "false",
        cfgPtr ? cfgPtr->loadCompKp : 2.0f,
        cfgPtr ? cfgPtr->loadCompKd : 1.0f,
        std::isnan(err)   ? "null" : (String(err,   2)).c_str(),
        std::isnan(slope) ? "null" : (String(slope, 2)).c_str(),
        load_comp::currentOffset(),
        load_comp::cyclesLastHour(),
        load_comp::statusText());
    server.send(200, "application/json", body);
}

// ─── Tariff cost accounting ───────────────────────────────────────────────
// Tick + state + NVS persistence live in src/energy/cost.cpp now.
// The handler stays here as a thin wrapper that reads the module's
// Snapshot accessor.
static void handleApiCostStatus() {
    if (!requireAuth()) return;
    // Live "right now" power reading from the outdoor unit for the
    // cost-per-hour display (separate from the once-a-minute tick).
    float powerW = 0;
    if (haPtr) {
        for (const auto &a : haPtr->addresses()) {
            if (esphome::samsung_ac::get_address_type(a) !=
                esphome::samsung_ac::AddressType::Outdoor) continue;
            if (a.size() == 2) continue;
            const LiveDeviceState *s = liveStateGet(a);
            if (s && !std::isnan(s->powerW)) { powerW = s->powerW; break; }
        }
    }
    auto cs = energy_cost::snapshot();
    float costPerHourNow = (powerW / 1000.0f) * cs.rateNowPence;

    // Per-mode totals (legacy shape — still consumed by older clients
    // and the docs-demo `?demo=1` JS). Derive from the 8 cells so they
    // always reconcile with the per-tariff split.
    double heatingKwh = cs.heatingPeak + cs.heatingOffPeak;
    double dhwKwh     = cs.dhwPeak     + cs.dhwOffPeak;
    double defrostKwh = cs.defrostPeak + cs.defrostOffPeak;
    double standbyKwh = cs.standbyPeak + cs.standbyOffPeak;

    char body[1024];
    snprintf(body, sizeof(body),
        "{\"peakKwh\":%.3f,\"offPeakKwh\":%.3f,\"todayPence\":%.1f,"
        "\"rateNowPence\":%.1f,\"powerW\":%.0f,\"costPerHourPence\":%.1f,"
        "\"peakRate\":%.1f,\"offPeakRate\":%.1f,\"bucket\":\"%s\","
        "\"heatingKwh\":%.3f,\"dhwKwh\":%.3f,\"defrostKwh\":%.3f,\"standbyKwh\":%.3f,"
        "\"heatingPeakKwh\":%.3f,\"heatingOffPeakKwh\":%.3f,"
        "\"dhwPeakKwh\":%.3f,\"dhwOffPeakKwh\":%.3f,"
        "\"defrostPeakKwh\":%.3f,\"defrostOffPeakKwh\":%.3f,"
        "\"standbyPeakKwh\":%.3f,\"standbyOffPeakKwh\":%.3f}",
        cs.peakKwh, cs.offPeakKwh, cs.todayPence,
        cs.rateNowPence, powerW, costPerHourNow,
        cfgPtr->tariffPeakPence, cfgPtr->tariffOffPeakPence,
        cs.bucket,
        heatingKwh, dhwKwh, defrostKwh, standbyKwh,
        cs.heatingPeak, cs.heatingOffPeak,
        cs.dhwPeak,     cs.dhwOffPeak,
        cs.defrostPeak, cs.defrostOffPeak,
        cs.standbyPeak, cs.standbyOffPeak);
    server.send(200, "application/json", body);
}

// ─── Daily-energy history ─────────────────────────────────────────────────
// Once per minute (after NTP), read the lifetime electric + thermal
// counters off the bus. On local-time day rollover, compute the day's
// delta vs the stored baseline, ring-push it, and persist. Survives
// reboots because the baseline + history live in NVS.

// ─── Heating schedule ─────────────────────────────────────────────────────
// Block-based weekly schedule for the room target. Tick runs once per
// minute; finds the first enabled block that matches today+now, and
// writes target_temp ONLY when it changes (so we don't hammer the bus).
// When no block matches, falls back to heatScheduleDefaultC.
//
// Coexists cleanly with manual slider nudges — the next-block transition
// re-asserts the schedule's intent. Away mode subtracts setback on top
// (handled later by tick precedence; Boost still wins for its window).

static HeatSchedule heatSched;
static bool         heatSchedLoaded   = false;
static float        heatSchedLastWritten = NAN;   // last room target we wrote
static uint32_t     heatSchedLastTickMs  = 0;

static bool heatSchedBlockMatches(const HeatScheduleBlock &b, uint8_t dayMonFirst, int minuteOfDay) {
    if (!b.enabled) return false;
    if (!((b.daysMask >> dayMonFirst) & 1)) return false;
    int startM = b.startHour * 60 + b.startMin;
    int endM   = b.endHour   * 60 + b.endMin;
    if (endM == 0) endM = 24 * 60;   // an end of 00:00 means "midnight" (24:00)
    if (startM == endM) return false;
    if (startM <= endM) {
        return minuteOfDay >= startM && minuteOfDay < endM;
    }
    // Wraps midnight (e.g. 22:00–06:00).
    return minuteOfDay >= startM || minuteOfDay < endM;
}

// Compute the target the schedule wants right now. Returns NaN if the
// schedule is disabled (caller should leave target alone).
static float heatScheduleCurrentTarget() {
    if (!heatSched.heatScheduleEnabled) return NAN;
    time_t epoch = time(nullptr);
    if (epoch < 24 * 3600) return NAN;
    struct tm tmv; localtime_r(&epoch, &tmv);
    // tm_wday: 0=Sun..6=Sat. Convert to Mon-first (0=Mon..6=Sun).
    uint8_t dayMonFirst = (tmv.tm_wday + 6) % 7;
    int minuteOfDay = tmv.tm_hour * 60 + tmv.tm_min;
    for (int i = 0; i < HEAT_SCHEDULE_BLOCKS; i++) {
        if (heatSchedBlockMatches(heatSched.blocks[i], dayMonFirst, minuteOfDay)) {
            return heatSched.blocks[i].targetC;
        }
    }
    return heatSched.heatScheduleDefaultC;
}

static void heatScheduleTick() {
    if (!heatSchedLoaded) {
        loadHeatSchedule(heatSched);
        heatSchedLoaded = true;
    }
    if (!heatSched.heatScheduleEnabled) return;
    if (!haPtr || !getWritesEnabled()) return;

    uint32_t now = millis();
    if (now - heatSchedLastTickMs < 60000) return;
    heatSchedLastTickMs = now;

    float want = heatScheduleCurrentTarget();
    if (std::isnan(want)) return;
    // Quantise to the bus's 0.5 °C grid so we don't spam writes for a
    // 0.001 °C jitter.
    want = roundf(want * 2.0f) / 2.0f;

    // Only write if the value actually changed since our last write.
    if (!std::isnan(heatSchedLastWritten) &&
        std::abs(heatSchedLastWritten - want) < 0.1f) return;

    if (writeHeatingTargetC(want)) {
        heatSchedLastWritten = want;
        EVT_I("schedule · wrote heating target %.1f °C", want);
    }
}

static void handleApiScheduleHeatingGet() {
    if (!requireAuth()) return;
    if (!heatSchedLoaded) { loadHeatSchedule(heatSched); heatSchedLoaded = true; }
    String body = "{\"enabled\":";
    body += heatSched.heatScheduleEnabled ? "true" : "false";
    body += ",\"defaultC\":";
    body += String(heatSched.heatScheduleDefaultC, 1);
    body += ",\"blocks\":[";
    for (int i = 0; i < HEAT_SCHEDULE_BLOCKS; i++) {
        const auto &b = heatSched.blocks[i];
        if (i) body += ",";
        body += "{\"daysMask\":";  body += String(b.daysMask);
        body += ",\"startHour\":"; body += String(b.startHour);
        body += ",\"startMin\":";  body += String(b.startMin);
        body += ",\"endHour\":";   body += String(b.endHour);
        body += ",\"endMin\":";    body += String(b.endMin);
        body += ",\"targetC\":";   body += String(b.targetC, 1);
        body += ",\"enabled\":";   body += (b.enabled ? "true" : "false");
        body += "}";
    }
    body += "]}";
    server.send(200, "application/json", body);
}

// POST /api/schedule/heating
// Accepts form fields enabled=0|1, defaultC=N, and per-block fields:
//   b0DaysMask, b0StartHour, b0StartMin, b0EndHour, b0EndMin, b0TargetC,
//   b0Enabled  (and similarly b1…b11).
// Missing fields are left untouched (so partial saves are safe).
static void handleApiScheduleHeatingPost() {
    if (!requireAuth()) return;
    if (!heatSchedLoaded) { loadHeatSchedule(heatSched); heatSchedLoaded = true; }
    if (server.hasArg("enabled")) {
        heatSched.heatScheduleEnabled = (server.arg("enabled") == "1");
    }
    if (server.hasArg("defaultC")) {
        float v = server.arg("defaultC").toFloat();
        if (v >= 5.0f && v <= 32.0f) heatSched.heatScheduleDefaultC = v;
    }
    auto readU8 = [](const char *n, uint8_t lo, uint8_t hi, uint8_t &dst) {
        if (!server.hasArg(n)) return;
        int v = server.arg(n).toInt();
        if (v >= lo && v <= hi) dst = (uint8_t)v;
    };
    auto readF = [](const char *n, float lo, float hi, float &dst) {
        if (!server.hasArg(n)) return;
        float v = server.arg(n).toFloat();
        if (v >= lo && v <= hi) dst = v;
    };
    for (int i = 0; i < HEAT_SCHEDULE_BLOCKS; i++) {
        auto &b = heatSched.blocks[i];
        char k[24];
        snprintf(k, sizeof(k), "b%dDaysMask",  i); readU8(k, 0,  0x7F, b.daysMask);
        snprintf(k, sizeof(k), "b%dStartHour", i); readU8(k, 0,  23,   b.startHour);
        snprintf(k, sizeof(k), "b%dStartMin",  i); readU8(k, 0,  59,   b.startMin);
        snprintf(k, sizeof(k), "b%dEndHour",   i); readU8(k, 0,  23,   b.endHour);
        snprintf(k, sizeof(k), "b%dEndMin",    i); readU8(k, 0,  59,   b.endMin);
        snprintf(k, sizeof(k), "b%dTargetC",   i); readF (k, 14.0f, 32.0f, b.targetC);
        snprintf(k, sizeof(k), "b%dEnabled",   i);
        if (server.hasArg(k)) b.enabled = (server.arg(k) == "1");
    }
    saveHeatSchedule(heatSched);
    // Force a write next tick by clearing the cached "last written".
    heatSchedLastWritten = NAN;
    heatSchedLastTickMs  = 0;
    server.send(200, "application/json", "{\"ok\":true}");
}

static DailyEnergyHistory dailyHist;
static bool dailyHistLoaded = false;

// Exposed to routes/ modules via web_helpers.h so cross-day
// summarisers (energy_monthly, future annual/YTD) share the same
// ring the daily tick keeps fresh.
const DailyEnergyHistory &getDailyEnergyHistory() {
    if (!dailyHistLoaded) {
        loadDailyEnergyHistory(dailyHist);
        dailyHistLoaded = true;
    }
    return dailyHist;
}

static void dailyEnergyTick() {
    if (!haPtr) return;
    if (!dailyHistLoaded) {
        loadDailyEnergyHistory(dailyHist);
        dailyHistLoaded = true;
    }

    static uint32_t lastTickMs = 0;
    uint32_t now = millis();
    if (now - lastTickMs < 60000) return;
    lastTickMs = now;

    time_t epoch = time(nullptr);
    if (epoch < 24 * 3600) return;     // NTP pending
    struct tm tmv; localtime_r(&epoch, &tmv);
    uint16_t curYday = (uint16_t)tmv.tm_yday;
    uint16_t curYear = (uint16_t)(tmv.tm_year + 1900);

    // Read current lifetime counters + compressor state + outdoor temp
    // from the freshest indoor + outdoor address we've seen.
    float elec = NAN, thermal = NAN, outdoorTemp = NAN;
    bool compOn = false;
    bool sawComp = false;
    for (const auto &addr : haPtr->addresses()) {
        const LiveDeviceState *s = liveStateGet(addr);
        if (!s) continue;
        auto t = esphome::samsung_ac::get_address_type(addr);
        if (t == esphome::samsung_ac::AddressType::Outdoor) {
            if (!std::isnan(s->energyKwh)) elec = s->energyKwh;
            if (!std::isnan(s->outdoorTemp)) outdoorTemp = s->outdoorTemp;
            if (s->compOnSet) { compOn = s->compOn; sawComp = true; }
        }
        if (t == esphome::samsung_ac::AddressType::Indoor && !std::isnan(s->energyGeneratedKwh))
            thermal = s->energyGeneratedKwh;
    }
    if (std::isnan(elec)) return;       // wait for outdoor counter

    // Edge-detect compressor rising edges → today's cycle count.
    if (sawComp) {
        if (compOn && !dailyHist.prevCompOn) {
            if (dailyHist.todayCycles < 0xFFFF) dailyHist.todayCycles++;
        }
        dailyHist.prevCompOn = compOn;
    }
    // Outdoor temp running mean (×10 fixed-point for compact storage).
    if (!std::isnan(outdoorTemp) && outdoorTemp > -50 && outdoorTemp < 60) {
        dailyHist.outdoorSumX10 += (uint32_t)((outdoorTemp + 50.0f) * 10.0f);  // bias by +50 to stay positive
        dailyHist.outdoorSamples++;
    }

    // First ever observation: prime the baseline, don't push anything yet.
    if (dailyHist.lastYday == 0xFFFF) {
        dailyHist.baselineElec    = elec;
        dailyHist.baselineThermal = std::isnan(thermal) ? 0.0f : thermal;
        dailyHist.lastYday = curYday;
        dailyHist.lastYear = curYear;
        saveDailyEnergyHistory(dailyHist);
        return;
    }

    // Same day — nothing to do.
    if (curYday == dailyHist.lastYday && curYear == dailyHist.lastYear) return;

    // Rollover: compute deltas, ring-push, reset baseline.
    float dE = elec - dailyHist.baselineElec;
    float dT = (std::isnan(thermal) || std::isnan(dailyHist.baselineThermal))
                 ? 0.0f : (thermal - dailyHist.baselineThermal);
    if (dE < 0) dE = 0;     // unlikely, but counter resets shouldn't make negatives
    if (dT < 0) dT = 0;
    auto &slot = dailyHist.days[dailyHist.head];
    slot.yday = dailyHist.lastYday;
    slot.year = dailyHist.lastYear;
    slot.kwhElec = dE;
    slot.kwhThermal = dT;
    slot.cycleCount = dailyHist.todayCycles;
    if (dailyHist.outdoorSamples > 0) {
        // Decode the +50 bias back to °C, then ×10 to int16 for storage.
        float avg = (float)dailyHist.outdoorSumX10 / (float)dailyHist.outdoorSamples / 10.0f - 50.0f;
        slot.outdoorAvgC10 = (int16_t)(avg * 10.0f);
    } else {
        slot.outdoorAvgC10 = INT16_MIN;
    }
    dailyHist.head = (dailyHist.head + 1) % DAILY_ENERGY_DAYS;
    dailyHist.baselineElec = elec;
    dailyHist.baselineThermal = std::isnan(thermal) ? 0.0f : thermal;
    dailyHist.lastYday = curYday;
    dailyHist.lastYear = curYear;
    dailyHist.todayCycles = 0;
    dailyHist.outdoorSumX10 = 0;
    dailyHist.outdoorSamples = 0;
    saveDailyEnergyHistory(dailyHist);
    EVT_I("daily energy · pushed %.1f kWh elec / %.1f kWh thermal / %u cycles",
          dE, dT, slot.cycleCount);
}

// GET /api/events/persisted — returns the persistent WARN/ERROR ring
// from event_log. Surfaced as "Recent faults" on the engineer view.
static void handleApiEventsPersisted() {
    if (!requireAuth()) return;
    String body = "{\"events\":[";
    size_t n = persistedEventCount();
    uint32_t bootEpoch = (time(nullptr) > 24*3600) ? (time(nullptr) - (millis()/1000)) : 0;
    for (size_t i = 0; i < n; i++) {
        const EvtEntry *e = persistedEventAt(i);
        if (!e) continue;
        if (i) body += ",";
        body += "{\"tsMs\":";  body += String(e->tsMs);
        body += ",\"epoch\":"; body += String(bootEpoch + e->tsMs/1000);
        body += ",\"level\":"; body += String((unsigned)e->level);
        body += ",\"msg\":\"";
        for (const char *c = e->msg; *c; c++) {
            if (*c == '"') body += "\\\"";
            else if (*c == '\\') body += "\\\\";
            else if (*c == '\n') body += " ";
            else if ((unsigned char)*c < 32) body += " ";
            else body += *c;
        }
        body += "\"}";
    }
    body += "]}";
    server.send(200, "application/json", body);
}

static void handleApiEnergyDaily() {
    if (!requireAuth()) return;
    if (!dailyHistLoaded) {
        loadDailyEnergyHistory(dailyHist);
        dailyHistLoaded = true;
    }
    String body = "{\"days\":[";
    // Emit oldest → newest so the client can render left-to-right.
    bool first = true;
    for (int i = 0; i < DAILY_ENERGY_DAYS; i++) {
        int idx = (dailyHist.head + i) % DAILY_ENERGY_DAYS;
        const auto &d = dailyHist.days[idx];
        if (d.yday == 0xFFFF) continue;
        if (!first) body += ",";
        first = false;
        body += "{\"yday\":";    body += String(d.yday);
        body += ",\"year\":";   body += String(d.year);
        body += ",\"kwhElec\":";   body += String(d.kwhElec, 2);
        body += ",\"kwhThermal\":";body += String(d.kwhThermal, 2);
        body += ",\"cycles\":";
        if (d.cycleCount == 0xFFFF) body += "null";
        else body += String(d.cycleCount);
        body += ",\"outdoorAvg\":";
        if (d.outdoorAvgC10 == INT16_MIN) body += "null";
        else body += String((float)d.outdoorAvgC10 / 10.0f, 1);
        body += "}";
    }
    body += "]";
    // Today's running totals from lifetime - baseline.
    float liveElec = NAN, liveThermal = NAN;
    if (haPtr) for (const auto &addr : haPtr->addresses()) {
        const LiveDeviceState *s = liveStateGet(addr);
        if (!s) continue;
        auto t = esphome::samsung_ac::get_address_type(addr);
        if (t == esphome::samsung_ac::AddressType::Outdoor && !std::isnan(s->energyKwh))
            liveElec = s->energyKwh;
        if (t == esphome::samsung_ac::AddressType::Indoor && !std::isnan(s->energyGeneratedKwh))
            liveThermal = s->energyGeneratedKwh;
    }
    body += ",\"todayElec\":";
    if (!std::isnan(liveElec) && !std::isnan(dailyHist.baselineElec))
        body += String(std::max(0.0f, liveElec - dailyHist.baselineElec), 2);
    else body += "null";
    body += ",\"todayThermal\":";
    if (!std::isnan(liveThermal) && !std::isnan(dailyHist.baselineThermal))
        body += String(std::max(0.0f, liveThermal - dailyHist.baselineThermal), 2);
    else body += "null";
    body += "}";
    server.send(200, "application/json", body);
}

// Publish compressor cycles/hour to MQTT once a minute. The counter
// updates on every 0→1 edge in ha_bridge, but we don't want to spam
// MQTT on every start — once a minute matches the granularity of the
// metric (it's a rolling-1h count). Picks the first outdoor address
// from the bridge; in a single-condenser system that's the one.
static void compressorCyclesTick() {
    static uint32_t lastPub = 0;
    uint32_t now = millis();
    if (now - lastPub < 60000UL) return;
    lastPub = now;
    if (!haPtr) return;
    int cycles = compressorCyclesLastHour();
    for (const auto &a : haPtr->addresses()) {
        if (esphome::samsung_ac::get_address_type(a) ==
            esphome::samsung_ac::AddressType::Outdoor) {
            haPtr->publishField(a, "cycles_per_hour", String(cycles));
            break;
        }
    }
}

void loopWebServer() {
    // Inner phase markers — without these the heapWatch dip attribution
    // for loopWebServer is just "loopWebServer", which is a 14-call
    // umbrella. Adding child scopes lets the next TWDT trace pin down
    // which sub-tick chewed the heap. RAII overhead ~3 ns each.
    { heapWatch::Phase _p("ws::handleClient");   server.handleClient(); }
    { heapWatch::Phase _p("ws::wifiRoamTick");   wifiRoamTick(); }
    { heapWatch::Phase _p("ws::wifiLiveness");   wifiLivenessTick(); }
    if (safeMode::active()) return;
    { heapWatch::Phase _p("ws::fsvPoller");      fsvPollerTick(); }
    { heapWatch::Phase _p("ws::dhwSched");       dhw_scheduler::tick();
                                                  dhw_scheduler::publish(); }
    { heapWatch::Phase _p("ws::loadComp");       load_comp::tick(); }
    { heapWatch::Phase _p("ws::energyCost");     energy_cost::tick(); }
    { heapWatch::Phase _p("ws::dailyEnergy");    dailyEnergyTick(); }
    { heapWatch::Phase _p("ws::boostExpiry");    boostExpiryTick(); }
    { heapWatch::Phase _p("ws::heatSched");      heatScheduleTick(); }
    { heapWatch::Phase _p("ws::weather");        weatherTick(); }
    { heapWatch::Phase _p("ws::compCycles");     compressorCyclesTick(); }
    { heapWatch::Phase _p("ws::heatLoss");       heatLossTick(); }
#if HEATSYNC_OTA_ENABLED
    { heapWatch::Phase _p("ws::updater");        updaterTick(); }
#endif
    { heapWatch::Phase _p("ws::carbon");         carbonTick(); }
}
