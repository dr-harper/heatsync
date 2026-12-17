// /config/device-info — extracted from web_server.cpp as part of Phase C.1 (2026-05-29).

#include "src/web/routes/system.h"
#include "src/web/web_helpers.h"
#include "src/web/ui_styles.h"
#include "src/build/web_assets_gz.h"
#include "src/diag/heap_watch.h"

namespace routes::system {


// Old "dashboard" content lives here now — moved to /system in the overflow.
static const char SYSTEM_HTML[] PROGMEM =
    UI_HEAD("Device info — HeatSync")
    R"H(<body><div class='app'>
)H"
    UI_BRAND_NAV
    R"H(
<p style='margin:.4rem 0 1rem'><a href='/config' style='color:var(--text-2);text-decoration:none;font-size:.88rem'>← Settings</a></p>

<h1 class='hero'>Device info</h1>
<p class='hero-sub'>Bus, broker, and chip diagnostics.</p>

<div class='card'>
 <div class='card-title'>
  <span>Remote diagnosis</span>
  <button id='copyDiag' class='btn primary' type='button' style='padding:.4rem .9rem;font-size:.8rem;display:inline-flex;align-items:center;gap:.4rem'><svg class='ico'><use href='/icons.svg#clipboard'/></svg>Copy snapshot for Claude</button>
 </div>
 <p style='color:var(--text-2);font-size:.88rem;margin:0'>
  Pulls system info, bus stats, MQTT state, live values, top 20 changed registers, BLE state, and the last ~80 events into one JSON blob — paste into chat for me to debug.
 </p>
 <div class='callout' id='copyDiagMsg' hidden></div>
</div>

<div class='card'>
 <div class='card-title'>Device</div>
 <div class='row'><span class='label'>Firmware</span><span class='value' id='sysFw'>—</span></div>
 <div class='row'><span class='label'>Chip</span><span class='value' id='sysChip'>—</span></div>
 <div class='row'><span class='label'>MAC</span><span class='value' id='sysMac'>—</span></div>
 <div class='row'><span class='label'>Reset reason</span><span class='value' id='sysReset'>—</span></div>
 <div class='row'><span class='label'>Chip temp</span><span class='value' id='sysTemp'>—</span></div>
 <div class='row'><span class='label'>Δ vs baseline</span><span class='value' id='sysTempDelta'>—</span></div>
 <div class='row'><span class='label'>WiFi signal</span><span class='value' id='sysRssi'>—</span></div>
 <div class='row'><span class='label'>CPU load (core 0 / 1)</span><span class='value' id='sysCpu'>—</span></div>
 <div class='row'><span class='label'>Heap free</span><span class='value' id='sysHeap'>—</span></div>
 <div class='row'><span class='label'>Smallest block</span><span class='value' id='sysLargest'>—</span></div>
</div>

<div class='card'>
 <div class='card-title'>
  <span>Bus traffic</span>
  <span class='status'><span class='dot idle' id='busDot'></span><span id='busLabel'>—</span></span>
 </div>
 <div class='stat'><span class='num' id='pps'>0.0</span><span class='unit'>packets / sec</span></div>
 <div class='row'><span class='label'>Devices</span><span class='value' id='addrcount'>—</span></div>
 <div class='row'><span class='label'>Packets received</span><span class='value' id='pok'>—</span></div>
 <div class='row'><span class='label'>Discarded</span><span class='value' id='pdis'>—</span></div>
 <div class='row'><span class='label'>Last packet</span><span class='value' id='plast'>—</span></div>
 <div class='chips' id='addrs'></div>
</div>

<div class='card'>
 <div class='card-title'>
  <span>Home Assistant</span>
  <span class='status'><span class='dot idle' id='mqttDot'></span><span id='mqttLabel'>—</span></span>
 </div>
 <div class='row'><span class='label'>Broker</span><span class='value' id='mqttHost'>—</span></div>
 <div class='row'><span class='label'>Client ID</span><span class='value' id='mqttId'>—</span></div>
 <div class='row'><span class='label'>Last error</span><span class='value' id='mqttErr'>—</span></div>
 <div class='row'><span class='label'>Bus writes</span><span class='value' id='writesState'>—</span></div>
</div>

