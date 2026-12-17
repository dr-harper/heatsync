// /config/device — extracted from web_server.cpp as part of Phase C.1 (2026-05-29).

#include "src/web/routes/config_device.h"
#include "src/web/web_helpers.h"
#include "src/web/ui_styles.h"
#include "src/build/web_assets_gz.h"

namespace routes::config_device {

// ─── /config/{device,energy,integrations} ────────────────────────────
// v0.9.0 IA split. The old kitchen-sink /config/general was one page
// with 9 cards in 4 visual sections — usable but a lot to scroll. We
// re-grouped by *what you're configuring*:
//
//   /config/device       — About, Bus & sensors, Installer tuning,
//                          Other links (wizard / update / system).
//                          The hardware this box is and how it talks
//                          to the heat pump.
//
//   /config/energy       — Tariffs, Weather, Carbon intensity.
//                          External signals that drive when/whether
//                          to run. Each card has its own Save (they
//                          POST to different endpoints).
//
//   /config/home-assistant — Home Assistant, MQTT broker, API token.
//   /config/data-sources   — Weather, Carbon intensity, Octopus.
//                          How external systems get at the data. The
//                          token is here because the HACS integration
//                          uses it — it's literally an "integration
//                          credential".
//
// All three POST partial payloads to /api/config (every field on the
// server is hasArg-gated, so omitted fields keep their current value).
// API token, Weather and Carbon use their own dedicated endpoints.
//
// The legacy /config/general URL 301s to /config/device for any old
// bookmarks (see redirectTo registration in setupWebServer()).
static const char CONFIG_DEVICE_HTML[] PROGMEM =
    UI_HEAD("Device — HeatSync")
    R"H(<body><div class='app'>
)H"
    UI_BRAND_NAV
    R"H(
<p style='margin:.4rem 0 1rem'><a href='/config' style='color:var(--text-2);text-decoration:none;font-size:.88rem'>← Settings</a></p>

<h1 class='hero'>Device</h1>
<p class='hero-sub'>Identity, bus access, and installer-level tuning of the controller itself.</p>

