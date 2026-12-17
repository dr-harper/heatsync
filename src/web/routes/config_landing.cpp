// /config — extracted from web_server.cpp as part of Phase C.1 (2026-05-29).

#include "src/web/routes/config_landing.h"
#include "src/web/web_helpers.h"
#include "src/web/ui_styles.h"
#include "src/build/web_assets_gz.h"

namespace routes::config_landing {

// ─── /config (v0.8.0) — Settings hub landing ──────────────────────────
// Each tile links to a focused subpage; previews on the right surface
// the current setting so the user can tell what's wired up without
// drilling in. v0.9.0 expanded the Configuration section from a single
// "Device & controls" tile into Device · Energy · Integrations.
static const char CONFIG_LANDING_HTML[] PROGMEM =
    UI_HEAD("Settings — HeatSync")
    R"H(<body><div class='app'>
)H"
    UI_BRAND_NAV
    R"H(
<style>
 /* .set-section moved to UI_BASE_CSS (used here + on /config subpages). */
 .set-list{display:flex;flex-direction:column;background:var(--surface);
   border:1px solid var(--border);border-radius:var(--r);overflow:hidden}
 .set-row{display:flex;align-items:center;gap:.7rem;padding:.85rem 1rem;
   color:var(--text);text-decoration:none;border-bottom:1px solid var(--border);
   transition:background .12s}
 .set-row:last-child{border-bottom:0}
 .set-row:hover{background:rgba(255,255,255,.03)}
 .set-row .ico{flex-shrink:0;color:var(--text-2);width:1.05rem;height:1.05rem}
 .set-row .title{font-size:.95rem;font-weight:500;flex:1;min-width:0}
 .set-row .preview{color:var(--text-3);font-size:.8rem;text-align:right;
   white-space:nowrap;overflow:hidden;text-overflow:ellipsis;max-width:55%}
 .set-row .chev{color:var(--text-3);flex-shrink:0;font-size:1rem;line-height:1}
 .set-signout{color:var(--bad);font-weight:500;text-align:center;padding:.95rem;
   border:1px solid var(--border);border-radius:var(--r);background:var(--surface);
   text-decoration:none;margin-top:1.4rem;display:block;
   transition:background .12s,color .12s}
 .set-signout:hover{background:rgba(248,113,113,.06)}
</style>

<div class='set-section'>Configuration</div>
<div class='set-list'>
 <a class='set-row' href='/config/device' data-nav='/config/device'>
   <svg class='ico'><use href='/icons.svg#user'/></svg>
   <span class='title'>Device</span>
   <span class='preview' id='prevDevice'>—</span>
   <span class='chev'>›</span>
 </a>
 <a class='set-row' href='/config/display' data-nav='/config/display'>
   <svg class='ico'><use href='/icons.svg#eye'/></svg>
   <span class='title'>Display</span>
   <span class='preview' id='prevDisplay'>—</span>
   <span class='chev'>›</span>
 </a>
 <a class='set-row' href='/config/energy' data-nav='/config/energy'>
   <svg class='ico'><use href='/icons.svg#zap'/></svg>
   <span class='title'>Energy</span>
   <span class='preview' id='prevEnergy'>—</span>
   <span class='chev'>›</span>
 </a>
 <a class='set-row' href='/config/home-assistant' data-nav='/config/home-assistant'>
   <svg class='ico'><use href='/icons.svg#home'/></svg>
   <span class='title'>Home Assistant</span>
   <span class='preview' id='prevHA'>—</span>
   <span class='chev'>›</span>
 </a>
 <a class='set-row' href='/config/data-sources' data-nav='/config/data-sources'>
   <svg class='ico'><use href='/icons.svg#sparkles'/></svg>
   <span class='title'>Data sources</span>
   <span class='preview' id='prevDataSources'>—</span>
   <span class='chev'>›</span>
 </a>
 <a class='set-row' href='/config/sensors' data-nav='/config/sensors'>
   <svg class='ico'><use href='/icons.svg#radio'/></svg>
   <span class='title'>Sensors (BLE)</span>
   <span class='preview' id='prevSensors'>—</span>
   <span class='chev'>›</span>
 </a>
</div>

<div class='set-section'>Maintenance</div>
<div class='set-list'>
 <a class='set-row' href='/config/firmware' data-nav='/config/firmware'>
   <svg class='ico'><use href='/icons.svg#package'/></svg>
   <span class='title'>Firmware</span>
   <span class='preview' id='prevFirmware'>—</span>
   <span class='chev'>›</span>
 </a>
 <a class='set-row' href='/config/device-info' data-nav='/config/device-info'>
   <svg class='ico'><use href='/icons.svg#server'/></svg>
   <span class='title'>Device info</span>
   <span class='preview' id='prevSys'>—</span>
   <span class='chev'>›</span>
 </a>
 <a class='set-row' href='/config/troubleshooting' data-nav='/config/troubleshooting'>
   <svg class='ico'><use href='/icons.svg#alert'/></svg>
   <span class='title'>Troubleshooting</span>
   <span class='preview'>System check + quick links</span>
   <span class='chev'>›</span>
 </a>