<div class='card'>
 <div class='card-title'>Network</div>
 <div class='row'><span class='label'>Uptime</span><span class='value' id='up'>—</span></div>
 <div class='row'><span class='label'>WiFi</span><span class='value' id='ssid'>—</span></div>
 <div class='row'><span class='label'>IP address</span><span class='value' id='ip'>—</span></div>
 <div class='row'><span class='label'>Current AP</span><span class='value' id='wifiBssid'>—</span></div>
 <div class='row'><span class='label'>Channel</span><span class='value' id='wifiCh'>—</span></div>
 <div class='row'><span class='label'>Locked to</span><span class='value' id='wifiPref'>auto</span></div>
</div>

<div class='card' id='wifiScanCard'>
 <div class='card-title'>
  <span><svg class='ico'><use href='/icons.svg#radio'/></svg> Pick access point</span>
  <span style='display:flex;gap:.4rem'>
   <button type='button' id='wifiRoamBtn' class='btn primary' style='padding:.35rem .85rem;font-size:.78rem'>Roam now</button>
   <button type='button' id='wifiScanBtn' class='btn' style='padding:.35rem .85rem;font-size:.78rem;background:transparent;border:1px solid var(--border);color:var(--text-2)'>Scan</button>
  </span>
 </div>
 <p style='color:var(--text-2);font-size:.86rem;margin:0 0 .7rem'>
  On a mesh network (Vodafone Pro, Deco, Eero…) the ESP32 can latch
  onto a far AP and not re-evaluate. Auto-roam runs every 5 min when
  the current AP is below -75 dBm; <strong>Roam now</strong> evaluates
  immediately. <strong>Scan</strong> shows the list to manually lock
  to a specific BSSID.
 </p>
 <div id='wifiScanResults' style='font-size:.85rem'></div>
 <div class='callout' id='wifiScanMsg' hidden></div>
</div>

<div class='card' id='baselineCard'>
 <div class='card-title'>
  <span><svg class='ico'><use href='/icons.svg#zap'/></svg> Chip-temp baseline</span>
  <span class='chip muted' id='baselineChip'>—</span>
 </div>
 <p style='color:var(--text-2);font-size:.88rem;margin:0 0 .65rem'>
  The on-die sensor reads ±20 °C high on some ESP32-PICO-D4 dies — the absolute number isn't useful, but a delta from a known idle baseline is. Run capture once after install; re-run if the room ambient changes a lot.
 </p>
 <div id='baselineIdle'>
  <div class='row'><span class='label'>Stored baseline</span><span class='value' id='baselineStored'>—</span></div>
  <div class='row'><span class='label'>Sample noise (sd)</span><span class='value' id='baselineSd'>—</span></div>
  <div class='row'><span class='label'>Captured</span><span class='value' id='baselineCapturedAt'>—</span></div>
  <div style='display:flex;justify-content:flex-end;margin-top:.7rem'>
   <button type='button' class='btn primary sm' id='baselineStartBtn'>Capture baseline (10 min)</button>
  </div>
 </div>
 <div id='baselineActive' hidden>
  <div class='row'><span class='label'>State</span><span class='value' id='baselineState'>—</span></div>
  <div class='row'><span class='label'>Elapsed</span><span class='value' id='baselineElapsed'>—</span></div>
  <div class='row'><span class='label'>Remaining</span><span class='value' id='baselineRemaining'>—</span></div>
  <div class='row'><span class='label'>Samples collected</span><span class='value' id='baselineSamples'>—</span></div>
  <div class='callout' style='font-size:.82rem;margin-top:.7rem'>BLE scanning, MQTT publishing, and background fetches are paused for the duration. The heat-pump bus stays connected; the web UI stays up.</div>
  <div style='display:flex;justify-content:flex-end;margin-top:.7rem'>
   <button type='button' class='btn sm' id='baselineCancelBtn' style='background:transparent;border:1px solid var(--border);color:var(--text-2)'>Cancel</button>
  </div>
 </div>
 <div class='callout' id='baselineMsg' hidden></div>
</div>

<div class='card'>
 <div class='card-title'>Recent events</div>
 <div id='eventLog' style='font-family:var(--mono);font-size:.78rem;max-height:18rem;overflow-y:auto'></div>
</div>

</div>
<script src='/system.js'></script></body></html>)H";

