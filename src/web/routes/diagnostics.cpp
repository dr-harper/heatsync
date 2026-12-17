// /diagnostics — extracted from web_server.cpp as part of Phase C.1 (2026-05-29).

#include "src/web/routes/diagnostics.h"
#include "src/web/web_helpers.h"
#include "src/web/ui_styles.h"
#include "src/build/web_assets_gz.h"

namespace routes::diagnostics {

// Full sensor dump — every named field from LiveState, grouped, plus the
// generic firehose at the bottom. Hidden in overflow menu; deliberately not
// linked from the dashboard so the home view stays focused.
static const char DIAGNOSTICS_HTML[] PROGMEM =
    UI_HEAD("Diagnostics — HeatSync")
    R"H(<body><div class='app wide'>
)H"
    UI_BRAND_NAV
    UI_SUBTABS
    R"H(

<h1 class='hero'>Engineer view</h1>
<p class='hero-sub'>Live data + raw bus traffic. Useful when something's broken — not needed for normal use. Every decoded sensor on every observed address, grouped by subsystem.</p>

<div id='faultsCard' class='card' hidden>
 <div class='card-title'><span><svg class='ico' style='color:var(--warn)'><use href='/icons.svg#alert'/></svg> Recent faults</span><span class='chip muted' id='faultsCount'>0</span></div>
 <div id='faultsList'></div>
</div>

<div id='diagBody'></div>

</div>
<script src='/diagnostics.js'></script></body></html>)H";

static const char DIAGNOSTICS_PAGE_JS[] PROGMEM = R"JS(
const $=id=>document.getElementById(id);
const fmt=(v,unit,d=1)=>v==null||isNaN(v)?'—':`${(+v).toFixed(d)}${unit||''}`;
const fmtInt=v=>v==null?'—':v.toString();
const fmtBool=v=>v==null?'—':(v?'on':'off');
const VALVE_3WAY=v=>({0:'closed (heating)',1:'open (DHW)'})[v]||('pos '+v);
const DEFROST=v=>({0:'idle',1:'active',2:'recovery'})[v]||('state '+v);
const ODU_MODE=v=>({0:'standby',1:'cooling',2:'heating',3:'dhw',4:'defrost'})[v]||('mode '+v);
const HEAT_COOL=v=>({0:'cool',1:'heat'})[v]||('state '+v);
const ALT_MODE=v=>({0:'none',1:'sleep',2:'quiet',3:'fast',4:'long-reach',5:'wind-free'})[v]||('preset '+v);
const WATER_MODE=s=>s||'—';

function row(k, v, unit){
 return `<div class='diag-row'><span class='k'>${k}</span><span class='v'>${v===null||v===undefined||v===''?'—':v}${unit?' <span class="u">'+unit+'</span>':''}</span></div>`;
}
function group(title, rows){
 const filled = rows.some(r => r.includes('class="v">') && !r.includes('>—<'));
 return `<div class='card diag-group${filled?'':' empty'}'>
  <div class='card-title'>${title}</div>
  ${rows.join('')}
 </div>`;
}

