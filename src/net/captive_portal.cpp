#include "src/net/captive_portal.h"
#include "config.h"
#include "src/bus/bus.h"
#include "src/hw/status_led.h"
#include "src/hw/button.h"
#include "src/web/ui_styles.h"
#include "src/build/web_assets_gz.h"
#include <WiFi.h>
#include <WebServer.h>
#include <DNSServer.h>

// 2026-06-17: pick up HEATSYNC_WIFI_SSID / HEATSYNC_WIFI_PASSWORD if a
// local-dev build baked them via scripts/gen-wifi-secret.sh. Used by
// the background auto-retry loop in run() so the device can rejoin
// home WiFi without manual portal interaction when the AP's "naughty
// list" / mesh-degraded state clears on its own.
#if __has_include("src/build/wifi_secret.h")
  #include "src/build/wifi_secret.h"
#endif

// Shared dashboard HTML, served at /demo on the captive portal so users can
// preview the UI before committing to WiFi setup.
extern const char DASHBOARD_HTML[] PROGMEM;

namespace captive_portal {

namespace {

WebServer  portal(80);
DNSServer  dns;
HaBridge  *brPtr = nullptr;
bool       active = false;

// Connection state machine for the JS side to poll
enum WifiPhase : uint8_t {
    PHASE_IDLE = 0,    // No connect in flight
    PHASE_CONNECTING,
    PHASE_CONNECTED,
    PHASE_FAILED,
};
WifiPhase phase = PHASE_IDLE;
String    phaseError;
uint32_t  phaseStartMs = 0;
uint32_t  connectedAtMs = 0;

// True while a CONNECTING attempt was started by the auto-retry loop
// (not by a user save). Used so a failed auto-retry resets phase back
// to IDLE (eligible to retry next interval) instead of FAILED (which
// only the user UI can clear). Without this, the portal was a one-way
// trap after the first auto-retry failure — see incident 2026-06-19.
bool      s_autoRetryInFlight = false;
uint32_t  s_autoRetryAttempts = 0;

// Async scan results — 0 = idle/done, -1 = scanning, >0 = count
int scanCount() { return WiFi.scanComplete(); }

// ─── Captive portal HTML ──────────────────────────────────────────────────

const char PORTAL_HTML[] PROGMEM =
    UI_HEAD("Set up HeatSync")
    R"H(<body><div class='app'>
)H"
    UI_BRAND_META("192.168.4.1")
    R"H(
<h1 class='hero'>Let's get you set up.</h1>
<p class='hero-sub'>Two quick steps — confirm the bus is wired, then choose your WiFi. Takes about a minute.</p>

<div class='card' id='busCard'>
 <div class='card-title'>
  <span>Heat-pump bus</span>
  <span class='status'><span class='dot idle' id='busDot'></span><span id='busLabel'>listening…</span></span>
 </div>
 <div class='stat'><span class='num pulsing' id='pps'>0.0</span><span class='unit'>packets / sec</span></div>
 <div class='row'><span class='label'>Devices found</span><span class='value' id='ac'>—</span></div>
 <div class='chips' id='addrs'></div>
 <div class='callout muted' id='busHint' hidden>Nothing on the bus yet. Wire F1 and F2 to the indoor unit's terminal block — polarity doesn't matter on most Samsung units.</div>
 <div class='callout bad' id='rmcWarn' hidden>A wired remote was detected. That's fine for now — heads up for later when room-temperature injection is enabled.</div>
</div>

<div class='card'>
 <div class='card-title'><span>WiFi network</span>
  <button id='scan' class='btn ghost' style='padding:.35rem .7rem;font-size:.78rem' type='button'>Rescan</button>
 </div>
 <div class='scan-list' id='ssidList'></div>
 <p id='scanEmpty' style='color:var(--text-3);font-size:.85rem;margin:.5rem 0 0' hidden>Scanning…</p>
 <label>Or type your network name</label>
 <input id='ssid' placeholder='Network name (SSID)'>
 <label>Password</label>
 <input id='pw' type='password' placeholder='Leave empty for open networks' autocomplete='off'>
 <div class='btn-row'>
  <button id='connect' class='btn primary' type='button' disabled>Connect</button>
 </div>
 <div class='callout' id='connStatus' hidden></div>
</div>

<div style='display:flex;align-items:center;gap:.5rem;margin:1.6rem 0 .25rem;color:var(--text-3);font-size:.78rem'>
 <span style='flex:1;height:1px;background:var(--border)'></span>
 <span style='letter-spacing:.05em'>OR</span>
 <span style='flex:1;height:1px;background:var(--border)'></span>
</div>
<a href='/demo?demo=1' class='btn ghost' style='display:flex;width:100%;text-decoration:none;justify-content:center'>
 <span style='display:flex;align-items:center;gap:.5rem'>
  <svg class='ico'><use href='/icons.svg#sparkles'/></svg> See what HeatSync looks like
 </span>
</a>
<p style='color:var(--text-3);font-size:.75rem;text-align:center;margin:.45rem 0 .25rem'>
 Preview the dashboard with synthetic data — no setup required.
</p>

</div>
<script>
const $=id=>document.getElementById(id);
const rssiBars=(rssi)=>{
 const lvl=rssi>=-55?4:rssi>=-67?3:rssi>=-80?2:1;
 let h='<span class="bars">';
 for(let i=1;i<=4;i++) h+=`<span class="${i<=lvl?'on':''}"></span>`;
 return h+'</span>';
};

async function pollBus(){
 try{
  const j=await (await fetch('/api/bus-health')).json();
  $('pps').textContent=j.pps.toFixed(1);
  const ok=j.ok>0;
  const dot=$('busDot'), lbl=$('busLabel');
  $('pps').classList.toggle('pulsing', !ok);
  if(ok){ dot.className='dot ok'; lbl.textContent='healthy'; }
  else if(j.addresses.length){ dot.className='dot warn'; lbl.textContent='waiting for packets'; }
  else{ dot.className='dot idle'; lbl.textContent='listening…'; }
  $('ac').textContent=j.addresses.length||'—';
  $('addrs').innerHTML=j.addresses.map(a=>{
   const c=a.startsWith('50.')?'chip warn':'chip';
   return `<span class="${c}">${a}</span>`;
  }).join('');
  $('busHint').hidden=(ok||j.addresses.length>0);
  $('rmcWarn').hidden=!j.addresses.some(a=>a.startsWith('50.'));
 }catch(e){}
 setTimeout(pollBus, 1500);
}
pollBus();

let scanning=false;
async function doScan(){
 if(scanning) return;
 scanning=true;
 $('scan').disabled=true;
 $('scan').textContent='Scanning…';
 $('ssidList').innerHTML='';
 $('scanEmpty').hidden=false;
 $('scanEmpty').textContent='Scanning…';
 try{
  // Synchronous on the server — request will take ~2 s, then return
  // the full result list. No polling needed.
  const ctl=new AbortController();
  const timer=setTimeout(()=>ctl.abort(), 15000);
  const resp=await fetch('/api/scan',{method:'POST',signal:ctl.signal});
  clearTimeout(timer);
  const r=await resp.json();
  scanning=false;
  $('scan').disabled=false;
  $('scan').textContent='Rescan';
  if(r.error==='scan_failed' || !r.networks || r.networks.length===0){
   $('scanEmpty').hidden=false;
   $('scanEmpty').textContent=r.error
     ? `Scan failed (${r.error}). Type your SSID below.`
     : 'No networks visible. Type your SSID below.';
   return;
  }
  $('scanEmpty').hidden=true;
  $('ssidList').innerHTML=r.networks.sort((a,b)=>b.rssi-a.rssi).map(n=>
   `<button class="scan-item" data-s="${n.ssid}" type="button">
     <span class="ssid-name">${n.ssid||'(hidden)'}</span>
     <span class="meta">${n.secure?'<svg class=\'ico\' style=\'margin-right:.25em;color:var(--text-3)\'><use href=\'/icons.svg#lock\'/></svg>':''}${rssiBars(n.rssi)}</span>
    </button>`).join('');
  document.querySelectorAll('.scan-item').forEach(el=>el.addEventListener('click',()=>{
   document.querySelectorAll('.scan-item').forEach(x=>x.classList.remove('sel'));
   el.classList.add('sel');
   $('ssid').value=el.dataset.s;
   refresh();
   $('pw').focus();
  }));
 }catch(e){
  scanning=false;
  $('scan').disabled=false;
  $('scan').textContent='Rescan';
  $('scanEmpty').hidden=false;
  $('scanEmpty').textContent='Scan timed out — type your network name below.';
 }
}
$('scan').addEventListener('click', doScan);
doScan();

const refresh=()=>{ $('connect').disabled=$('ssid').value.trim().length===0; };
$('ssid').addEventListener('input', refresh);

async function connect(){
 $('connect').disabled=true;
 $('connect').textContent='Connecting…';
 const cs=$('connStatus'); cs.hidden=false; cs.className='callout';
 cs.textContent='Connecting to your WiFi…';
 const fd=new FormData();
 fd.append('ssid', $('ssid').value); fd.append('pass', $('pw').value);
 await fetch('/api/save',{method:'POST',body:fd});
 const poll=async()=>{
  try{
   const r=await (await fetch('/api/wifi-status')).json();
   if(r.phase==='connected'){
    cs.className='callout ok';
    cs.innerHTML=`<strong>Connected.</strong> Switch your phone back to your home WiFi, then open <a href='http://heatsync.local'>heatsync.local</a>`;
    $('connect').textContent='Done';
    return;
   }
   if(r.phase==='failed'){
    cs.className='callout bad';
    cs.textContent='Could not connect: '+(r.error||'unknown')+'. Check the password and try again.';
    $('connect').disabled=false;
    $('connect').textContent='Try again';
    return;
   }
   cs.textContent='Connecting… '+Math.round(r.elapsedMs/1000)+'s';
   setTimeout(poll, 1200);
  }catch(e){ setTimeout(poll, 1500); }
 };
 poll();
}
$('connect').addEventListener('click', connect);
</script></body></html>)H";

