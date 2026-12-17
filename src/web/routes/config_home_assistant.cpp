// /config/home-assistant — extracted from web_server.cpp as part of Phase C.1 (2026-05-29).

#include "src/web/routes/config_home_assistant.h"
#include "src/web/web_helpers.h"
#include "src/web/ui_styles.h"
#include "src/build/web_assets_gz.h"

namespace routes::config_home_assistant {

// ─── /config/home-assistant ───────────────────────────────────────────
// Home Assistant + MQTT broker + the API token. Token lives here
// because the HA HACS integration uses it — it's the integration
// credential. Was previously /config/integrations; renamed in the
// v0.8.x IA refactor when external data sources (Weather, Carbon,
// Octopus) moved to their own /config/data-sources page. Old URL
// 301-redirects.
static const char CONFIG_HOME_ASSISTANT_HTML[] PROGMEM =
    UI_HEAD("Home Assistant — HeatSync")
    R"H(<body><div class='app'>
)H"
    UI_BRAND_NAV
    R"H(
<p style='margin:.4rem 0 1rem'><a href='/config' style='color:var(--text-2);text-decoration:none;font-size:.88rem'>← Settings</a></p>

<h1 class='hero'>Home Assistant</h1>
<p class='hero-sub'>Local smart-home integration — MQTT broker, HA auto-discovery, and the long-lived API token for scripts.</p>

<form id='f'>
 <div class='card'>
  <div class='card-title'><span><svg class='ico'><use href='/icons.svg#home'/></svg> Home Assistant</span></div>
  <div style='display:flex;align-items:center;justify-content:space-between;gap:1rem;margin-bottom:.6rem'>
   <span style='font-size:.95rem;font-weight:500;display:inline-flex;align-items:center;gap:.55rem'>
    <svg class='ico' style='color:var(--text-2)'><use href='/icons.svg#server'/></svg>
    Auto-discovery
   </span>
   <label class='toggle'><input type='checkbox' id='haEnabled' name='haEnabled' value='1'><span class='sw'></span></label>
  </div>
  <label>Discovery prefix</label>
  <input name='haDiscoveryPrefix' id='haDiscoveryPrefix'>
 </div>

 <div class='card'>
  <div class='card-title'><span><svg class='ico'><use href='/icons.svg#server'/></svg> MQTT broker</span></div>
  <label>Host</label>
  <input name='mqttHost' id='mqttHost' placeholder='192.168.1.10'>
  <div style='display:grid;grid-template-columns:2fr 1fr;gap:.6rem'>
   <label style='display:flex;flex-direction:column;gap:.25rem;font-size:.78rem;color:var(--text-2);font-weight:500;margin-top:.95rem'>
    Username
    <input name='mqttUser' id='mqttUser' style='margin-top:0' placeholder='(anonymous)'>
   </label>
   <label style='display:flex;flex-direction:column;gap:.25rem;font-size:.78rem;color:var(--text-2);font-weight:500;margin-top:.95rem'>
    Port
    <input name='mqttPort' id='mqttPort' style='margin-top:0' type='number' inputmode='decimal' min='1' max='65535'>
   </label>
  </div>
  <label>Password</label>
  <input name='mqttPass' id='mqttPass' type='password' placeholder='(unchanged if left empty)'>
  <label>Topic prefix</label>
  <input name='mqttTopicPrefix' id='mqttTopicPrefix'>
  <label>Device tag <span class='hint'>(optional — for multiple HeatSyncs on one broker)</span></label>
  <input name='mqttDeviceTag' id='mqttDeviceTag' maxlength='15' placeholder='leave blank for single-device setups'
         pattern='[A-Za-z0-9_]*' title='Letters, digits and underscore only — used inside HA entity unique_ids'>
 </div>

 <div class='btn-row'>
  <button class='btn primary' type='submit'>Save</button>
 </div>
 <div class='callout' id='msg' hidden></div>
</form>

<div class='card' id='apiTokenCard'>
 <div class='card-title'><span><svg class='ico'><use href='/icons.svg#lock'/></svg> API token</span><span class='chip muted' id='apiTokenStatus'>—</span></div>
 <p style='color:var(--text-2);font-size:.88rem;margin:0 0 .7rem'>
  Long-lived bearer token for scripts and Home Assistant — sent as
  <code>Authorization: Bearer &lt;token&gt;</code>. Only the hash is
  kept on the device; the plaintext is shown once at creation.
 </p>
 <div id='apiTokenView'>
  <button class='btn primary sm' type='button' id='apiTokenGen'>Generate token</button>
  <button class='btn sm' type='button' id='apiTokenRevoke' style='background:transparent;border:1px solid var(--border);color:var(--text-2);margin-left:.4rem'>Revoke</button>
 </div>
 <div id='apiTokenReveal' hidden style='margin-top:.7rem'>
  <div class='callout warn' style='font-size:.82rem;margin:0 0 .55rem'>
   Save this now — it won't be shown again.
  </div>
  <div style='display:flex;gap:.4rem;align-items:center'>
   <input id='apiTokenValue' readonly style='font-family:var(--mono);font-size:.85rem;margin-top:0;flex:1'>
   <button class='btn' type='button' id='apiTokenCopy' style='padding:.4rem .8rem;font-size:.78rem'>Copy</button>
  </div>
  <p style='color:var(--text-3);font-size:.75rem;margin:.5rem 0 0'>
   Use as <code>curl -H 'Authorization: Bearer &lt;token&gt;' http://heatsync.local/api/live</code>.
  </p>
 </div>
 <p style='margin:.85rem 0 0;font-size:.85rem'><a href='/config/api'>Browse API reference →</a></p>