static const char SYSTEM_PAGE_JS[] PROGMEM = R"JS(
const $=id=>document.getElementById(id);
const fmtBytes=b=>b>1024?Math.round(b/1024)+' KB':b+' B';
async function refresh(){
 try{
  const r=await fetch('/api/status'); const j=await r.json();
  $('up').textContent=j.uptime;
  $('ssid').textContent=j.ssid; $('ip').textContent=j.ip;
  const sys=await (await fetch('/api/system')).json();
  $('sysFw').textContent=sys.fw;
  $('sysChip').textContent=`${sys.chipModel} rev${sys.chipRev} · ${sys.chipCores} core${sys.chipCores>1?'s':''} · SDK ${sys.sdkVersion}`;
  $('sysMac').textContent=sys.mac;
  $('sysReset').textContent=sys.resetReason;
  if (sys.chipTempC != null && !isNaN(sys.chipTempC)) {
   // ESP32-PICO-D4 idles ~50 °C, gets concerning >75 °C.
   const t = sys.chipTempC;
   const cls = t >= 75 ? 'value bad' : t >= 65 ? 'value warn' : 'value';
   $('sysTemp').className = cls;
   $('sysTemp').textContent = t.toFixed(1) + ' °C';
  }
  if (sys.wifiRssi != null) {
   const r = sys.wifiRssi;
   // -50 dBm or stronger = excellent; -70 dBm = ok; -80+ = poor.
   const pct = r >= -50 ? 100 : r <= -100 ? 0 : 2 * (r + 100);
   const cls = pct >= 60 ? 'value' : pct >= 30 ? 'value warn' : 'value bad';
   $('sysRssi').className = cls;
   $('sysRssi').textContent = `${r} dBm · ${pct}%`;
  }
  if (sys.cpuLoad0 != null && sys.cpuLoad1 != null) {
   // Anything over 80 % on either core is concerning — leaves no
   // headroom for HTTPS spikes or bus bursts. Core 1 (Arduino) used
   // to be pinned at ~100 % before the vTaskDelay yield fix.
   const c0 = sys.cpuLoad0, c1 = sys.cpuLoad1;
   const worst = Math.max(c0, c1);
   const cls = worst >= 80 ? 'value bad' : worst >= 50 ? 'value warn' : 'value';
   $('sysCpu').className = cls;
   $('sysCpu').textContent = `${c0.toFixed(0)}% / ${c1.toFixed(0)}%`;
  }
  $('sysHeap').textContent=fmtBytes(sys.heap.free)+' (min '+fmtBytes(sys.heap.minFree)+')';
  $('sysLargest').textContent=fmtBytes(sys.heap.largestBlock);
  if (sys.wifiBssid) $('wifiBssid').textContent = sys.wifiBssid;
  if (sys.wifiChannel) $('wifiCh').textContent = String(sys.wifiChannel);
  const ev=await (await fetch('/api/events')).json();
  const ago=ms=>{
   const dt=ev.now-ms;
   if(dt<2000) return 'just now';
   if(dt<60000) return Math.round(dt/1000)+'s ago';
   if(dt<3600000) return Math.round(dt/60000)+'m ago';
   return Math.round(dt/3600000)+'h ago';
  };
  const levColor=l=>['var(--text-2)','var(--warn)','var(--bad)'][l]||'var(--text-2)';
  $('eventLog').innerHTML=ev.events.slice().reverse().map(e=>
   `<div style='padding:.25rem 0;border-bottom:1px solid var(--border)'>
     <span style='color:var(--text-3);width:5.5em;display:inline-block'>${ago(e.t)}</span>
     <span style='color:${levColor(e.lvl)}'>${e.m}</span>
   </div>`).join('') || '<span style="color:var(--text-3)">no events yet</span>';
  const b=j.bus;
  $('pps').textContent=b.packetsPerSec.toFixed(1);
  $('pok').textContent=b.packetsOk.toLocaleString();
  $('pdis').textContent=b.packetsDiscarded.toLocaleString();
  $('plast').textContent=b.packetsOk>0?(b.lastPacketAgeSec+' s ago'):'never';
  $('addrcount').textContent=b.addressCount;
  const bd=$('busDot'), bl=$('busLabel');
  if(b.packetsOk===0){ bd.className='dot bad'; bl.textContent='silent'; $('pps').className='num bad'; }
  else if(b.lastPacketAgeSec>30){ bd.className='dot warn'; bl.textContent='stale'; $('pps').className='num warn'; }
  else{ bd.className='dot ok'; bl.textContent='healthy'; $('pps').className='num'; }
  const m=j.mqtt, md=$('mqttDot'), ml=$('mqttLabel');
  if(m.state==='connected'){ md.className='dot ok'; ml.textContent='connected'; }
  else if(m.state==='connecting'){ md.className='dot warn'; ml.textContent='connecting'; }
  else if(m.state==='disabled'){ md.className='dot idle'; ml.textContent='disabled'; }
  else{ md.className='dot bad'; ml.textContent='error'; }
  $('mqttHost').textContent=m.host||'not configured';
  $('mqttId').textContent=m.clientId||'—';
  $('mqttErr').textContent=m.lastError||'none';
  const w=j.writes;
  const ws=$('writesState');
  ws.textContent=w.enabled?('enabled · '+w.txCount+' sent'):'disabled (read-only)';
  ws.className='value '+(w.enabled?'ok':'');
  const a=await fetch('/api/bus').then(r=>r.json());
  $('addrs').innerHTML=a.addresses.map(x=>{
   const c=x.startsWith('50.')?'chip warn':'chip';
   return `<span class="${c}">${x}</span>`;
  }).join('');
 }catch(e){}
}
refresh(); setInterval(refresh, 2000);