// ─── Endpoint handlers ────────────────────────────────────────────────────

void sendPortal() {
    portal.sendHeader("Cache-Control", "no-store");
    portal.sendHeader("Content-Encoding", "gzip");
    portal.send_P(200, "text/html",
                  reinterpret_cast<PGM_P>(PORTAL_HTML_GZ), PORTAL_HTML_GZ_LEN);
}

// Build the networks JSON from whatever the current scan cache holds.
// Pulls out to a helper so POST and GET can both serve a list.
static String buildScanResponseBody(int n) {
    String body; body.reserve(1024);
    body = "{\"scanning\":false,\"networks\":[";
    for (int i = 0; i < n; i++) {
        if (i) body += ',';
        body += "{\"ssid\":\"";
        String s = WiFi.SSID(i);
        s.replace("\\", "\\\\");
        s.replace("\"", "\\\"");
        body += s;
        body += "\",\"rssi\":";
        body += String(WiFi.RSSI(i));
        body += ",\"secure\":";
        body += (WiFi.encryptionType(i) == WIFI_AUTH_OPEN ? "false" : "true");
        body += "}";
    }
    body += "]}";
    return body;
}

// Synchronous scan. Blocks the HTTP handler for ~2 s but returns the
// list in one response — no polling needed. The async-then-poll
// pattern was unreliable in AP_STA mode (the AP's beacon scheduling
// competes with the scan's channel-hopping, and the chip can leave
// the scan thread in a "running but never completes" state).
//
// Tradeoff: response takes ~2 s. Acceptable for a one-shot user
// action with clear UI feedback ("Scanning…").
void handleScanPost() {
    Serial.printf("[portal] /api/scan: mode=%d STA=%d softAPIP=%s\n",
                  (int)WiFi.getMode(), (int)WiFi.status(),
                  WiFi.softAPIP().toString().c_str());
    // Belt-and-braces: if any previous scan is still in the cache or
    // running, clear it first.
    WiFi.scanDelete();

    // max_ms_per_chan = 120: ~1.5 s for 13 channels. Default 300 ms
    // gives ~4 s — too slow for a UI button. 120 is enough to catch
    // beacons at expected ~100 ms intervals.
    int n = WiFi.scanNetworks(/*async*/false, /*show_hidden*/false,
                              /*passive*/false, /*max_ms_per_chan*/120);
    if (n < 0) {
        // Decode the common error codes so logs are useful.
        const char *err =
            n == WIFI_SCAN_RUNNING  ? "running"   :
            n == WIFI_SCAN_FAILED   ? "failed"    : "unknown";
        Serial.printf("[portal] scan returned %d (%s)\n", n, err);
        char buf[80];
        snprintf(buf, sizeof(buf),
            "{\"scanning\":false,\"networks\":[],\"error\":\"scan_%s_%d\"}",
            err, n);
        portal.send(200, "application/json", buf);
        return;
    }
    Serial.printf("[portal] scan found %d networks\n", n);
    String body = buildScanResponseBody(n);
    portal.send(200, "application/json", body);
    WiFi.scanDelete();
}