function renderDevice(d){
 const ind = d.type==='indoor';
 const groups = [];

 groups.push(group('Operation', [
  row('Power',         fmtBool(d.power)),
  row('Mode',          d.mode||'—'),
  row('Fan',           d.fan||'—'),
  row('Room temp',     fmt(d.roomTemp), '°C'),
  row('Target temp',   fmt(d.targetTemp), '°C'),
  row('Error code',    fmtInt(d.errorCode)),
 ]));

 if (ind) {
  groups.push(group('Heating water', [
   row('Flow target',   fmt(d.flowTarget), '°C'),
   row('Flow actual',   fmt(d.flowActual), '°C'),
   row('Return inlet',  fmt(d.waterInlet), '°C'),
   row('Pump',          fmtBool(d.pumpOn)),
   row('Pump PWM',      fmtInt(d.pumpPwm), '%'),
   row('Flow rate',     fmt(d.flowRate, '', 2), 'L/min'),
   row('Flow sensor V', fmt(d.flowSensorV, '', 2), 'V'),
   row('3-way valve',   d.valve3Way==null?'—':VALVE_3WAY(d.valve3Way)),
  ]));
  groups.push(group('Hot water', [
   row('Tank temp',     fmt(d.tankTemp), '°C'),
   row('DHW target',    fmt(d.dhwTarget), '°C'),
   row('DHW power',     fmtBool(d.dhwPower)),
   row('DHW mode',      WATER_MODE(d.dhwMode)),
  ]));
  groups.push(group('Refrigerant — indoor side', [
   row('Eva in',        fmt(d.evaIn), '°C'),
   row('Eva out',       fmt(d.evaOut), '°C'),
   row('Indoor EEV',    fmtInt(d.eevIndoor), 'steps'),
  ]));
  groups.push(group('Environment', [
   row('Outdoor temp',  fmt(d.outdoorTemp), '°C'),
   row('Humidity',      fmt(d.humidity, '', 0), '% RH'),
   row('Defrost',       d.defrostState==null?'—':DEFROST(d.defrostState)),
  ]));
  // Quiet-mode cluster — Samsung's catalog has three registers that
  // may all toggle together, partially, or only one of them depending
  // on firmware. The dashboard pill reads the canonical `quietActive`
  // (any-on wins, see src/ha/quiet_state.h); this block exposes the
  // raw registers so an installer can tell WHICH one is tracking.
  groups.push(group('Quiet mode', [
   row('Active (canonical)', d.quietActive==null ? '—' : fmtBool(d.quietActive)),
   row('0x4046 in_silence',  d.quietMode==null    ? '—' : fmtBool(d.quietMode)),
   row('0x406E quiet_mode',  d.quietModeAlt==null ? '—' : fmtBool(d.quietModeAlt)),
   row('0x4129 level',       d.quietLevel==null   ? '—' : fmtInt(d.quietLevel)),
  ]));
 }

 if (d.type==='outdoor' || d.compFreq != null || d.fanRpm != null) {
  groups.push(group('Compressor', [
   row('On/off',        fmtBool(d.compOn)),
   row('Current freq',  fmt(d.compFreq, '', 1), 'Hz'),
   row('Target freq',   fmt(d.compFreqTarget, '', 1), 'Hz'),
   row('Order freq',    fmt(d.compFreqOrder, '', 1), 'Hz'),
  ]));
  groups.push(group('Outdoor fan + EEV', [
   row('Fan RPM',       fmtInt(d.fanRpm), 'rpm'),
   row('Main EEV',      fmtInt(d.eevMain), 'steps'),
  ]));
  groups.push(group('Refrigerant — outdoor side', [
   row('Discharge temp', fmt(d.dischargeTemp), '°C'),
   row('Suction temp',   fmt(d.suctionTemp), '°C'),
   row('High-side sat',  fmt(d.highSatTemp), '°C'),
   row('Low-side sat',   fmt(d.lowSatTemp), '°C'),
  ]));
  groups.push(group('Electrical', [
   row('Power',         fmt(d.powerW, '', 0), 'W'),
   row('Energy',        fmt(d.energyKwh), 'kWh'),
   row('Current',       fmt(d.currentA, '', 2), 'A'),
   row('Voltage',       fmt(d.voltageV), 'V'),
   row('ODU mode',      d.oduMode==null?'—':ODU_MODE(d.oduMode)),
   row('Heat / cool',   d.heatCool==null?'—':HEAT_COOL(d.heatCool)),
  ]));
 }

 if (d.swingVSet || d.swingHSet || (d.altMode!=null && d.altMode>0)) {
  groups.push(group('Preset / louver', [
   row('Preset',        d.altMode==null?'—':ALT_MODE(d.altMode)),
   row('Swing vertical',   fmtBool(d.swingV)),
   row('Swing horizontal', fmtBool(d.swingH)),
  ]));
 }

 return `<section class='diag-device'>
  <h2 class='diag-h2'>${d.name} <span class='addr'>· ${d.address} · ${d.type}</span></h2>
  ${groups.join('')}
 </section>`;
}

function unitIdentityCard(devices){
 const outdoor = devices.find(d => d.type === 'outdoor');
 if (!outdoor) return '';
 // Tight sanity gates — the bus uses 65535 ("not reported") for fields
 // the unit doesn't bother to broadcast a real value for. Each field
 // gets its own plausibility check; missing fields are just omitted
 // from the card rather than rendering nonsense.
 const cap = (outdoor.productCapaKw != null && outdoor.productCapaKw >= 1 &&
              outdoor.productCapaKw <= 80) ? outdoor.productCapaKw : null;
 const cc  = (outdoor.compCount != null && outdoor.compCount >= 1 &&
              outdoor.compCount <= 32) ? outdoor.compCount : null;
 const pc  = (outdoor.projectCode != null && outdoor.projectCode > 0 &&
              outdoor.projectCode < 65535) ? outdoor.projectCode : null;
 // Don't render the card at all until at least the capacity has been
 // seen — that's the one register we know broadcasts a real value.
 if (cap == null && cc == null && pc == null) return '';
 const addresses = devices.map(d => {
  const tag = d.type ? d.type[0].toUpperCase()+d.type.slice(1) : 'Other';
  return `<span class='pill' style='font-family:var(--mono);font-size:.78rem'>${d.address} <span style='color:var(--text-3)'>${tag}</span></span>`;
 }).join(' ');
 const meta = [];
 if (cc != null) meta.push(`<span><span class='targ'>${cc}</span> compressor${cc>1?'s':''}</span>`);
 if (pc != null) meta.push(`<span style='color:var(--text-3)'>project ${pc}</span>`);
 return `<div class='card hero-card' style='margin-bottom:1.25rem'>
  <div class='head'><span><svg class='ico'><use href='/icons.svg#package'/></svg> Your unit</span></div>
  <div class='lead' style='font-size:2rem;display:flex;align-items:baseline;gap:.4rem'>
   ${cap != null ? cap.toFixed(1) : '—'}<span style='font-size:1rem;color:var(--text-3);font-weight:400'>kW</span>
   <span style='color:var(--text-3);font-size:1rem;font-weight:300;margin-left:.4rem'>Samsung NASA</span>
  </div>
  ${meta.length ? `<div class='lead-sub'>${meta.join(' ')}</div>` : ''}
  <div class='status-line'>
   <span style='color:var(--text-3)'>Bus addresses</span>
   ${addresses}
  </div>
 </div>`;
}