// ─── Baseline-capture card ──────────────────────────────────────────────
let baselineCache = null;
function fmtAgo(epoch){
 if(!epoch) return '—';
 const d=Math.floor(Date.now()/1000)-epoch;
 if(d<60) return 'just now';
 if(d<3600) return Math.round(d/60)+' min ago';
 if(d<86400) return Math.round(d/3600)+' h ago';
 return Math.round(d/86400)+' d ago';
}
function fmtSecs(s){
 if(!s) return '—';
 if(s<60) return s+' s';
 return Math.floor(s/60)+' min '+(s%60)+' s';
}
async function refreshBaseline(){
 try{
  const j=await (await fetch('/api/baseline')).json();
  baselineCache=j;
  const active=(j.state==='settling'||j.state==='sampling');
  $('baselineIdle').hidden=active;
  $('baselineActive').hidden=!active;
  const chip=$('baselineChip');
  if(active){
   chip.textContent=j.state;
   chip.className='chip warn';
   $('baselineState').textContent=j.state==='settling'?'Settling (chip cooling)':'Sampling';
   $('baselineElapsed').textContent=fmtSecs(j.elapsedSec);
   $('baselineRemaining').textContent=fmtSecs(j.remainingSec);
   $('baselineSamples').textContent=j.samples||0;
  } else if(j.stored && j.stored.valid){
   chip.textContent='stored';
   chip.className='chip ok';
   $('baselineStored').textContent=j.stored.tempC.toFixed(2)+' °C';
   $('baselineSd').textContent='±'+j.stored.stddev.toFixed(2)+' °C';
   $('baselineCapturedAt').textContent=fmtAgo(j.stored.capturedEpoch);
  } else {
   chip.textContent='not captured';
   chip.className='chip muted';
   $('baselineStored').textContent='—';
   $('baselineSd').textContent='—';
   $('baselineCapturedAt').textContent='never';
  }
  // Update the delta on the Device card too.
  const td=$('sysTempDelta');
  if(baselineCache && baselineCache.stored && baselineCache.stored.valid && typeof window.lastChipTemp==='number'){
   const d=window.lastChipTemp - baselineCache.stored.tempC;
   const sign=d>=0?'+':'';
   const cls=Math.abs(d)>15 ? 'value bad' : Math.abs(d)>8 ? 'value warn' : 'value';
   td.className=cls;
   td.textContent=sign+d.toFixed(1)+' °C';
  } else {
   td.textContent='no baseline captured';
   td.className='value';
  }
  // Show last-result toast when a capture just finished.
  if(j.state==='persisted' && j.lastResult){
   const m=$('baselineMsg');
   m.hidden=false;
   m.className='callout ok';
   m.textContent='Capture complete: '+j.lastResult.tempC.toFixed(2)+' °C (±'+j.lastResult.stddev.toFixed(2)+'). Stored as new baseline.';
  }
 }catch(e){}
}
// Stash latest chip temp from /api/system so the delta updates in step.
const origRefresh=refresh;
window.refresh=async function(){ await origRefresh(); try{ const s=await (await fetch('/api/system')).json(); window.lastChipTemp=s.chipTempC; }catch(e){} };
refreshBaseline(); setInterval(refreshBaseline, 2000);