// GET kept for compatibility — if a stale poll comes in, return
// empty-but-not-scanning so the JS finishes its loop cleanly.
void handleScanGet() {
    portal.send(200, "application/json", "{\"scanning\":false,\"networks\":[]}");
}

void handleSavePost() {
    String ssid = portal.arg("ssid");
    String pass = portal.arg("pass");
    if (ssid.length() == 0) {
        portal.send(400, "application/json", "{\"ok\":false,\"error\":\"empty ssid\"}");
        return;
    }
    phase = PHASE_CONNECTING;
    phaseError = "";
    phaseStartMs = millis();
    s_autoRetryInFlight = false;   // user-driven, not auto
    Serial.printf("[portal] connecting to %s\n", ssid.c_str());
    WiFi.persistent(true);
    WiFi.mode(WIFI_AP_STA);
    WiFi.begin(ssid.c_str(), pass.c_str());
    portal.send(200, "application/json", "{\"ok\":true}");
}

void handleWifiStatus() {
    const char *p =
        phase == PHASE_CONNECTED  ? "connected" :
        phase == PHASE_CONNECTING ? "connecting" :
        phase == PHASE_FAILED     ? "failed" : "idle";
    String ip = WiFi.localIP().toString();
    uint32_t elapsed = phaseStartMs ? (millis() - phaseStartMs) : 0;
    char buf[160];
    snprintf(buf, sizeof(buf),
        "{\"phase\":\"%s\",\"ip\":\"%s\",\"elapsedMs\":%lu,\"error\":\"%s\"}",
        p, ip.c_str(), (unsigned long)elapsed, phaseError.c_str());
    portal.send(200, "application/json", buf);
}

