// /wizard — extracted from web_server.cpp as part of Phase C.1 (2026-05-29).

#include "src/web/routes/wizard.h"
#include "src/web/web_helpers.h"
#include "src/web/ui_styles.h"
#include "src/build/web_assets_gz.h"

namespace routes::wizard {

static const char WIZARD_HTML[] PROGMEM =
    UI_HEAD("Set up — HeatSync")
    R"H(<body><div class='app'>
)H"
    UI_BRAND_META("setup")
    R"H(
<h1 class='hero'>Quick setup</h1>
<p class='hero-sub'>Five steps. Two minutes if everything's wired right.</p>

<div class='steps' id='steps'>
 <span class='s' data-step='bus'>Bus</span>
 <span class='s' data-step='mqtt'>MQTT</span>
 <span class='s' data-step='ha'>Home Assistant</span>
 <span class='s' data-step='names'>Names</span>
 <span class='s' data-step='done'>Done</span>
</div>

<section id='panel-bus' class='card'>
 <div class='card-title'><span>Step 1 — Heat-pump bus</span><span class='status'><span class='dot idle' id='busDot'></span><span id='busLabel'>—</span></span></div>
 <p style='color:var(--text-2);font-size:.9rem;margin:0 0 .5rem'>Listening on F1/F2. Packets should appear within a few seconds.</p>
 <div class='stat'><span class='num' id='ppsStat'>0.0</span><span class='unit'>packets / sec</span></div>
 <div class='row'><span class='label'>Devices detected</span><span class='value' id='addrCountText'>0</span></div>
 <div class='chips' id='addrs'></div>
 <div class='callout bad' id='rmcWarning' hidden>Wired remote detected (class 50). Heads-up for later when room-temperature injection is enabled.</div>
 <div class='callout warn' id='busTimeout' hidden>Nothing on the bus after 30 s. Double-check F1/F2 wiring — polarity is forgiving on most Samsung units. You can also skip ahead.</div>
 <div class='btn-row'>
  <button class='btn ghost' id='busSkip' type='button'>Skip</button>
  <button class='btn primary' id='busNext' type='button' disabled>Continue</button>
 </div>
</section>

<section id='panel-mqtt' class='card' hidden>
 <div class='card-title'>Step 2 — MQTT broker</div>
 <p style='color:var(--text-2);font-size:.9rem;margin:0 0 .25rem'>This is how Home Assistant sees your heat pump.</p>
 <label>Host</label>
 <input id='m_host' placeholder='192.168.1.10'>
 <label>Port</label>
 <input id='m_port' type='number' inputmode='decimal' value='1883'>
 <label>Username</label>
 <input id='m_user' placeholder='Leave empty for anonymous'>
 <label>Password</label>
 <input id='m_pass' type='password'>
 <div class='btn-row'>
  <button class='btn ghost' id='mqttSkip' type='button'>Skip</button>
  <button class='btn' id='mqttTest' type='button'>Test</button>
  <button class='btn primary' id='mqttNext' type='button' disabled>Save &amp; continue</button>
 </div>
 <div class='callout' id='mqttMsg' hidden></div>
</section>

<section id='panel-ha' class='card' hidden>
 <div class='card-title'><span>Step 3 — Home Assistant</span><span class='status'><span class='dot idle' id='haDot'></span><span id='haStatusText'>checking…</span></span></div>
 <p style='color:var(--text-2);font-size:.9rem;margin:0 0 .5rem'>We listen for HA's online signal — instant if HA is up on this broker.</p>
 <div class='callout warn' id='haNotSeen' hidden>HA didn't announce itself. It may be offline, on another broker, or using a different discovery prefix.</div>
 <div class='btn-row'>
  <button class='btn ghost' id='haSkip' type='button'>Continue without HA</button>
  <button class='btn primary' id='haNext' type='button' disabled>Continue</button>
 </div>
</section>

<section id='panel-names' class='card' hidden>
 <div class='card-title'>Step 4 — Name your devices</div>
 <p style='color:var(--text-2);font-size:.9rem;margin:0 0 .5rem'>Give each detected device a friendly name. Skip any you don't recognise.</p>
 <div id='nameGrid'></div>
 <div class='btn-row'>
  <button class='btn ghost' id='namesSkip' type='button'>Skip</button>
  <button class='btn primary' id='namesNext' type='button'>Save &amp; continue</button>
 </div>
