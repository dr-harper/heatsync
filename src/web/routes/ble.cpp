// /config/sensors — extracted from web_server.cpp as part of Phase C.1 (2026-05-29).

#include "src/web/routes/ble.h"
#include "src/web/web_helpers.h"
#include "src/web/ui_styles.h"
#include "src/build/web_assets_gz.h"

namespace routes::ble {

static const char BLE_HTML[] PROGMEM =
    UI_HEAD("Sensors — HeatSync")
    R"H(<body><div class='app'>
)H"
    UI_BRAND_NAV
    R"H(
<p style='margin:.4rem 0 1rem'><a href='/config' style='color:var(--text-2);text-decoration:none;font-size:.88rem'>← Settings</a></p>

<h1 class='hero'>Sensors</h1>
<p class='hero-sub'>Pair a Bluetooth thermometer and HeatSync can feed its reading to the heat pump as the room temperature. Supports Xiaomi LYWSD03MMC (ATC1441 or BTHome v2 firmware), Govee H5075, and any other BTHome v2 broadcaster.</p>

<div class='card'>
 <div class='card-title'>
  <span>Paired</span>
  <span class='status'><span class='dot idle' id='freshDot'></span><span id='freshLabel'>no fresh readings</span></span>
 </div>
 <div id='paired'></div>
 <p id='pairedEmpty' style='color:var(--text-3);font-size:.88rem;margin:.4rem 0 0' hidden>No sensors paired yet. Pick one from the list below.</p>
</div>

<div class='card'>
 <div class='card-title'>
  <span>Nearby</span>
  <span id='scanCount' class='chip muted'>—</span>
 </div>
 <p style='color:var(--text-2);font-size:.88rem;margin:0 0 .5rem'>Wave the sensor near the ATOM — RSSI should jump so you know which one it is.</p>
 <div id='unpaired'></div>
 <p id='unpairedEmpty' style='color:var(--text-3);font-size:.88rem;margin:.4rem 0 0'>Listening for broadcasts…</p>
</div>

<div class='callout muted'>The scanner runs in the background. Sensors broadcast continuously, so there's no pairing handshake — pairing here just means "remember and trust this MAC".</div>

</div>
<script src='/ble.js'></script></body></html>)H";

static const char BLE_PAGE_JS[] PROGMEM = R"JS(
const $=id=>document.getElementById(id);
const rssiBars=(r)=>{
 const l=r>=-55?4:r>=-67?3:r>=-80?2:1;
 let h='<span class="bars">';
 for(let i=1;i<=4;i++) h+=`<span class="${i<=l?'on':''}"></span>`;
 return h+'</span>';
};
const ageStr=ms=>{
 if(ms<1500) return 'just now';
 if(ms<60000) return Math.round(ms/1000)+'s ago';
 return Math.round(ms/60000)+'m ago';
};
// Map the firmware's enum string to a human-friendly protocol label.
// Showing the protocol explicitly lets users see WHICH wire format
// their sensor is using — relevant because ATC custom firmware can
// be configured to broadcast in either ATC1441 or BTHome v2 mode.
const kindLabel = k =>
  k === 'Xiaomi_ATC'  ? 'Xiaomi · ATC1441' :
  k === 'BTHome_v2'   ? 'BTHome v2' :
  k === 'Govee_H5075' ? 'Govee H5075' :
                        'sensor';