$('baselineStartBtn').addEventListener('click', async()=>{
 if(!confirm('Start a 10-minute baseline capture? BLE, MQTT publishes, and background fetches will pause. The heat-pump bus and web UI stay up.')) return;
 const m=$('baselineMsg'); m.hidden=true;
 try{
  const r=await fetch('/api/baseline/start',{method:'POST'});
  const j=await r.json();
  if(!j.ok) throw new Error(j.error||'start failed');
  refreshBaseline();
 }catch(e){
  m.hidden=false; m.className='callout bad'; m.textContent='Failed: '+e.message;
 }
});
$('baselineCancelBtn').addEventListener('click', async()=>{
 // No confirm — cancelling a running capture is non-destructive;
 // the stored baseline (if any) is kept and the user can re-start
 // any time. The audit flagged the previous prompt as an example
 // of confirmation vocabulary inverted vs blast radius.
 try{
  await fetch('/api/baseline/cancel',{method:'POST'});
  refreshBaseline();
 }catch(e){}
});

// ─── WiFi scan + AP picker ───────────────────────────────────────────────
function rssiBars(r){
 const cls = r >= -55 ? 'ok' : r >= -70 ? '' : r >= -82 ? 'warn' : 'bad';
 return `<span class='chip ${cls}' style='font-size:.7rem;letter-spacing:.04em;min-width:5.2rem;text-align:center'>${r} dBm</span>`;
}
async function renderWifiScan(){
 const wrap = $('wifiScanResults');
 const msg  = $('wifiScanMsg');
 wrap.innerHTML = '<span style="color:var(--text-3);font-size:.85rem">Scanning… (~3 s)</span>';
 msg.hidden = true;
 try {
  const j = await (await fetch('/api/wifi/scan')).json();
  $('wifiPref').textContent = j.preferredBssid || 'auto';
  const matching = (j.results || []).filter(r => r.ssid === j.savedSsid);
  const others   = (j.results || []).filter(r => r.ssid !== j.savedSsid);
  if (matching.length === 0) {
   wrap.innerHTML = '<span style="color:var(--text-3);font-size:.85rem">No APs found broadcasting your saved SSID.</span>';
   return;
  }
  let html = `<div style='font-size:.78rem;color:var(--text-3);margin:0 0 .35rem'>${matching.length} AP(s) for "<strong>${j.savedSsid}</strong>"</div>`;
  html += `<div style='display:flex;flex-direction:column;gap:.4rem'>`;
  matching.forEach(ap => {
   const isCurrent = ap.current;
   const isLocked  = ap.bssid === j.preferredBssid;
   const cls = (isCurrent ? 'border-color:rgba(34,211,238,.4);background:rgba(34,211,238,.07)' : '');
   const tags = [
    isCurrent ? '<span class="chip ok" style="font-size:.66rem">connected</span>' : '',
    isLocked  ? '<span class="chip warn" style="font-size:.66rem">locked</span>' : '',
   ].filter(Boolean).join(' ');
   html += `<div style='display:flex;align-items:center;gap:.6rem;padding:.55rem .7rem;border:1px solid var(--border);border-radius:8px;${cls}'>
    <div style='flex:1;min-width:0'>
     <div style='font-family:var(--mono);font-size:.78rem'>${ap.bssid}</div>
     <div style='color:var(--text-3);font-size:.72rem'>ch ${ap.channel}  ${tags}</div>
    </div>
    ${rssiBars(ap.rssi)}
    <button type='button' class='btn' data-pick='${ap.bssid}' style='padding:.3rem .6rem;font-size:.74rem;background:transparent;border:1px solid var(--border);color:var(--text-2)'>Lock</button>
   </div>`;
  });
  html += '</div>';
  html += `<div style='display:flex;justify-content:flex-end;margin-top:.5rem'>
   <button type='button' class='btn' data-pick='' style='padding:.3rem .6rem;font-size:.74rem;background:transparent;border:1px solid var(--border);color:var(--text-3)'>Unlock (auto-pick)</button>
  </div>`;
  if (others.length) {
   html += `<details style='margin-top:.6rem'><summary style='cursor:pointer;color:var(--text-3);font-size:.78rem'>Other networks visible (${others.length})</summary>
    <div style='margin-top:.3rem;font-family:var(--mono);font-size:.72rem;color:var(--text-3)'>`;
   others.slice(0,10).forEach(r => {
    html += `${r.ssid || '(hidden)'} · ${r.bssid} · ${r.rssi} dBm · ch ${r.channel}<br>`;
   });
   html += '</div></details>';
  }
  wrap.innerHTML = html;
  wrap.querySelectorAll('[data-pick]').forEach(btn => {
   btn.addEventListener('click', async () => {
    const bssid = btn.dataset.pick;
    if (bssid && !confirm(`Lock to ${bssid}? The device must reboot for the change to take effect.`)) return;
    if (!bssid && !confirm('Clear the BSSID lock? The device will pick the strongest matching AP on the next reboot.')) return;
    msg.hidden = false; msg.className = 'callout'; msg.textContent = 'Saving…';
    try {
     const fd = new FormData(); fd.append('bssid', bssid);
     const r = await fetch('/api/wifi/select', { method:'POST', body: fd });
     const j = await r.json();
     if (!j.ok) throw new Error(j.error || 'save failed');
     msg.className = 'callout ok';
     msg.textContent = `Saved. ${bssid ? 'Locked to ' + bssid : 'Cleared lock'} — reboot to apply.`;
     setTimeout(renderWifiScan, 800);
    } catch(e){
     msg.className = 'callout bad';
     msg.textContent = 'Failed: ' + e.message;
    }
   });
  });
 } catch(e){
  wrap.innerHTML = '';
  msg.hidden = false; msg.className = 'callout bad';
  msg.textContent = 'Scan failed: ' + e.message;
 }
}
$('wifiScanBtn').addEventListener('click', renderWifiScan);