<form id='f'>
 <div class='card'>
  <div class='card-title'><span><svg class='ico'><use href='/icons.svg#user'/></svg> About</span></div>
  <label>Zone label</label>
  <input id='zoneLabel' name='zoneLabel' placeholder='Living room'>
  <p style='color:var(--text-3);font-size:.78rem;margin:.3rem 0 0'>Heading shown on the heating hero on the home page.</p>
  <label>Controller name</label>
  <input id='deviceName' name='deviceName' placeholder='HeatSync'>
  <p style='color:var(--text-3);font-size:.78rem;margin:.3rem 0 0'>Used as the mDNS / MQTT client id. Restart after changing.</p>
 </div>

 <div class='card'>
  <div class='card-title'><span><svg class='ico'><use href='/icons.svg#radio'/></svg> Bus &amp; sensors</span></div>
  <p style='color:var(--text-2);font-size:.88rem;margin:0 0 .7rem'>
   Bus writes let HeatSync send commands onto the F1/F2 bus — from this UI and from
   Home Assistant via MQTT. Make sure wiring is right and you've watched the bus
   for a while before turning this on.
  </p>
  <div style='display:flex;align-items:center;justify-content:space-between;gap:1rem;margin-bottom:.6rem'>
   <span style='font-size:.95rem;font-weight:500;display:inline-flex;align-items:center;gap:.55rem'>
    <svg class='ico' style='color:var(--text-2)'><use href='/icons.svg#power'/></svg>
    Allow bus writes
   </span>
   <label class='toggle'><input type='checkbox' id='writesEnabled' name='writesEnabled' value='1'><span class='sw'></span></label>
  </div>
  <div style='display:flex;align-items:center;justify-content:space-between;gap:1rem'>
   <span style='font-size:.95rem;font-weight:500;display:inline-flex;align-items:center;gap:.55rem'>
    <svg class='ico' style='color:var(--text-2)'><use href='/icons.svg#thermometer'/></svg>
    Inject BLE temp as room temp
   </span>
   <label class='toggle'><input type='checkbox' id='roomTempInject' name='roomTempInject' value='1'><span class='sw'></span></label>
  </div>
  <p style='margin:.5rem 0 0;font-size:.85rem'><a href='/ble'>Pair a Bluetooth sensor →</a></p>
  <hr style='border:0;border-top:1px solid var(--border);margin:.9rem 0'>
  <label for='glycolPercent'>Loop antifreeze</label>
  <select id='glycolPercent' name='glycolPercent' style='width:100%;margin-top:.3rem'>
   <option value='0'>Pure water (0 %)</option>
   <option value='10'>10 % propylene glycol</option>
   <option value='20'>20 % propylene glycol</option>
   <option value='30'>30 % propylene glycol</option>
   <option value='40'>40 % propylene glycol</option>
  </select>
  <details style='margin-top:.3rem'>
   <summary style='cursor:pointer;color:var(--text-3);font-size:.78rem;list-style:none'>
    Why this matters <span style='color:var(--text-3)'>›</span>
   </summary>
   <p style='color:var(--text-3);font-size:.78rem;margin:.35rem 0 0;line-height:1.5'>
    Sets the heat-capacity constant used to derive thermal output from
    flow × ΔT. A 30 % mix knocks ~10 % off the reported watts vs pure
    water — significant once you start computing COP. Set this to match
    your install or the SCOP figure on the Insights page will drift.
   </p>
  </details>
 </div>

 <div class='card'>
  <div class='card-title'><span><svg class='ico'><use href='/icons.svg#thermometer'/></svg> Room reference</span></div>
  <p style='color:var(--text-2);font-size:.88rem;margin:0 0 .7rem'>
   Control the room a sensor is in, not wherever the wired controller hangs. Your room
   target becomes that room's; HeatSync gives the unit the target plus the gap between
   the controller's sensor and the reference, measured while the compressor is off.
  </p>
  <div style='display:flex;align-items:center;justify-content:space-between;gap:1rem;margin-bottom:.6rem'>
   <span style='font-size:.95rem;font-weight:500;display:inline-flex;align-items:center;gap:.55rem'>
    <svg class='ico' style='color:var(--text-2)'><use href='/icons.svg#thermometer'/></svg>
    Use a reference room sensor
   </span>
   <label class='toggle'><input type='checkbox' id='vsEnabled' name='vsEnabled' value='1'><span class='sw'></span></label>
  </div>
  <div style='display:grid;grid-template-columns:1fr 1fr;gap:.6rem'>
   <label style='display:flex;flex-direction:column;gap:.25rem;font-size:.85rem;color:var(--text-2)'>
    Reference
    <select id='vsSource' name='vsSource'>
     <option value='0'>Freshest of Bluetooth and MQTT</option>
     <option value='1'>Bluetooth sensor only</option>
     <option value='2'>MQTT / HTTP only</option>
    </select>
   </label>
   <label style='display:flex;flex-direction:column;gap:.25rem;font-size:.85rem;color:var(--text-2)'>
    Largest offset (°C, 1–8)
    <input type='number' inputmode='decimal' id='vsMaxOffsetC' name='vsMaxOffsetC' min='1' max='8' step='0.5'>
   </label>
  </div>
  <label style='display:flex;flex-direction:column;gap:.25rem;font-size:.85rem;color:var(--text-2);margin-top:.6rem'>
   Also read this MQTT topic (optional)
   <input type='text' id='vsMqttTopic' name='vsMqttTopic' maxlength='63' placeholder='zigbee2mqtt/lounge_sensor'>
  </label>
  <p style='color:var(--text-3);font-size:.78rem;margin:.35rem 0 0;line-height:1.5'>
   A bare number or JSON with a <code>temperature</code> field. HeatSync always listens on
   <code id='vsOwnTopic'>samsung/virtual_setpoint/reference</code> too; a new topic is read after a reboot.
  </p>
  <p style='color:var(--text-2);font-size:.85rem;margin:.7rem 0 0' id='vsStatus'>—</p>
 </div>

 <details class='card'>
  <summary style='cursor:pointer;font-size:.95rem;font-weight:500;color:var(--text-2);list-style:none;display:flex;align-items:center;gap:.5rem'>
   <svg class='ico'><use href='/icons.svg#settings'/></svg>
   System tuning — load compensation &amp; water-law
   <span style='margin-left:auto;color:var(--text-3);font-size:.78rem'>tap to expand</span>
  </summary>
  <hr style='border:0;border-top:1px solid var(--border);margin:.85rem 0 1rem'>
  <p style='color:var(--text-2);font-size:.88rem;margin:0 0 .7rem'>
   PD controller that nudges the water-law offset based on the room temperature error.
   Off-peak boost reuses the off-peak window from <a href='/config/energy' style='color:var(--accent)'>Energy → Tariffs</a>.
  </p>
  <div style='display:flex;align-items:center;justify-content:space-between;gap:1rem;margin-bottom:.6rem'>
   <span style='font-size:.95rem;font-weight:500;display:inline-flex;align-items:center;gap:.55rem'>
    <svg class='ico' style='color:var(--text-2)'><use href='/icons.svg#settings'/></svg>
    Enable load compensation
   </span>
   <label class='toggle'><input type='checkbox' id='loadCompEnabled' name='loadCompEnabled' value='1'><span class='sw'></span></label>
  </div>
  <div style='display:grid;grid-template-columns:1fr 1fr;gap:.6rem'>
   <label style='display:flex;flex-direction:column;gap:.25rem;font-size:.85rem;color:var(--text-2)'>
    Kp (proportional)
    <input type='number' inputmode='decimal' id='loadCompKp' name='loadCompKp' min='0.5' max='5' step='0.1'>
   </label>
   <label style='display:flex;flex-direction:column;gap:.25rem;font-size:.85rem;color:var(--text-2)'>
    Kd (derivative)
    <input type='number' inputmode='decimal' id='loadCompKd' name='loadCompKd' min='0' max='5' step='0.1'>
   </label>
  </div>
  <div style='display:flex;align-items:center;justify-content:space-between;gap:1rem;margin:.85rem 0 .35rem'>
   <span style='font-size:.95rem;font-weight:500;display:inline-flex;align-items:center;gap:.55rem'>
    <svg class='ico' style='color:var(--text-2)'><use href='/icons.svg#leaf'/></svg>
    Off-peak boost
   </span>
   <label class='toggle'><input type='checkbox' id='loadCompTariffBoost' name='loadCompTariffBoost' value='1'><span class='sw'></span></label>
  </div>
  <label style='display:flex;flex-direction:column;gap:.25rem;font-size:.85rem;color:var(--text-2)'>
   Boost amount (°C, 0–5)
   <input type='number' inputmode='decimal' id='loadCompTariffAmount' name='loadCompTariffAmount' min='0' max='5' step='0.5'>
  </label>
  <hr style='border:none;border-top:1px solid var(--border);margin:1rem 0'>
  <p style='color:var(--text-2);font-size:.88rem;margin:0 0 .55rem'>
   <strong>Heating curve offset</strong> — Samsung's ±5 °C dial. Writes <code>VAR_IN_TEMP_WATER_LAW_TARGET_F</code> (0x4248).
  </p>
  <div style='display:flex;align-items:center;gap:.75rem'>
   <input id='wloSlider' type='range' min='-5' max='5' step='0.5' value='0' style='flex:1;background:transparent;margin-top:0'>
   <span id='wloLabel' style='font-family:var(--mono);font-size:1rem;width:3.5em;text-align:right'>+0.0°</span>
   <button class='btn' id='wloSave' type='button' style='padding:.45rem .95rem;font-size:.8rem'>Write</button>
  </div>
  <p style='color:var(--text-3);font-size:.78rem;margin:.5rem 0 0'>
   Current value on the bus: <span id='wloCurrent'>— (not seen yet)</span>
  </p>
  <div class='callout' id='wloMsg' hidden></div>
 </details>

 <div class='btn-row'>
  <button class='btn primary' type='submit'>Save</button>
 </div>
 <div class='callout' id='msg' hidden></div>