</div>

<div class='set-section'>Engineer tools</div>
<div class='set-list'>
 <a class='set-row' href='/diagnostics' data-nav='/diagnostics'>
   <svg class='ico'><use href='/icons.svg#zap'/></svg>
   <span class='title'>Live diagnostics</span>
   <span class='chev'>›</span>
 </a>
 <a class='set-row' href='/sniffer' data-nav='/sniffer'>
   <svg class='ico'><use href='/icons.svg#radio'/></svg>
   <span class='title'>Bus sniffer</span>
   <span class='chev'>›</span>
 </a>
 <a class='set-row' href='/config/api' data-nav='/config/api'>
   <svg class='ico'><use href='/icons.svg#clipboard'/></svg>
   <span class='title'>API reference</span>
   <span class='chev'>›</span>
 </a>
 <a class='set-row' href='https://heatsync.dev/reference/fsv/' target='_blank' rel='noopener'>
   <svg class='ico'><use href='/icons.svg#settings'/></svg>
   <span class='title'>FSV reference</span>
   <span style='font-size:.72rem;color:var(--text-3);margin-left:auto;margin-right:.5rem'>docs ↗</span>
 </a>
</div>

<a class='set-signout' href='/logout'>Sign out</a>

<script src='/config.js'></script>

</div></body></html>)H";

static const char CONFIG_LANDING_PAGE_JS[] PROGMEM = R"JS(
 const $ = id => document.getElementById(id);
 // git-describe stamps untagged builds with "v0.8.1-3-gabc123(-dirty)"
 // which reads awkwardly in UI labels. Strip the suffix for display
 // while preserving it in the underlying state (the API still returns
 // the full string; updater's SemVer compare handles it).
 const semverBase = v => (v || '').replace(/-\d+-g[0-9a-f]+(-dirty)?$/, '');
 (async () => {
  try {
   const c = await (await fetch('/api/config')).json();
   if (c) {
    $('prevDevice').textContent = (c.zoneLabel || c.deviceName || 'HeatSync');
    // Energy preview — count active tariff windows (start != end).
    const tw = (c.tariffWindows || []).filter(w => w && w.startHour !== w.endHour).length;
    $('prevEnergy').textContent = tw === 0 ? 'no windows'
                                          : (tw + (tw === 1 ? ' window' : ' windows'));
    // Home Assistant preview — what's wired up locally.
    const haParts = [];
    if (c.haEnabled) haParts.push('HA discovery');
    if (c.mqttHost) haParts.push('MQTT');
    $('prevHA').textContent = haParts.length ? haParts.join(' · ') : 'not set';
   }
  } catch(e){}
  // Data sources preview — Weather + Carbon are independent endpoints.
  try {
   const sources = [];
   const w = await (await fetch('/api/weather')).json().catch(() => ({}));
   if (w && w.valid) sources.push('Weather');
   const cc = await (await fetch('/api/carbon/status')).json().catch(() => ({}));
   if (cc && cc.enabled && cc.valid) sources.push('Carbon');
   $('prevDataSources').textContent = sources.length ? sources.join(' · ') : 'none';
  } catch(e){}
  try {
   const b = await (await fetch('/api/ble/sensors')).json();
   const paired = (b.sensors || []).filter(s => s.paired).length;
   $('prevSensors').textContent = paired === 0 ? 'none paired'
                                                : (paired + (paired === 1 ? ' sensor' : ' sensors'));
  } catch(e){}
  // Display preview — count visible pages + brightness %. Short labels
  // because the preview column is narrow on mobile.
  try {
   const d = await (await fetch('/api/display/config')).json();
   const visible = [d.showGlance, d.showDhw, d.showEnergy, d.showSystem].filter(Boolean).length;
   const brightPct = Math.round((d.brightness || 0) * 100 / 255);
   $('prevDisplay').textContent = visible + '/4 pages · ' + brightPct + '%';
  } catch(e){}
  try {
   const u = await (await fetch('/api/update/status')).json();
   const cur = semverBase(u.current);
   const latest = semverBase(u.latest);
   $('prevFirmware').textContent = u.newAvailable
     ? ('v' + cur + ' → v' + latest)
     : ('v' + cur + ' · up to date');
  } catch(e){}
  try {
   const s = await (await fetch('/api/system')).json();
   $('prevSys').textContent = s.chipModel || '';
  } catch(e){}
 })();
)JS";

void registerRoutes(WebServer &server) {
    server.on("/config", HTTP_GET, [](){
        if (!requireAuth()) return;
        sendHtml(CONFIG_LANDING_HTML_GZ, CONFIG_LANDING_HTML_GZ_LEN);
    });
    server.on("/config.js", HTTP_GET, [](){
        serveGzippedJs(CONFIG_LANDING_PAGE_JS_GZ, CONFIG_LANDING_PAGE_JS_GZ_LEN);
    });
}

}   // namespace routes::config_landing