</div>

</div>
<script src='/config-home-assistant.js'></script></body></html>)H";

static const char CONFIG_HOME_ASSISTANT_PAGE_JS[] PROGMEM = R"JS(
const $=id=>document.getElementById(id);
(async()=>{
 const j=await (await fetch('/api/config')).json();
 mqttHost.value=j.mqttHost; mqttPort.value=j.mqttPort;
 mqttUser.value=j.mqttUser; mqttTopicPrefix.value=j.mqttTopicPrefix;
 mqttDeviceTag.value=j.mqttDeviceTag||'';
 haDiscoveryPrefix.value=j.haDiscoveryPrefix;
 haEnabled.checked=!!j.haEnabled;
})();

// ── API token card — Generate / Reveal / Copy / Revoke ──
async function refreshApiTokenStatus(){
 try {
  const j = await (await fetch('/api/auth/token')).json();
  const chip = $('apiTokenStatus');
  if (j.hasToken) {
   chip.textContent = j.prefix ? `set (${j.prefix}…)` : 'set';
   chip.className = 'chip ok';
  } else {
   chip.textContent = 'not set';
   chip.className = 'chip muted';
  }
 } catch(e){}
}
refreshApiTokenStatus();

$('apiTokenGen').addEventListener('click', async () => {
 if ($('apiTokenStatus').textContent.startsWith('set') &&
     !confirm('A token already exists. Generate a new one and replace it?')) return;
 try {
  const r = await fetch('/api/auth/token', { method:'POST' });
  const j = await r.json();
  if (!j.ok) throw new Error(j.error || 'generate failed');
  $('apiTokenValue').value = j.token;
  $('apiTokenReveal').hidden = false;
  await refreshApiTokenStatus();
 } catch(e){ toast('Failed: ' + e.message, {type:'error'}); }
});

$('apiTokenRevoke').addEventListener('click', async () => {
 if (!confirm('Revoke the API token? Any scripts using it will stop working.')) return;
 try {
  const r = await fetch('/api/auth/token', { method:'DELETE' });
  const j = await r.json();
  if (!j.ok) throw new Error(j.error || 'revoke failed');
  $('apiTokenReveal').hidden = true;
  $('apiTokenValue').value = '';
  await refreshApiTokenStatus();
 } catch(e){ toast('Failed: ' + e.message, {type:'error'}); }
});

$('apiTokenCopy').addEventListener('click', async () => {
 const v = $('apiTokenValue').value;
 if (!v) return;
 try { await navigator.clipboard.writeText(v); $('apiTokenCopy').textContent = 'Copied!'; setTimeout(()=>$('apiTokenCopy').textContent='Copy', 1500); }
 catch(e){ $('apiTokenValue').select(); document.execCommand('copy'); }
});

$('f').addEventListener('submit', async e=>{
 e.preventDefault();
 const fd=new FormData();
 fd.append('mqttHost', mqttHost.value);
 fd.append('mqttPort', mqttPort.value);
 fd.append('mqttUser', mqttUser.value);
 if(mqttPass.value) fd.append('mqttPass', mqttPass.value);
 fd.append('mqttTopicPrefix', mqttTopicPrefix.value);
 fd.append('mqttDeviceTag', mqttDeviceTag.value);
 fd.append('haDiscoveryPrefix', haDiscoveryPrefix.value);
 fd.append('haEnabled', haEnabled.checked?'1':'0');
 const r=await fetch('/api/config',{method:'POST',body:fd});
 const j=await r.json();
 const m=$('msg'); m.hidden=false;
 m.className='callout '+(j.ok?'ok':'bad');
 m.textContent=j.ok?'Saved. MQTT is reconnecting…':'Failed: '+(j.error||'unknown');
 setTimeout(()=>{ m.hidden=true; }, 4000);
});
)JS";

void registerRoutes(WebServer &server) {
    server.on("/config/home-assistant", HTTP_GET, [](){
        if (!requireAuth()) return;
        sendHtml(CONFIG_HOME_ASSISTANT_HTML_GZ, CONFIG_HOME_ASSISTANT_HTML_GZ_LEN);
    });
    server.on("/config-home-assistant.js", HTTP_GET, [](){
        serveGzippedJs(CONFIG_HOME_ASSISTANT_PAGE_JS_GZ, CONFIG_HOME_ASSISTANT_PAGE_JS_GZ_LEN);
    });
}

}   // namespace routes::config_home_assistant