$('wifiRoamBtn').addEventListener('click', async ()=>{
 const msg = $('wifiScanMsg');
 msg.hidden = false; msg.className = 'callout';
 msg.textContent = 'Evaluating… (~5 s, brief outage possible)';
 try {
  const r = await fetch('/api/wifi/roam', { method:'POST' });
  const j = await r.json();
  if (!j.ok) throw new Error(j.error || 'failed');
  msg.className = j.jumped ? 'callout ok' : 'callout';
  msg.textContent = j.jumped
    ? 'Roamed to a stronger AP. Network reconnecting…'
    : 'No clearly-stronger AP visible. Staying on the current one.';
  setTimeout(()=>{ refresh(); }, 4000);
 } catch(e){
  msg.className = 'callout bad';
  msg.textContent = 'Failed: ' + e.message;
 }
});

// Robust copy — see /system-check for rationale. navigator.clipboard
// is undefined on plain-HTTP origins, so we have to feature-detect +
// fall back to a hidden-textarea + execCommand.
async function copyToClipboard(text){
 if (navigator.clipboard && navigator.clipboard.writeText) {
  try { await navigator.clipboard.writeText(text); return true; }
  catch(e){ /* fall through */ }
 }
 const ta = document.createElement('textarea');
 ta.value = text;
 ta.style.cssText = 'position:fixed;top:-9999px;opacity:0';
 document.body.appendChild(ta);
 ta.select(); ta.setSelectionRange(0, text.length);
 let ok = false;
 try { ok = document.execCommand('copy'); } catch(e){}
 document.body.removeChild(ta);
 return ok;
}
$('copyDiag').addEventListener('click', async()=>{
 const m=$('copyDiagMsg'); m.hidden=false; m.className='callout'; m.textContent='Collecting…';
 try{
  const j=await (await fetch('/api/diagnose')).json();
  const txt='HeatSync diagnose snapshot · '+new Date().toISOString()+'\n\n'+JSON.stringify(j,null,2);
  const ok = await copyToClipboard(txt);
  m.className='callout ok';
  m.textContent = ok
    ? 'Copied '+Math.round(txt.length/1024)+' KB to clipboard. Paste into the chat with Claude.'
    : 'Copy failed in your browser. Run `curl http://heatsync.local/api/diagnose` and paste the output instead.';
 }catch(e){
  m.className='callout bad';
  m.textContent='Failed: '+e.message+'. You can also curl /api/diagnose directly.';
 }
});
)JS";

void registerRoutes(WebServer &server) {
    server.on("/config/device-info", HTTP_GET, [](){
        if (!requireAuth()) return;
        sendHtml(SYSTEM_HTML_GZ, SYSTEM_HTML_GZ_LEN);
    });
    server.on("/system.js", HTTP_GET, [](){
        serveGzippedJs(SYSTEM_PAGE_JS_GZ, SYSTEM_PAGE_JS_GZ_LEN);
    });
    // Diagnostic: clear the persistent heap-watch all-time record.
    // Useful when the recorded low-water mark is known to be from an
    // ancient firmware and blocks fresh baselines from being tracked.
    // POST-only to avoid accidental clearing via browser prefetch.
    server.on("/api/heap/reset-all-time", HTTP_POST, [&server](){
        if (!requireAuth()) return;
        heapWatch::resetAllTime();
        server.send(200, "application/json", "{\"ok\":true}");
    });
}

}   // namespace routes::system
