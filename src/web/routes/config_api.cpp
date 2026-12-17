// /config/api — extracted from web_server.cpp as part of Phase C.1 (2026-05-29).

#include "src/web/routes/config_api.h"
#include "src/web/web_helpers.h"
#include "src/web/ui_styles.h"
#include "src/build/web_assets_gz.h"

namespace routes::config_api {

// ─── /config/api ──────────────────────────────────────────────────────
// Static reference page enumerating every HTTP route the device serves.
// Hand-maintained — keep in sync with the route table in setupWebServer()
// when adding endpoints. Lives under Settings → Engineer tools and
// Home Assistant → "Browse API reference" — used by anyone writing
// scripts / building integrations
// can see what's possible without grepping the firmware.
static const char CONFIG_API_HTML[] PROGMEM =
    UI_HEAD("API reference — HeatSync")
    R"H(<body><div class='app'>
)H"
    UI_BRAND_NAV
    R"H(
<p style='margin:.4rem 0 1rem'><a href='/config/home-assistant' style='color:var(--text-2);text-decoration:none;font-size:.88rem'>← Home Assistant</a></p>

<h1 class='hero'>API reference</h1>
<p class='hero-sub'>Every HTTP endpoint the device exposes. Authenticate with a Bearer token (generate one on the <a href='/config/home-assistant' style='color:var(--accent)'>Home Assistant</a> page).</p>