// Mirror of the dashboard's updateAppBar — keeps the sticky app-bar
// outdoor-temp chip + unit-identity subtitle fresh on this page too.
function updateAppBar(devices){
 const outdoor = devices.find(d => d.type==='outdoor');
 const out = outdoor && outdoor.outdoorTemp;
 const chip = $('appOutside');
 if (chip){
  if (out != null && !isNaN(out)) { chip.hidden = false; chip.querySelector('.val').textContent = out.toFixed(1) + '°'; }
  else chip.hidden = true;
 }
 const sub = $('brandSub');
 if (sub){
  const cap = outdoor && outdoor.productCapaKw;
  if (cap != null && cap >= 1 && cap <= 80) { sub.hidden = false; sub.textContent = `${cap.toFixed(0)} kW NASA HP`; }
  else sub.hidden = true;
 }
}
async function refreshFaults(){
 try {
  const r = await fetch('/api/events/persisted');
  const j = await r.json();
  // Heat-pump faults only — same filter the dedicated /faults page uses.
  // Drops firmware-side noise (carbon/weather fetch failures, etc.)
  // which belong in the full event log under System info, not here.
  const events = (j.events || [])
    .filter(e => (e.msg || '').startsWith('fault ·'))
    .slice().reverse();   // newest first
  const card = $('faultsCard');
  if (!events.length) { card.hidden = true; return; }
  card.hidden = false;
  $('faultsCount').textContent = events.length;
  const lvl = l => l === 2 ? 'bad' : l === 1 ? 'warn' : 'muted';
  const lvlName = l => l === 2 ? 'ERROR' : l === 1 ? 'WARN' : 'INFO';
  const ago = e => {
   if (!e) return '';
   const sec = Math.max(0, Math.floor((Date.now() - e * 1000) / 1000));
   if (sec < 60) return sec + 's ago';
   if (sec < 3600) return Math.floor(sec/60) + 'm ago';
   if (sec < 86400) return Math.floor(sec/3600) + 'h ago';
   return Math.floor(sec/86400) + 'd ago';
  };
  $('faultsList').innerHTML = events.slice(0, 8).map(e => `<div class='fault-row'>
   <span class='chip ${lvl(e.level)}'>${lvlName(e.level)}</span>
   <span class='fault-msg'>${e.msg}</span>
   <span class='fault-when' title='ts=${e.tsMs}ms'>${e.epoch ? ago(e.epoch) : ''}</span>
  </div>`).join('');
 } catch(err){}
}

async function refresh(){
 try{
  const j = await (await fetch('/api/live')).json();
  if (!j.devices.length) {
   $('diagBody').innerHTML = `<div class='card'><div class='card-title'>No devices yet</div>
    <p style='color:var(--text-2);font-size:.9rem;margin:0'>Once packets are flowing on the bus this page populates.</p></div>`;
   return;
  }
  updateAppBar(j.devices);
  $('diagBody').innerHTML = unitIdentityCard(j.devices) + j.devices.map(renderDevice).join('');
 } catch(e){}
}
refresh(); refreshFaults();
setInterval(refresh, 2500);
setInterval(refreshFaults, 15000);
)JS";

void registerRoutes(WebServer &server) {
    server.on("/diagnostics", HTTP_GET, [](){
        if (!requireAuth()) return;
        sendHtml(DIAGNOSTICS_HTML_GZ, DIAGNOSTICS_HTML_GZ_LEN);
    });
    server.on("/diagnostics.js", HTTP_GET, [](){
        serveGzippedJs(DIAGNOSTICS_PAGE_JS_GZ, DIAGNOSTICS_PAGE_JS_GZ_LEN);
    });
}

}   // namespace routes::diagnostics