void handleBusHealth() {
    const BusStats &bs = getBusStats();
    String body = "{\"pps\":";
    body += String(bs.packetsPerSec, 1);
    body += ",\"ok\":"; body += String((unsigned)bs.packetsOk);
    body += ",\"addresses\":[";
    if (brPtr) {
        bool first = true;
        for (const auto &a : brPtr->addresses()) {
            if (!first) body += ',';
            body += '"'; body += a.c_str(); body += '"';
            first = false;
        }
    }
    body += "]}";
    portal.send(200, "application/json", body);
}

void handleCatchAll() {
    // Redirect every other path to the portal page so OS captive-portal
    // probes (Apple, Android, Windows) all surface the "Sign in" notification.
    portal.sendHeader("Location", "http://192.168.4.1/");
    portal.send(302, "text/plain", "");
}

// Static assets are gzip -9 compressed (see scripts/gzip-assets.py).
void handleStyle() {
    portal.sendHeader("Cache-Control", "public, max-age=300");
    portal.sendHeader("Content-Encoding", "gzip");
    portal.send_P(200, "text/css",
                  reinterpret_cast<PGM_P>(UI_BASE_CSS_GZ), UI_BASE_CSS_GZ_LEN);
}

void handleIconsSvg() {
    portal.sendHeader("Cache-Control", "public, max-age=86400");
    portal.sendHeader("Content-Encoding", "gzip");
    portal.send_P(200, "image/svg+xml",
                  reinterpret_cast<PGM_P>(ICON_SPRITE_SVG_GZ), ICON_SPRITE_SVG_GZ_LEN);
}