<style>
 .api-grp{margin-block:1.3rem .55rem;color:var(--text-3);font-size:.72rem;
   letter-spacing:.08em;text-transform:uppercase;padding-left:.25rem}
 .api-list{display:flex;flex-direction:column;background:var(--surface);
   border:1px solid var(--border);border-radius:var(--r);overflow:hidden}
 .api-row{padding:.7rem .95rem;border-bottom:1px solid var(--border)}
 .api-row:last-child{border-bottom:0}
 .api-head{display:flex;align-items:center;gap:.6rem;flex-wrap:wrap;font-family:var(--mono);font-size:.84rem}
 .api-m{display:inline-block;padding:.1rem .45rem;border-radius:.3rem;
   font-size:.7rem;font-weight:600;letter-spacing:.04em;font-family:var(--mono)}
 .api-m.get{background:rgba(34,211,238,.12);color:#22d3ee}
 .api-m.post{background:rgba(132,204,22,.14);color:#a3e635}
 .api-m.del{background:rgba(248,113,113,.14);color:#f87171}
 .api-p{color:var(--text);word-break:break-all}
 .api-desc{margin:.35rem 0 0;color:var(--text-2);font-size:.82rem;line-height:1.45}
 .api-args{margin:.35rem 0 0;color:var(--text-3);font-size:.76rem;font-family:var(--mono)}
 .api-args code{background:rgba(255,255,255,.04);padding:.05rem .35rem;border-radius:.25rem;font-size:.74rem}
</style>

<div class='card'>
 <div class='card-title'><span><svg class='ico'><use href='/icons.svg#lock'/></svg> Authentication</span></div>
 <p style='color:var(--text-2);font-size:.88rem;margin:0 0 .55rem'>
  Send every request with <code>Authorization: Bearer &lt;token&gt;</code>.
  Generate the token under <a href='/config/home-assistant' style='color:var(--accent)'>Home Assistant → API token</a>.
  POSTs use <code>application/x-www-form-urlencoded</code> — pass parameters
  as form fields (curl's <code>-F</code>).
 </p>
 <p style='color:var(--text-3);font-size:.78rem;margin:0'>
  <strong>Example:</strong> <code>curl -H 'Authorization: Bearer $TOKEN' http://heatsync.local/api/live</code>
 </p>
</div>

<div class='api-grp'>Live state</div>
<div class='api-list'>
 <div class='api-row'>
  <div class='api-head'><span class='api-m get'>GET</span><span class='api-p'>/api/live</span></div>
  <p class='api-desc'>Snapshot of every NASA bus device — flow/return temps, mode, target, compressor state, derived COP/thermal power. Polled by the home dashboard and the HACS integration at 5 s.</p>
 </div>
 <div class='api-row'>
  <div class='api-head'><span class='api-m get'>GET</span><span class='api-p'>/api/diagnose</span></div>
  <p class='api-desc'>Heavier system snapshot — firmware version, uptime, heap, chip temp, WiFi RSSI, MQTT state. The HACS integration polls this every 30 s for device-health sensors.</p>
 </div>
 <div class='api-row'>
  <div class='api-head'><span class='api-m get'>GET</span><span class='api-p'>/api/system</span></div>
  <p class='api-desc'>Static info card — chip model, MAC, partition layout, MQTT client id.</p>
 </div>
 <div class='api-row'>
  <div class='api-head'><span class='api-m get'>GET</span><span class='api-p'>/api/status</span></div>
  <p class='api-desc'>Compact health summary — WiFi, MQTT, bus packet rate.</p>
 </div>
 <div class='api-row'>
  <div class='api-head'><span class='api-m get'>GET</span><span class='api-p'>/api/events</span></div>
  <p class='api-desc'>Recent in-memory event ring (boot, MQTT reconnect, bus writes, faults).</p>
 </div>
 <div class='api-row'>
  <div class='api-head'><span class='api-m get'>GET</span><span class='api-p'>/api/events/persisted</span></div>
  <p class='api-desc'>Events that survived the last reboot (NVS-backed audit trail).</p>
 </div>
 <div class='api-row'>
  <div class='api-head'><span class='api-m get'>GET</span><span class='api-p'>/api/bus</span></div>
  <p class='api-desc'>List of NASA addresses the bus has seen.</p>
 </div>
</div>

<div class='api-grp'>Heat-pump writes</div>
<div class='api-list'>
 <div class='api-row'>
  <div class='api-head'><span class='api-m post'>POST</span><span class='api-p'>/api/control/heating-mode</span></div>
  <p class='api-desc'>Set the main mode.</p>
  <p class='api-args'>Args: <code>value=off|heat|cool|auto</code></p>
 </div>
 <div class='api-row'>
  <div class='api-head'><span class='api-m post'>POST</span><span class='api-p'>/api/control/heating-target</span></div>
  <p class='api-desc'>Set the room-temperature target (5–35 °C).</p>
  <p class='api-args'>Args: <code>value=&lt;float&gt;</code></p>
 </div>
 <div class='api-row'>
  <div class='api-head'><span class='api-m post'>POST</span><span class='api-p'>/api/control/quiet-mode</span></div>
  <p class='api-desc'>Cap compressor max RPM for lower noise.</p>
  <p class='api-args'>Args: <code>value=0|1</code></p>
 </div>
 <div class='api-row'>
  <div class='api-head'><span class='api-m post'>POST</span><span class='api-p'>/api/control/flow-target</span></div>
  <p class='api-desc'>Write the heating flow-temperature target directly (15–65 °C). Manual override of the water-law curve.</p>
  <p class='api-args'>Args: <code>value=&lt;float&gt;</code></p>
 </div>
 <div class='api-row'>
  <div class='api-head'><span class='api-m post'>POST</span><span class='api-p'>/api/control/water-law-offset</span></div>
  <p class='api-desc'>Shift the heating curve ±5 °C (Samsung's wired-remote dial).</p>
  <p class='api-args'>Args: <code>value=&lt;float -5..5&gt;</code></p>
 </div>
 <div class='api-row'>
  <div class='api-head'><span class='api-m post'>POST</span><span class='api-p'>/api/control/heating-curve</span></div>
  <p class='api-desc'>Write the four-point heating curve (FSV2011/2012/2021/2022).</p>
  <p class='api-args'>Args: <code>ambMax</code>, <code>ambMin</code>, <code>flowMax</code>, <code>flowMin</code> — all °C, partial-OK</p>
 </div>
 <div class='api-row'>
  <div class='api-head'><span class='api-m post'>POST</span><span class='api-p'>/api/control/fan-mode</span></div>
  <p class='api-desc'>Indoor fan stage (mostly relevant on ducted/AC-style units, not EHS monobloc).</p>
  <p class='api-args'>Args: <code>value=auto|low|medium|high</code></p>
 </div>
 <div class='api-row'>
  <div class='api-head'><span class='api-m post'>POST</span><span class='api-p'>/api/control/heating-boost</span></div>
  <p class='api-desc'>+1 °C to the room target for one hour.</p>
 </div>
 <div class='api-row'>
  <div class='api-head'><span class='api-m post'>POST</span><span class='api-p'>/api/control/away</span></div>
  <p class='api-desc'>Toggle Away mode (drops room target by configured setback).</p>
  <p class='api-args'>Args: <code>on=0|1</code></p>
 </div>
</div>

<div class='api-grp'>DHW (hot water) writes</div>
<div class='api-list'>
 <div class='api-row'>
  <div class='api-head'><span class='api-m post'>POST</span><span class='api-p'>/api/control/dhw-power</span></div>
  <p class='api-desc'>Hot-water on/off.</p>
  <p class='api-args'>Args: <code>on=0|1</code></p>
 </div>
 <div class='api-row'>
  <div class='api-head'><span class='api-m post'>POST</span><span class='api-p'>/api/control/dhw-target</span></div>
  <p class='api-desc'>Tank target temperature (30–65 °C).</p>
  <p class='api-args'>Args: <code>value=&lt;float&gt;</code></p>
 </div>
 <div class='api-row'>
  <div class='api-head'><span class='api-m post'>POST</span><span class='api-p'>/api/control/dhw-mode</span></div>
  <p class='api-desc'>DHW operating mode.</p>
  <p class='api-args'>Args: <code>value=eco|standard|power|force</code></p>
 </div>
 <div class='api-row'>
  <div class='api-head'><span class='api-m post'>POST</span><span class='api-p'>/api/control/dhw-boost</span></div>
  <p class='api-desc'>+5 °C to the tank target for one hour.</p>
 </div>
 <div class='api-row'>
  <div class='api-head'><span class='api-m post'>POST</span><span class='api-p'>/api/control/legionella</span></div>
  <p class='api-desc'>Write the FSV3041–3045 anti-legionella cluster. Partial-OK.</p>
  <p class='api-args'>Args: <code>enabled</code>, <code>day</code>, <code>hour</code>, <code>minute</code>, <code>target</code>, <code>durationMin</code></p>
 </div>
</div>

<div class='api-grp'>Configuration</div>
<div class='api-list'>
 <div class='api-row'>
  <div class='api-head'><span class='api-m get'>GET</span><span class='api-p'>/api/config</span></div>
  <p class='api-desc'>Full config snapshot (password redacted). Used by the Settings UI.</p>
 </div>
 <div class='api-row'>
  <div class='api-head'><span class='api-m post'>POST</span><span class='api-p'>/api/config</span></div>
  <p class='api-desc'>Partial-update config. Every field is <code>hasArg</code>-gated — send only the keys you want to change. MQTT reconnects after a successful save.</p>
 </div>
 <div class='api-row'>
  <div class='api-head'><span class='api-m post'>POST</span><span class='api-p'>/api/restart</span></div>
  <p class='api-desc'>Software reboot.</p>
 </div>
 <div class='api-row'>
  <div class='api-head'><span class='api-m get'>GET</span><span class='api-p'>/api/auth/token</span></div>
  <p class='api-desc'>Token status (hasToken / prefix).</p>
 </div>
 <div class='api-row'>
  <div class='api-head'><span class='api-m post'>POST</span><span class='api-p'>/api/auth/token</span></div>
  <p class='api-desc'>Generate a new Bearer token. Plaintext returned once.</p>
 </div>
 <div class='api-row'>
  <div class='api-head'><span class='api-m del'>DELETE</span><span class='api-p'>/api/auth/token</span></div>
  <p class='api-desc'>Revoke the current token.</p>
 </div>
</div>

<div class='api-grp'>Schedules &amp; signals</div>
<div class='api-list'>
 <div class='api-row'>
  <div class='api-head'><span class='api-m get'>GET</span><span class='api-p'>/api/schedule/heating</span></div>
  <p class='api-desc'>Weekly heating schedule blocks.</p>
 </div>
 <div class='api-row'>
  <div class='api-head'><span class='api-m post'>POST</span><span class='api-p'>/api/schedule/heating</span></div>
  <p class='api-desc'>Replace the schedule (JSON body).</p>
 </div>
 <div class='api-row'>
  <div class='api-head'><span class='api-m get'>GET</span><span class='api-p'>/api/dhw-schedule/status</span></div>
  <p class='api-desc'>Current DHW schedule decision (tariff / carbon, in/out of window).</p>
 </div>
 <div class='api-row'>
  <div class='api-head'><span class='api-m get'>GET</span><span class='api-p'>/api/load-comp/status</span></div>
  <p class='api-desc'>Live load-compensation state (enabled, current offset, status text).</p>
 </div>
 <div class='api-row'>
  <div class='api-head'><span class='api-m get'>GET</span><span class='api-p'>/api/weather</span></div>
  <p class='api-desc'>Current outdoor forecast cache.</p>
 </div>
 <div class='api-row'>
  <div class='api-head'><span class='api-m post'>POST</span><span class='api-p'>/api/weather/config</span></div>
  <p class='api-desc'>Set lat/lon (and optional place label).</p>
  <p class='api-args'>Args: <code>lat</code>, <code>lon</code>, <code>place</code></p>
 </div>
 <div class='api-row'>
  <div class='api-head'><span class='api-m get'>GET</span><span class='api-p'>/api/weather/geocode?q=…</span></div>
  <p class='api-desc'>Look up a postcode / city via Open-Meteo.</p>
 </div>
 <div class='api-row'>
  <div class='api-head'><span class='api-m get'>GET</span><span class='api-p'>/api/carbon/status</span></div>
  <p class='api-desc'>UK carbon-intensity tracker — current value, region, next 24h forecast.</p>
 </div>
 <div class='api-row'>
  <div class='api-head'><span class='api-m post'>POST</span><span class='api-p'>/api/carbon/config</span></div>
  <p class='api-desc'>Enable + set postcode. Append <code>?resolve=1</code> to derive postcode from weather lat/lon.</p>
  <p class='api-args'>Args: <code>enabled</code>, <code>postcode</code></p>
 </div>
 <div class='api-row'>
  <div class='api-head'><span class='api-m get'>GET</span><span class='api-p'>/api/cost/status</span></div>
  <p class='api-desc'>Daily / cumulative running cost using the configured tariff.</p>
 </div>
 <div class='api-row'>
  <div class='api-head'><span class='api-m get'>GET</span><span class='api-p'>/api/energy/daily</span></div>
  <p class='api-desc'>30-day history of electric kWh consumed + thermal kWh delivered.</p>
 </div>
</div>

<div class='api-grp'>Diagnostics</div>
<div class='api-list'>
 <div class='api-row'>
  <div class='api-head'><span class='api-m get'>GET</span><span class='api-p'>/api/heat-loss/state</span></div>
  <p class='api-desc'>1R1C building model — current heat-loss coefficient + thermal-mass estimate.</p>
 </div>
 <div class='api-row'>
  <div class='api-head'><span class='api-m get'>GET</span><span class='api-p'>/api/heat-loss/bins</span></div>
  <p class='api-desc'>Per-temperature heat-loss bins for the chart on /insights.</p>
 </div>
 <div class='api-row'>
  <div class='api-head'><span class='api-m get'>GET</span><span class='api-p'>/api/heat-loss/events</span></div>
  <p class='api-desc'>Recent fits + outliers.</p>
 </div>
 <div class='api-row'>
  <div class='api-head'><span class='api-m post'>POST</span><span class='api-p'>/api/heat-loss/reset</span></div>
  <p class='api-desc'>Wipe the building model and restart accumulation.</p>
 </div>
 <div class='api-row'>
  <div class='api-head'><span class='api-m get'>GET</span><span class='api-p'>/api/sniffer/recent</span></div>
  <p class='api-desc'>Live NASA-bus variable table.</p>
 </div>
 <div class='api-row'>
  <div class='api-head'><span class='api-m post'>POST</span><span class='api-p'>/api/sniffer/reset</span></div>
  <p class='api-desc'>Reset the "changed-recently" highlights.</p>
 </div>
 <div class='api-row'>
  <div class='api-head'><span class='api-m post'>POST</span><span class='api-p'>/api/fsv/poll</span></div>
  <p class='api-desc'>Trigger a one-shot FSV poll cycle.</p>
 </div>
 <div class='api-row'>
  <div class='api-head'><span class='api-m get'>GET</span><span class='api-p'>/api/fsv/status</span></div>
  <p class='api-desc'>FSV poller state — how many registers seen, last cycle time.</p>
 </div>
 <div class='api-row'>
  <div class='api-head'><span class='api-m post'>POST</span><span class='api-p'>/api/fsv/probe</span></div>
  <p class='api-desc'>Probe a specific NASA address. Diagnostic.</p>
 </div>
</div>

<div class='api-grp'>BLE sensors</div>
<div class='api-list'>
 <div class='api-row'>
  <div class='api-head'><span class='api-m get'>GET</span><span class='api-p'>/api/ble/sensors</span></div>
  <p class='api-desc'>List of nearby BLE temperature sensors + pairing state.</p>
 </div>
 <div class='api-row'>
  <div class='api-head'><span class='api-m post'>POST</span><span class='api-p'>/api/ble/pair</span></div>
  <p class='api-desc'>Pair a sensor by MAC.</p>
  <p class='api-args'>Args: <code>mac</code>, <code>name</code></p>
 </div>
 <div class='api-row'>
  <div class='api-head'><span class='api-m post'>POST</span><span class='api-p'>/api/ble/unpair</span></div>
  <p class='api-desc'>Forget a paired sensor.</p>
  <p class='api-args'>Args: <code>mac</code></p>
 </div>
</div>

<div class='api-grp'>Onboarding wizard</div>
<div class='api-list'>
 <div class='api-row'>
  <div class='api-head'><span class='api-m post'>POST</span><span class='api-p'>/api/wizard/mqtt-test</span></div>
  <p class='api-desc'>Test broker connectivity with the supplied creds (no save).</p>
 </div>
 <div class='api-row'>
  <div class='api-head'><span class='api-m get'>GET</span><span class='api-p'>/api/wizard/ha-check</span></div>
  <p class='api-desc'>Check whether HA's MQTT integration has acknowledged our discovery messages.</p>
 </div>
 <div class='api-row'>
  <div class='api-head'><span class='api-m post'>POST</span><span class='api-p'>/api/wizard/names</span></div>
  <p class='api-desc'>Set zone label + device name in one shot.</p>
 </div>
 <div class='api-row'>
  <div class='api-head'><span class='api-m post'>POST</span><span class='api-p'>/api/wizard/complete</span></div>
  <p class='api-desc'>Mark onboarding done — wizard won't show on next boot.</p>
 </div>
</div>

<div class='api-grp'>Firmware update</div>
<div class='api-list'>
 <div class='api-row'>
  <div class='api-head'><span class='api-m get'>GET</span><span class='api-p'>/api/update/status</span></div>
  <p class='api-desc'>Current firmware version, latest available, installing state. Returns <code>otaEnabled:false</code> on USB-only builds.</p>
 </div>
 <div class='api-row'>
  <div class='api-head'><span class='api-m post'>POST</span><span class='api-p'>/api/update/check</span></div>
  <p class='api-desc'>Force a manifest re-check now.</p>
 </div>
 <div class='api-row'>
  <div class='api-head'><span class='api-m post'>POST</span><span class='api-p'>/api/update/install</span></div>
  <p class='api-desc'>Download + flash the latest release. Reboots when done.</p>
 </div>
 <div class='api-row'>
  <div class='api-head'><span class='api-m post'>POST</span><span class='api-p'>/api/update/config</span></div>
  <p class='api-desc'>Tweak auto-check / auto-install / install-window / channel.</p>
 </div>
</div>

</div></body></html>)H";

void registerRoutes(WebServer &server) {
    server.on("/config/api", HTTP_GET, [](){
        if (!requireAuth()) return;
        sendHtml(CONFIG_API_HTML_GZ, CONFIG_API_HTML_GZ_LEN);
    });
}

}   // namespace routes::config_api