</section>

<section id='panel-done' class='card' hidden>
 <div class='card-title'>All set</div>
 <h2 style='font-size:1.3rem;font-weight:600;letter-spacing:-.028em;margin:.25rem 0 .5rem'>Welcome aboard.</h2>
 <p style='color:var(--text-2);font-size:.92rem;margin:0 0 .4rem'>Your controller is ready. You can revisit any of this from the Config page later.</p>
 <div id='doneSummary' style='color:var(--ok);font-size:.88rem;font-family:var(--mono);margin:.4rem 0 0'></div>

 <div class='btn-row' style='margin-top:.8rem'>
  <button class='btn' id='doneFinish' type='button' style='background:transparent;border:1px solid var(--border);color:var(--text-2)'>Open dashboard</button>
 </div>
</section>

</div>
<script src='/wizard.js'></script></body></html>)H";

static const char WIZARD_PAGE_JS[] PROGMEM = R"JS(
const State={current:'bus',busSeen:0,mqttOk:false,haOk:false};
const ORDER=['bus','mqtt','ha','names','done'];
const $=id=>document.getElementById(id);
const show=s=>{
 ORDER.forEach(n=>$('panel-'+n).hidden=n!==s);
 document.querySelectorAll('#steps .s').forEach(el=>{
  el.classList.remove('active','done');
  const i=ORDER.indexOf(el.dataset.step), c=ORDER.indexOf(s);
  if(i===c) el.classList.add('active');
  else if(i<c) el.classList.add('done');
 });
 State.current=s;
};
const next=()=>{ const i=ORDER.indexOf(State.current); if(i<ORDER.length-1) showT(ORDER[i+1]); };

// Bus step
setTimeout(()=>{ if(State.busSeen===0) $('busTimeout').hidden=false; }, 30000);
async function pollBus(){
 try{
  const s=await (await fetch('/api/status')).json();
  const b=await (await fetch('/api/bus')).json();
  const ok=s.bus.packetsOk;
  State.busSeen=ok;
  $('ppsStat').textContent=s.bus.packetsPerSec.toFixed(1);
  const cls=ok===0?'num bad':(s.bus.lastPacketAgeSec>30?'num warn':'num');
  $('ppsStat').className=cls;
  const bd=$('busDot'),bl=$('busLabel');
  if(ok===0){ bd.className='dot bad'; bl.textContent='silent'; }
  else if(s.bus.lastPacketAgeSec>30){ bd.className='dot warn'; bl.textContent='stale'; }
  else{ bd.className='dot ok'; bl.textContent='healthy'; }
  $('addrCountText').textContent=b.addresses.length;
  $('addrs').innerHTML=b.addresses.map(a=>{
   const c=a.startsWith('50.')?'chip warn':'chip';
   return `<span class="${c}">${a}</span>`;
  }).join('');
  $('rmcWarning').hidden=!b.addresses.some(a=>a.startsWith('50.'));
  $('busNext').disabled=(ok===0);
  if(ok>0) $('busTimeout').hidden=true;
 }catch(e){}
 if(State.current==='bus') setTimeout(pollBus, 1500);
}
pollBus();
$('busSkip').addEventListener('click', next);
$('busNext').addEventListener('click', next);

// MQTT step
(async()=>{
 const c=await (await fetch('/api/config')).json();
 m_host.value=c.mqttHost; m_port.value=c.mqttPort; m_user.value=c.mqttUser;
})();
$('mqttSkip').addEventListener('click',()=>{ State.mqttOk=false; next(); });
$('mqttTest').addEventListener('click', async()=>{
 const msg=$('mqttMsg'); msg.hidden=false; msg.className='callout'; msg.textContent='Testing…';
 const fd=new FormData();
 fd.append('mqttHost',m_host.value); fd.append('mqttPort',m_port.value);
 fd.append('mqttUser',m_user.value); fd.append('mqttPass',m_pass.value);
 const r=await fetch('/api/wizard/mqtt-test',{method:'POST',body:fd});
 const j=await r.json();
 msg.className='callout '+(j.ok?'ok':'bad');
 msg.textContent=j.ok?'Connected to broker.':'Failed: '+j.error;
 $('mqttNext').disabled=!j.ok;
 State.mqttOk=j.ok;
});
$('mqttNext').addEventListener('click', async()=>{
 const fd=new FormData();
 fd.append('mqttHost',m_host.value); fd.append('mqttPort',m_port.value);
 fd.append('mqttUser',m_user.value); fd.append('mqttPass',m_pass.value);
 await fetch('/api/config',{method:'POST',body:fd});
 next();
});