</form>

</div>
<script src='/config-device.js'></script></body></html>)H";

static const char CONFIG_DEVICE_PAGE_JS[] PROGMEM = R"JS(
const $=id=>document.getElementById(id);
(async()=>{
 const j=await (await fetch('/api/config')).json();
 zoneLabel.value = j.zoneLabel || 'Living room';
 deviceName.value = j.deviceName || 'HeatSync';
 writesEnabled.checked=!!j.writesEnabled;
 roomTempInject.checked=!!j.roomTempInject;
 glycolPercent.value = String(j.glycolPercent || 0);
 loadCompEnabled.checked=!!j.loadCompEnabled;
 loadCompKp.value=j.loadCompKp;
 loadCompKd.value=j.loadCompKd;
 loadCompTariffBoost.checked=!!j.loadCompTariffBoost;
 loadCompTariffAmount.value=j.loadCompTariffAmount;
 vsEnabled.checked=!!j.vsEnabled;
 vsSource.value=String(j.vsSource||0);
 vsMaxOffsetC.value=j.vsMaxOffsetC;
 vsMqttTopic.value=j.vsMqttTopic||'';
 vsOwnTopic.textContent=(j.mqttTopicPrefix||'samsung')+'/virtual_setpoint/reference';
})();

// Virtual setpoint status line.
(async function vsStatusLine(){
 try {
  const v = await (await fetch('/api/virtual-setpoint/status')).json();
  const f = x => x==null ? '—' : x.toFixed(1)+' °C';
  vsStatus.textContent = !v.enabled ? 'Off.' :
   `Want ${f(v.desiredC)} · reference ${f(v.referenceC)}${v.referenceFrom?' ('+v.referenceFrom+')':''}`+
   ` · controller ${f(v.controllerC)} · offset ${v.offsetC>=0?'+':''}${(v.offsetC||0).toFixed(1)} · unit ${f(v.unitTargetC)} — ${v.status}`;
 } catch(e){}
})();