void handleDemoJs() {
    portal.sendHeader("Cache-Control", "public, max-age=300");
    portal.sendHeader("Content-Encoding", "gzip");
    portal.send_P(200, "application/javascript",
                  reinterpret_cast<PGM_P>(UI_DEMO_JS_GZ), UI_DEMO_JS_GZ_LEN);
}

// Captive-portal /demo route — preview of the dashboard with synthetic data.
// We always force `?demo=1` because the real-data API endpoints don't exist
// on this server, so without the demo shim the page would just hang.
void handleDemo() {
    if (portal.arg("demo") != "1") {
        portal.sendHeader("Location", "/demo?demo=1");
        portal.send(302, "text/plain", "");
        return;
    }
    portal.sendHeader("Content-Encoding", "gzip");
    portal.send_P(200, "text/html",
                  reinterpret_cast<PGM_P>(DASHBOARD_HTML_GZ), DASHBOARD_HTML_GZ_LEN);
}

} // anonymous namespace

bool isActive() { return active; }

void run(HaBridge &haBridge) {
    brPtr = &haBridge;
    active = true;
    phase = PHASE_IDLE;

    WiFi.persistent(true);
    // Clean WiFi state before entering captive portal.
    //
    // If we arrived here from a failed tryAutoConnect(), the STA is
    // still in a half-associated state (CONNECTING / DISCONNECTED).
    // Switching straight to AP_STA leaves that residue, and the very
    // first WiFi.scanNetworks() call returns ESP_ERR_WIFI_CONN or
    // ESP_ERR_WIFI_STATE instantly. A full WIFI_OFF transition is
    // the only way to clear it cleanly without erasing saved creds.
    //
    // We also explicitly stop any in-flight scan and pump 200 ms of
    // delay so the IDF event loop processes the state change before
    // we ask softAP to come up.
    Serial.println(F("[portal] resetting WiFi state for clean AP_STA"));
    WiFi.disconnect(false, false);   // STA disconnect, keep creds + radio
    WiFi.mode(WIFI_OFF);
    delay(200);
    WiFi.mode(WIFI_AP_STA);
    delay(200);
    WiFi.softAP(AP_NAME, AP_PASS);
    delay(200);                       // softAP needs to stabilise before scan
    IPAddress apIP = WiFi.softAPIP();
    Serial.printf("[portal] AP '%s' up at %s\n", AP_NAME, apIP.toString().c_str());
    setLedState(LED_WIFI_CONFIG);

    dns.setErrorReplyCode(DNSReplyCode::NoError);
    dns.start(53, "*", apIP);

    // Routes
    portal.on("/",                HTTP_GET,  sendPortal);
    portal.on("/style.css",       HTTP_GET,  handleStyle);
    portal.on("/demo.js",         HTTP_GET,  handleDemoJs);
    portal.on("/icons.svg",       HTTP_GET,  handleIconsSvg);
    portal.on("/demo",            HTTP_GET,  handleDemo);
    portal.on("/api/bus-health",  HTTP_GET,  handleBusHealth);
    portal.on("/api/scan",        HTTP_POST, handleScanPost);
    portal.on("/api/scan",        HTTP_GET,  handleScanGet);
    portal.on("/api/save",        HTTP_POST, handleSavePost);
    portal.on("/api/wifi-status", HTTP_GET,  handleWifiStatus);
    portal.onNotFound(handleCatchAll);
    portal.begin();

    // Main portal loop — exit when STA is connected AND we've held the AP
    // long enough for the user to read the "connected" success page.
    const uint32_t LINGER_AFTER_CONNECT_MS = 30000;

    // 2026-06-17: background auto-retry. Previously the captive portal
    // was a one-way trap — it only exited when the user manually saved
    // creds via the web form. Now: every 2 minutes, if we're idle
    // (no user-driven save in flight) AND the device has build-time
    // WiFi defaults baked in, silently try to associate using those
    // defaults. If the home AP's "naughty list" timeout expires or the
    // mesh's degraded state clears, the device rejoins on its own
    // without user intervention. AP_STA mode allows both the portal AP
    // to keep serving + STA to attempt association concurrently.
    // Aggressive at first (mesh naughty-list typically clears in 30-60 s),
    // then backs off so we're not hammering a genuinely down AP. Schedule
    // is computed per-attempt below; first retry fires 30 s after portal
    // entry.
    uint32_t lastAutoRetryMs = millis() - 90000;   // 30 s after AUTO_RETRY_INTERVAL_MS init
    uint32_t autoRetryIntervalMs = 60000;          // start: 60 s
    constexpr uint32_t AUTO_RETRY_INTERVAL_MAX_MS = 300000;   // ceiling: 5 min

    while (true) {
        dns.processNextRequest();
        portal.handleClient();

        // Keep core subsystems alive
        loopBus();
        updateButton();
        updateStatusLed();

#if defined(HEATSYNC_WIFI_SSID) && defined(HEATSYNC_WIFI_PASSWORD)
        // Failed auto-retries reset phase back to IDLE (see below) so
        // each interval can fire. User-driven failures stay sticky as
        // PHASE_FAILED so the UI can show the error.
        if (phase == PHASE_IDLE &&
            millis() - lastAutoRetryMs > autoRetryIntervalMs) {
            lastAutoRetryMs = millis();
            s_autoRetryAttempts++;
            // Check if STA happened to associate while we were doing
            // other portal work (rare but possible after a previous
            // retry — the IDF connect path is async).
            if (WiFi.status() == WL_CONNECTED) {
                phase = PHASE_CONNECTED;
                connectedAtMs = millis();
                s_autoRetryInFlight = false;
                Serial.printf("[portal] background auto-retry: already connected, IP %s\n",
                              WiFi.localIP().toString().c_str());
            } else {
                Serial.printf("[portal] background auto-retry #%u: trying build defaults...\n",
                              (unsigned)s_autoRetryAttempts);
                WiFi.persistent(true);
                WiFi.begin(HEATSYNC_WIFI_SSID, HEATSYNC_WIFI_PASSWORD);
                phase = PHASE_CONNECTING;
                phaseStartMs = millis();
                phaseError = "";
                s_autoRetryInFlight = true;
            }
        }
#endif

        // STA connection state machine
        if (phase == PHASE_CONNECTING) {
            wl_status_t s = WiFi.status();
            if (s == WL_CONNECTED) {
                phase = PHASE_CONNECTED;
                connectedAtMs = millis();
                s_autoRetryInFlight = false;
                Serial.printf("[portal] connected, IP %s\n", WiFi.localIP().toString().c_str());
            } else if (millis() - phaseStartMs > 20000) {
                const char *reason =
                    (s == WL_NO_SSID_AVAIL)  ? "ssid not found" :
                    (s == WL_CONNECT_FAILED) ? "wrong password or auth failed" :
                                               "timed out";
                Serial.printf("[portal] connect %s: %s\n",
                              s_autoRetryInFlight ? "auto-retry failed" : "failed",
                              reason);
                WiFi.disconnect();
                if (s_autoRetryInFlight) {
                    // Failed auto-retry → eligible again next interval.
                    // Back off the interval each time so we don't hammer.
                    phase = PHASE_IDLE;
                    phaseError = "";
                    s_autoRetryInFlight = false;
                    autoRetryIntervalMs += 30000;
                    if (autoRetryIntervalMs > AUTO_RETRY_INTERVAL_MAX_MS) {
                        autoRetryIntervalMs = AUTO_RETRY_INTERVAL_MAX_MS;
                    }
                } else {
                    // User-driven failure: sticky FAILED so UI shows error.
                    phase = PHASE_FAILED;
                    phaseError = reason;
                }
            }
        }

        if (phase == PHASE_CONNECTED &&
            millis() - connectedAtMs > LINGER_AFTER_CONNECT_MS) {
            break;
        }

        delay(5);
    }

    Serial.println(F("[portal] closing AP, switching to STA"));
    portal.stop();
    dns.stop();
    WiFi.softAPdisconnect(true);
    WiFi.mode(WIFI_STA);
    active = false;
    brPtr = nullptr;
}

} // namespace captive_portal