// HA step
async function pollHa(){
 if(State.current!=='ha') return;
 const hd=$('haDot'), st=$('haStatusText');
 if(!State.mqttOk){
  hd.className='dot idle'; st.textContent='MQTT not configured';
  $('haNotSeen').hidden=false; $('haNext').disabled=true; return;
 }
 try{
  const r=await (await fetch('/api/wizard/ha-check')).json();
  if(r.status==='online'){
   hd.className='dot ok'; st.textContent='online · '+Math.round(r.ageMs/1000)+'s ago';
   $('haNotSeen').hidden=true; $('haNext').disabled=false; State.haOk=true;
  } else if(r.status){
   hd.className='dot warn'; st.textContent=r.status;
   $('haNotSeen').hidden=false; $('haNext').disabled=true;
  } else {
   hd.className='dot idle'; st.textContent='waiting…';
   $('haNotSeen').hidden=true; $('haNext').disabled=true;
  }
 }catch(e){}
 setTimeout(pollHa, 2000);
}
$('haSkip').addEventListener('click', next);
$('haNext').addEventListener('click', next);

// Names step
async function buildNames(){
 const b=await (await fetch('/api/bus')).json();
 const guess=a=>a.startsWith('20.')?'Indoor':a.startsWith('10.')?'Outdoor':a.startsWith('50.')?'Wired remote':'Device';
 if(b.addresses.length===0){
  $('nameGrid').innerHTML='<p style="color:var(--text-3);font-size:.88rem;margin:.4rem 0 0">No devices detected — skip this step.</p>';
  return;
 }
 $('nameGrid').innerHTML=b.addresses.map(a=>
  `<label style="margin-top:.7rem">${a}<input data-addr="${a}" placeholder="${guess(a)} ${a}"></label>`
 ).join('');
}
$('namesSkip').addEventListener('click', next);
$('namesNext').addEventListener('click', async()=>{
 const fd=new FormData();
 document.querySelectorAll('#nameGrid input').forEach(i=>{
  if(i.value.trim()) fd.append(i.dataset.addr, i.value.trim());
 });
 await fetch('/api/wizard/names',{method:'POST',body:fd});
 next();
});

// Done step
async function completeAndGo(target){
 await fetch('/api/wizard/complete',{method:'POST'});
 location.href = target;
}
$('doneFinish').addEventListener('click', ()=> completeAndGo('/'));

// Step transitions
function showT(s){ show(s); if(s==='ha') pollHa(); if(s==='names') buildNames(); if(s==='done'){
 // Inline SVG icons — use innerHTML since textContent strips markup.
 const okIcon = `<svg class='ico' style='color:var(--ok)'><use href='/icons.svg#check'/></svg>`;
 const warnIcon = `<svg class='ico' style='color:var(--warn)'><use href='/icons.svg#alert'/></svg>`;
 const dashIcon = `<svg class='ico' style='color:var(--text-3)'><use href='/icons.svg#x'/></svg>`;
 $('doneSummary').innerHTML=
  `Bus ${State.busSeen>0?okIcon:warnIcon}   ·   MQTT ${State.mqttOk?okIcon:dashIcon}   ·   HA ${State.haOk?okIcon:dashIcon}`;
}}
show('bus');
)JS";

void registerRoutes(WebServer &server) {
    server.on("/wizard", HTTP_GET, [](){
        if (!requireAuth()) return;
        sendHtml(WIZARD_HTML_GZ, WIZARD_HTML_GZ_LEN);
    });
    server.on("/wizard.js", HTTP_GET, [](){
        serveGzippedJs(WIZARD_PAGE_JS_GZ, WIZARD_PAGE_JS_GZ_LEN);
    });
}

}   // namespace routes::wizard