// Water-law offset slider — writes /api/control/water-law-offset.
(async function initWlo(){
 try {
  const j = await (await fetch('/api/live')).json();
  const indoor = j.devices.find(d => d.type==='indoor');
  if (indoor && indoor.waterLawOffset != null) {
   wloSlider.value = indoor.waterLawOffset;
   wloLabel.textContent = (indoor.waterLawOffset >= 0 ? '+' : '') + indoor.waterLawOffset.toFixed(1) + '°';
   wloCurrent.textContent = (indoor.waterLawOffset >= 0 ? '+' : '') + indoor.waterLawOffset.toFixed(1) + ' °C';
  }
 } catch(e){}
})();
wloSlider.addEventListener('input', () => {
 const v = parseFloat(wloSlider.value);
 wloLabel.textContent = (v >= 0 ? '+' : '') + v.toFixed(1) + '°';
});
wloSave.addEventListener('click', async () => {
 const v = parseFloat(wloSlider.value);
 const fd = new FormData(); fd.append('value', v);
 const m = $('wloMsg'); m.hidden=false;
 try {
  const r = await fetch('/api/control/water-law-offset', { method:'POST', body: fd });
  const j = await r.json();
  m.className = 'callout ' + (j.ok ? 'ok' : 'bad');
  m.textContent = j.ok ? `Wrote curve offset ${v >= 0 ? '+' : ''}${v.toFixed(1)} °C — give the bus a few seconds to settle.` :
                          ('Failed: ' + (j.error || 'unknown'));
 } catch(e) {
  m.className = 'callout bad';
  m.textContent = 'Network error: ' + e.message;
 }
});

$('f').addEventListener('submit', async e=>{
 e.preventDefault();
 const fd=new FormData();
 fd.append('zoneLabel', zoneLabel.value);
 fd.append('deviceName', deviceName.value);
 fd.append('writesEnabled', writesEnabled.checked?'1':'0');
 fd.append('roomTempInject', roomTempInject.checked?'1':'0');
 fd.append('glycolPercent', glycolPercent.value);
 fd.append('loadCompEnabled', loadCompEnabled.checked?'1':'0');
 fd.append('loadCompKp', loadCompKp.value);
 fd.append('loadCompKd', loadCompKd.value);
 fd.append('loadCompTariffBoost', loadCompTariffBoost.checked?'1':'0');
 fd.append('loadCompTariffAmount', loadCompTariffAmount.value);
 fd.append('vsEnabled', vsEnabled.checked?'1':'0');
 fd.append('vsSource', vsSource.value);
 fd.append('vsMaxOffsetC', vsMaxOffsetC.value);
 fd.append('vsMqttTopic', vsMqttTopic.value);
 const r=await fetch('/api/config',{method:'POST',body:fd});
 const j=await r.json();
 const m=$('msg'); m.hidden=false;
 m.className='callout '+(j.ok?'ok':'bad');
 m.textContent=j.ok?'Saved.':'Failed: '+(j.error||'unknown');
 setTimeout(()=>{ m.hidden=true; }, 4000);
});
)JS";

void registerRoutes(WebServer &server) {
    server.on("/config/device", HTTP_GET, [](){
        if (!requireAuth()) return;
        sendHtml(CONFIG_DEVICE_HTML_GZ, CONFIG_DEVICE_HTML_GZ_LEN);
    });
    server.on("/config-device.js", HTTP_GET, [](){
        serveGzippedJs(CONFIG_DEVICE_PAGE_JS_GZ, CONFIG_DEVICE_PAGE_JS_GZ_LEN);
    });
}

}   // namespace routes::config_device