function sensorRow(s){
 // Use Number.isFinite (strict, no type coercion) — isFinite(null) returns
 // TRUE because Number(null) is 0, which means a paired-but-never-seen
 // sensor (temperatureC=null restored from NVS) crashes .toFixed and
 // takes the whole refresh down. Caught after v0.8.14 ship — sensor page
 // was rendering blank because Utility was paired with no live data yet.
 const t=Number.isFinite(s.temperatureC)?`${s.temperatureC.toFixed(1)}°C`:'—';
 const h=Number.isFinite(s.humidity)?`${s.humidity.toFixed(0)}% RH`:'';
 const b=Number.isFinite(s.battery)?`${s.battery.toFixed(0)}%`:'';
 const subline=[h,b,kindLabel(s.kind)].filter(Boolean).join(' · ');
 const titleText = s.paired ? (s.name||s.mac) : s.mac;
 const macSub = s.paired ? `<span class='chip muted' style='margin-left:.4rem'>${s.mac}</span>` : '';
 return `<div style='padding:.7rem 0;border-bottom:1px solid var(--border)'>
  <div style='display:flex;justify-content:space-between;align-items:baseline;gap:.5rem'>
   <span style='font-weight:500'>${titleText}${macSub}</span>
   <span style='font-family:var(--mono);font-size:.92rem;color:${Number.isFinite(s.temperatureC)?'var(--accent)':'var(--text-3)'}'>${t}</span>
  </div>
  <div style='display:flex;justify-content:space-between;align-items:center;gap:.5rem;margin-top:.25rem'>
   <span style='color:var(--text-3);font-size:.8rem'>${subline} · ${ageStr(s.ageMs)}</span>
   <span style='display:flex;align-items:center;gap:.6rem'>${rssiBars(s.rssi)}
    ${s.paired
      ? `<button class='btn ghost' style='padding:.4rem .8rem;font-size:.78rem' data-unpair='${s.mac}'>Unpair</button>`
      : `<button class='btn primary' style='padding:.4rem .8rem;font-size:.78rem' data-pair='${s.mac}'>Pair</button>`}
   </span>
  </div>
 </div>`;
}
async function refresh(){
 try{
  const j=await (await fetch('/api/ble/sensors')).json();
  const paired=j.sensors.filter(s=>s.paired);
  const unpaired=j.sensors.filter(s=>!s.paired);
  $('paired').innerHTML=paired.map(sensorRow).join('');
  $('pairedEmpty').hidden=paired.length>0;
  $('unpaired').innerHTML=unpaired.map(sensorRow).join('');
  $('unpairedEmpty').hidden=unpaired.length>0;
  $('scanCount').textContent=`${unpaired.length} nearby`;
  const fr=j.freshest;
  const fd=$('freshDot'), fl=$('freshLabel');
  if(fr.found && fr.ageMs<5*60*1000){
   fd.className='dot ok';
   fl.textContent=`${fr.temperatureC.toFixed(1)}°C from ${fr.name||fr.mac} · ${ageStr(fr.ageMs)}`;
  } else if(fr.found){
   fd.className='dot warn'; fl.textContent='stale ('+ageStr(fr.ageMs)+')';
  } else {
   fd.className='dot idle'; fl.textContent=paired.length?'waiting for broadcast':'no sensors paired';
  }
  bindActions();
 }catch(e){}
}
function bindActions(){
 document.querySelectorAll('[data-pair]').forEach(b=>b.addEventListener('click', async()=>{
  const mac=b.dataset.pair;
  const name=prompt('Name this sensor (e.g. "Living room")', '');
  if(name===null) return;
  const fd=new FormData(); fd.append('mac', mac); fd.append('name', name||'Sensor');
  await fetch('/api/ble/pair', { method:'POST', body: fd });
  refresh();
 }));
 document.querySelectorAll('[data-unpair]').forEach(b=>b.addEventListener('click', async()=>{
  if(!confirm('Unpair this sensor?')) return;
  const fd=new FormData(); fd.append('mac', b.dataset.unpair);
  await fetch('/api/ble/unpair', { method:'POST', body: fd });
  refresh();
 }));
}
refresh(); setInterval(refresh, 2500);
)JS";

void registerRoutes(WebServer &server) {
    server.on("/config/sensors", HTTP_GET, [](){
        if (!requireAuth()) return;
        sendHtml(BLE_HTML_GZ, BLE_HTML_GZ_LEN);
    });
    server.on("/ble.js", HTTP_GET, [](){
        serveGzippedJs(BLE_PAGE_JS_GZ, BLE_PAGE_JS_GZ_LEN);
    });
}

}   // namespace routes::ble
