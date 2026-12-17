// /heating — heating detail page + its sibling JS.
// Extracted from web_server.cpp as part of the Phase C.1 architecture
// pass (2026-05-29). Same shape as routes/hot_water.cpp.

#include "src/web/routes/heating.h"
#include "src/web/web_helpers.h"
#include "src/web/ui_styles.h"       // UI_HEAD / UI_BRAND_NAV macros
#include "src/build/web_assets_gz.h" // HEATING_DETAIL_HTML_GZ + HEATING_PAGE_JS_GZ

namespace routes::heating {

// ─── /heating — heating detail page ────────────────────────────────────────
// Per-hero detail page. Big slider + power + mode + inline schedule
// editor (night uplift). The "Advanced" modal is gone — this page
// IS the per-hero settings surface now.
static const char HEATING_DETAIL_HTML[] PROGMEM =
    UI_HEAD("Heating — HeatSync")
    R"H(<body><div class='app'>
)H"
    UI_BRAND_NAV
    R"H(

<a href='/' class='back-link'><svg class='ico'><use href='/icons.svg#arrow-left'/></svg> Home</a>

<h1 class='detail-title' id='zoneTitle'>Living room</h1>
<p class='detail-sub' id='detailState'>—</p>

<div id='main'></div>

</div>
<script src='/heating.js'></script></body></html>)H";

static const char HEATING_PAGE_JS[] PROGMEM = R"JS(
const $=id=>document.getElementById(id);

// Shared config cache — modal-replacement schedule editor reads/writes this.
let configCache = null;
// Shared tariff helpers — defined in ui_demo.cpp as window.* globals.
function tariffWindowsText(){ return window.tariffWindowsTextOf(configCache); }
async function refreshConfig(){
 try {
  configCache = await (await fetch('/api/config')).json();
  if (configCache && configCache.zoneLabel) {
   $('zoneTitle').textContent = configCache.zoneLabel;
   document.title = configCache.zoneLabel + ' — HeatSync';
  }
 } catch(e){}
}

// Optimistic-hold for the temperature slider — same pattern as the
// dashboard so quick ± taps don't snap back to the bus's stale read.
let heatTargetHold = null, heatTargetHoldUntil = 0;
const modeHold = {}, modeHoldUntil = {};
function activeMode(kind, fallback){
 if (modeHold[kind] && Date.now() < modeHoldUntil[kind]) return modeHold[kind];
 return fallback;
}

// renderTargetSlider + slider input/change/click handlers live in
// /heatsync.js (UI_HELPERS_JS) — shared with the dashboard + DHW page.
// writeTargetWithHold stays here so it can write the heating-page-specific
// heatTargetHold global.
async function writeTargetWithHold(control, value){
 if (control === 'heating-target') { heatTargetHold = value; heatTargetHoldUntil = Date.now() + 8000; }
 try {
  const r = await fetch(`/api/control/${control}?value=${value}`, {method:'POST'});
  const j = await r.json();
  if (!j.ok) throw new Error(j.error || 'write failed');
 } catch(e){ toast(`${control} write failed: ${e.message}`, {type:'error'}); }
}

// Mode picker (.seg) — same as dashboard
document.addEventListener('click', async (ev) => {
 const btn = ev.target.closest('.seg button');
 if (!btn) return;
 // Silent no-op on re-click of active was removed — retries now
 // land on the bus. See dashboard.cpp for the rationale.
 const segEl = btn.closest('.seg');
 const kind = segEl.dataset.seg;
 const val  = btn.dataset.val;
 segEl.querySelectorAll('button').forEach(b => {
  b.classList.remove('active');
  b.setAttribute('aria-checked', 'false');
  b.setAttribute('tabindex', '-1');
 });
 btn.classList.add('active');
 btn.setAttribute('aria-checked', 'true');
 btn.setAttribute('tabindex', '0');
 modeHold[kind] = val;
 modeHoldUntil[kind] = Date.now() + 8000;
 try {
  const r = await fetch(`/api/control/${kind}?mode=${val}`, {method:'POST'});
  const j = await r.json();
  if (!j.ok) throw new Error(j.error || 'write failed');
 } catch(e){ toast(`${kind} failed: ${e.message}`, {type:'error'}); }
});

// Boost button — fires the server endpoint, then refreshes config
// so the button label flips to "Boost · N min left".
document.addEventListener('click', async (ev) => {
 if (ev.target.id !== 'heatBoostBtn') return;
 ev.target.disabled = true;
 try {
  const r = await fetch('/api/control/heating-boost', {method:'POST'});
  const j = await r.json();
  if (!j.ok) throw new Error(j.error || 'boost failed');
  await refreshConfig();
 } catch(e){ toast('Boost: ' + e.message, {type:'error'}); ev.target.disabled = false; }
});

// Save schedule form
async function saveSchedule(){
 const fd = new FormData();
 fd.append('heatNightEnabled', $('hsEn').checked ? '1' : '0');
 fd.append('heatNightOffset', $('hsOff').value);
 $('hsStatus').textContent = 'Saving…';
 try {
  const r = await fetch('/api/config', { method:'POST', body: fd });
  const j = await r.json();
  if (!j.ok) throw new Error(j.error || 'save failed');
  await refreshConfig();
  $('hsStatus').textContent = 'Saved';
  setTimeout(() => $('hsStatus').textContent = '', 1500);
 } catch(e){ $('hsStatus').textContent = 'Failed: ' + e.message; }
}

// ─── Heating curve editor ─────────────────────────────────────────────────
// Writable view of the four active-curve bounds (FSV2011/2012 ambient,
// FSV2021/2022 or FSV2031/2032 flow). Active curve is auto-detected
// from FSV2041 (curveType). Mirrors the legionella editor pattern:
// collapsed → small SVG + Edit, expanded → 4 inputs + live-updating
// SVG + Save/Cancel. refresh() bails while curveEditing so inputs
// don't snap back mid-edit.
let curveEditing = false;
let latestHeatingIndoor = null;

// Build the curve preview SVG. Pass the four bounds + (optional) current
// outdoor temp + waterLawTarget so we can plot a dot showing where the
// device is on the curve right now. Returns inline SVG markup.
function curveSvg(ambMax, ambMin, flowMax, flowMin, outdoor, target){
 // Pad the y-axis a bit so the line doesn't kiss the box edges.
 const yLo = Math.max(15, Math.min(flowMin, flowMax) - 5);
 const yHi = Math.min(75, Math.max(flowMin, flowMax) + 5);
 const W = 300, H = 110, padL = 28, padR = 8, padT = 8, padB = 22;
 const xToPx = x => padL + ((x - ambMax) / (ambMin - ambMax)) * (W - padL - padR);
 const yToPx = y => padT + (1 - (y - yLo) / (yHi - yLo)) * (H - padT - padB);
 const x1 = xToPx(ambMax), y1 = yToPx(flowMax);  // cold end
 const x2 = xToPx(ambMin), y2 = yToPx(flowMin);  // warm end
 // Grid: 4 horizontal ticks, 5 vertical ticks.
 const yTicks = [yLo, yLo + (yHi-yLo)/2, yHi].map(v => {
  const y = yToPx(v);
  return `<line x1='${padL}' y1='${y}' x2='${W-padR}' y2='${y}' stroke='var(--border)' stroke-width='.5' opacity='.4'/>
          <text x='${padL-4}' y='${y+3}' text-anchor='end' font-size='9' fill='var(--text-3)'>${v.toFixed(0)}°</text>`;
 }).join('');
 const xTicks = [ambMax, (ambMax+ambMin)/2, ambMin].map(v => {
  const x = xToPx(v);
  return `<line x1='${x}' y1='${padT}' x2='${x}' y2='${H-padB}' stroke='var(--border)' stroke-width='.5' opacity='.4'/>
          <text x='${x}' y='${H-padB+12}' text-anchor='middle' font-size='9' fill='var(--text-3)'>${v.toFixed(0)}°</text>`;
 }).join('');
 // The curve line itself, plus circles at the two endpoints.
 const line = `<line x1='${x1}' y1='${y1}' x2='${x2}' y2='${y2}' stroke='var(--hot)' stroke-width='2' stroke-linecap='round'/>
               <circle cx='${x1}' cy='${y1}' r='3.5' fill='var(--hot)'/>
               <circle cx='${x2}' cy='${y2}' r='3.5' fill='var(--hot)'/>`;
 // "You are here" dot — current outdoor temp on x, current waterLawTarget
 // on y. Only render when both are known AND outdoor falls inside the
 // curve's x-range (clamping silently would mislead).
 let here = '';
 if (outdoor != null && target != null &&
     outdoor >= Math.min(ambMax, ambMin) && outdoor <= Math.max(ambMax, ambMin)) {
  here = `<circle cx='${xToPx(outdoor)}' cy='${yToPx(target)}' r='4.5' fill='var(--accent)' stroke='var(--bg)' stroke-width='1.5'/>`;
 }
 return `<svg viewBox='0 0 ${W} ${H}' style='width:100%;height:auto;display:block' aria-label='Heating curve'>
  ${yTicks}${xTicks}${line}${here}
  <text x='${W-padR}' y='${padT+10}' text-anchor='end' font-size='9' fill='var(--text-3)'>flow °C</text>
  <text x='${W-padR}' y='${H-padB+12}' text-anchor='end' font-size='9' fill='var(--text-3)'>outdoor °C</text>
 </svg>`;
}

function renderCurveCard(d){
 // Need the curve type to know which flow pair to show. Bail quietly
 // if we haven't seen it yet — fsvPoller picks it up within ~15 s.
 const type = d.curveType;
 if (type == null) return '';
 const isWl1 = type === 1;
 const flowMaxLive = isWl1 ? d.curveWl1FlowMax : d.curveWl2FlowMax;
 const flowMinLive = isWl1 ? d.curveWl1FlowMin : d.curveWl2FlowMin;
 const ambMaxLive  = d.curveAmbMax;
 const ambMinLive  = d.curveAmbMin;
 const ready = [ambMaxLive, ambMinLive, flowMaxLive, flowMinLive].every(v => v != null && !isNaN(v));
 if (!ready) return '';
 const label = isWl1 ? 'WL1 (floor)' : 'WL2 (radiators)';
 const chip = `<span class='chip' style='font-size:.7rem'>${label}</span>`;

 if (!curveEditing) {
  // Collapsed view — read-only graph + endpoints summary + Edit button.
  return `<div class='card'>
   <div class='card-title'>
    <span><svg class='ico'><use href='/icons.svg#flame'/></svg> Heating curve</span>
    ${chip}
   </div>
   <p style='color:var(--text-2);font-size:.86rem;margin:0 0 .6rem'>
    Maps outdoor temperature to the water-flow target. The blue dot
    is where you are right now.
   </p>
   ${curveSvg(ambMaxLive, ambMinLive, flowMaxLive, flowMinLive, d.outdoorTemp, d.waterLawTarget)}
   <div class='row' style='margin-top:.5rem'><span class='label'>At ${ambMaxLive.toFixed(0)}° outside</span><span class='value'>${flowMaxLive.toFixed(0)}° flow</span></div>
   <div class='row'><span class='label'>At ${ambMinLive.toFixed(0)}° outside</span><span class='value'>${flowMinLive.toFixed(0)}° flow</span></div>
   <div style='margin-top:.7rem;display:flex;justify-content:flex-end'>
    <button class='settings-link' id='curveEdit' type='button' style='margin-left:0'>
     <svg class='ico'><use href='/icons.svg#settings'/></svg>Edit
    </button>
   </div>
  </div>`;
 }

 // Expanded editor — read live <input> values first so a refresh() that
 // slips through (shouldn't, but defence-in-depth) doesn't reset them.
 const li = id => document.getElementById(id);
 const ambMaxVal  = li('cuAmbMax')  ? li('cuAmbMax').value   : ambMaxLive.toFixed(0);
 const ambMinVal  = li('cuAmbMin')  ? li('cuAmbMin').value   : ambMinLive.toFixed(0);
 const flowMaxVal = li('cuFlowMax') ? li('cuFlowMax').value  : flowMaxLive.toFixed(0);
 const flowMinVal = li('cuFlowMin') ? li('cuFlowMin').value  : flowMinLive.toFixed(0);
 // Live SVG reflects the in-progress edit so the user sees their changes
 // before saving. Floats fall back to live values if the input is empty.
 const svgAmbMax  = parseFloat(ambMaxVal)  || ambMaxLive;
 const svgAmbMin  = parseFloat(ambMinVal)  || ambMinLive;
 const svgFlowMax = parseFloat(flowMaxVal) || flowMaxLive;
 const svgFlowMin = parseFloat(flowMinVal) || flowMinLive;
 return `<div class='card'>
  <div class='card-title'>
   <span><svg class='ico'><use href='/icons.svg#flame'/></svg> Heating curve · edit</span>
   ${chip}
  </div>
  <div class='callout warn' style='font-size:.78rem;margin:.1rem 0 .9rem'>
   <strong>Empirical limitation (2026-05-30):</strong> on most Samsung
   EHS firmwares these registers (FSV_2011/2012/2021/2022/2031/2032)
   are NOT accepted via the F1/F2 bus — the heat pump silently
   rejects the write. HeatSync queues the bytes correctly but they
   take no effect. See <a href='https://github.com/dr-harper/heatsync/blob/main/docs/architecture/ADR-006-bus-register-writability.md' style='color:var(--accent)'>ADR-006</a>.
   For now, change the curve from the wired remote's installer menu;
   F3/F4 master-role support is the path to unlocking these writes
   here. Sliders kept for visibility + when the second-bus work lands.
  </div>
  <div id='cuPreview'>${curveSvg(svgAmbMax, svgAmbMin, svgFlowMax, svgFlowMin, d.outdoorTemp, d.waterLawTarget)}</div>
  <div style='display:grid;grid-template-columns:1fr 1fr;gap:.55rem;margin-top:.5rem'>
   <label style='display:flex;flex-direction:column;gap:.2rem;font-size:.82rem;color:var(--text-2)'>
    Cold outdoor (−20 to +5)
    <input type='number' inputmode="decimal" id='cuAmbMax' min='-20' max='5' step='1' value='${ambMaxVal}' data-curve-input>
   </label>
   <label style='display:flex;flex-direction:column;gap:.2rem;font-size:.82rem;color:var(--text-2)'>
    Flow at cold (17–75)
    <input type='number' inputmode="decimal" id='cuFlowMax' min='17' max='75' step='1' value='${flowMaxVal}' data-curve-input>
   </label>
   <label style='display:flex;flex-direction:column;gap:.2rem;font-size:.82rem;color:var(--text-2)'>
    Warm outdoor (+10 to +20)
    <input type='number' inputmode="decimal" id='cuAmbMin' min='10' max='20' step='1' value='${ambMinVal}' data-curve-input>
   </label>
   <label style='display:flex;flex-direction:column;gap:.2rem;font-size:.82rem;color:var(--text-2)'>
    Flow at warm (17–75)
    <input type='number' inputmode="decimal" id='cuFlowMin' min='17' max='75' step='1' value='${flowMinVal}' data-curve-input>
   </label>
  </div>
  <div style='display:flex;justify-content:flex-end;gap:.5rem;margin-top:.85rem;align-items:center'>
   <span id='cuStatus' role='status' aria-live='polite' style='font-size:.82rem;color:var(--text-3);flex:1'></span>
   <button class='btn' id='curveCancel' type='button' style='background:transparent;border:1px solid var(--border);color:var(--text-2);padding:.45rem .85rem;font-size:.85rem'>Cancel</button>
   <button class='btn primary sm' id='curveSave' type='button'>Save</button>
  </div>
 </div>`;
}

// Edit / Cancel / Save delegation. Edit re-renders straight from
// latestHeatingIndoor so we don't wait for the next /api/live tick
// (which is suspended while the editor is open).
document.addEventListener('click', async (ev) => {
 if (ev.target.closest('#curveEdit')) {
  curveEditing = true;
  if (latestHeatingIndoor) render(latestHeatingIndoor);
  return;
 }
 if (ev.target.closest('#curveCancel')) {
  curveEditing = false;
  refresh();
  return;
 }
 const saveBtn = ev.target.closest('#curveSave');
 if (!saveBtn) return;
 const status = $('cuStatus');
 const ambMax  = parseFloat($('cuAmbMax').value);
 const ambMin  = parseFloat($('cuAmbMin').value);
 const flowMax = parseFloat($('cuFlowMax').value);
 const flowMin = parseFloat($('cuFlowMin').value);
 // Client-side cross-field sanity so the user gets feedback before the
 // round-trip. Backend also enforces these.
 if (ambMax >= ambMin)   { status.textContent = 'Cold outdoor must be below warm outdoor'; return; }
 if (flowMax <= flowMin) { status.textContent = 'Flow at cold must be above flow at warm'; return; }
 const fd = new FormData();
 fd.append('ambMax',  ambMax);
 fd.append('ambMin',  ambMin);
 fd.append('flowMax', flowMax);
 fd.append('flowMin', flowMin);
 // Type sent explicitly so we don't depend on the server's cached read
 // (which could be stale between FSV poll cycles).
 if (latestHeatingIndoor && latestHeatingIndoor.curveType != null) {
  fd.append('type', latestHeatingIndoor.curveType);
 }
 status.textContent = 'Saving…';
 saveBtn.disabled = true;
 try {
  const r = await fetch('/api/control/heating-curve', {method:'POST', body: fd});
  const j = await r.json();
  if (!j.ok) throw new Error(j.error || 'save failed');
  // The API now returns {ok:true, sent:true, note:"..."} flagging the
  // F1/F2 limitation. Surface that note inline so the user knows
  // "save" succeeded in encoding the message but the heat pump may
  // not actually accept it. ADR-006 has the full story.
  if (j.note) {
   status.textContent = 'Sent — but ' + j.note.slice(0, 80) + '…';
   toast('Heating-curve writes are not accepted on F1/F2 (see ADR-006). Bytes sent but heat pump won\'t apply them.',
         {type:'warning'});
  } else {
   status.textContent = 'Saved — re-reading from bus…';
  }
  // Bus echo lag — collapse + refresh after a beat. Triggering an FSV
  // poll here would be ideal but keeps the page complexity down.
  setTimeout(() => { curveEditing = false; refresh(); }, 2200);
 } catch(e){
  status.textContent = 'Failed: ' + e.message;
  saveBtn.disabled = false;
 }
});

// Live SVG preview while the user is typing — re-render just the inner
// curve-preview div so the line moves as numbers change. No save on
// every keystroke; that's still a click on Save.
document.addEventListener('input', (ev) => {
 if (!ev.target.closest('[data-curve-input]')) return;
 if (!curveEditing || !latestHeatingIndoor) return;
 const preview = $('cuPreview');
 if (!preview) return;
 const d = latestHeatingIndoor;
 const ambMax  = parseFloat($('cuAmbMax').value)  || d.curveAmbMax;
 const ambMin  = parseFloat($('cuAmbMin').value)  || d.curveAmbMin;
 const flowMax = parseFloat($('cuFlowMax').value) || (d.curveType === 1 ? d.curveWl1FlowMax : d.curveWl2FlowMax);
 const flowMin = parseFloat($('cuFlowMin').value) || (d.curveType === 1 ? d.curveWl1FlowMin : d.curveWl2FlowMin);
 preview.innerHTML = curveSvg(ambMax, ambMin, flowMax, flowMin, d.outdoorTemp, d.waterLawTarget);
});

function render(d){
 const power = d.power !== false;
 const heating = power && d.mode==='heat' && d.roomTemp!=null && d.targetTemp!=null && d.roomTemp < d.targetTemp - 0.2;
 const cooling = power && d.mode==='cool' && d.roomTemp!=null && d.targetTemp!=null && d.roomTemp > d.targetTemp + 0.2;
 const tgt = d.targetTemp!=null ? `${d.targetTemp.toFixed(1)}°` : '—';
 const stateWord = !power ? 'Off' : heating ? `Heating to ${tgt}` : cooling ? `Cooling to ${tgt}` : 'Idle';
 const roomNow = d.roomTemp!=null ? ` <span style='color:var(--text-3);font-weight:400'>· ${d.roomTemp.toFixed(1)} °C now</span>` : '';
 $('detailState').innerHTML = stateWord + roomNow;

 const heatHoldActive = heatTargetHold!=null && Date.now() < heatTargetHoldUntil;
 const live = heatHoldActive ? heatTargetHold : d.targetTemp;
 const targetVal = (live!=null && !isNaN(live)) ? Math.round(live*2)/2 : null;
 const slider = renderTargetSlider({control:'heating-target', min:14, max:32, step:0.5, value:targetVal, unit:'°C', decimals:1});

 // Mode picker. Picks options based on heat-cool capability.
 const cap = d.heatCool;
 let opts;
 if (cap === 1)      opts = [['off','Off'],['heat','Heat']];
 else if (cap === 0) opts = [['off','Off'],['cool','Cool']];
 else                opts = [['off','Off'],['heat','Heat'],['cool','Cool'],['auto','Auto']];
 const fallback = !power ? 'off' : (d.mode||'').toLowerCase();
 const active = activeMode('heating-mode', fallback);
 const seg = opts.map(([k,l]) => {
  const isActive = k === active;
  return `<button class='${isActive?"active":""}' role='radio' aria-checked='${isActive}' tabindex='${isActive?"0":"-1"}' data-val='${k}'>${l}</button>`;
 }).join('');

 const c = configCache || {};
 const en = !!c.heatNightEnabled;
 const off = c.heatNightOffset != null ? c.heatNightOffset : 1.0;
 const windowsLabel = tariffWindowsText();

 // Boost button (heating). Shows remaining minutes when active.
 const bh = c.boostHeatingActive ? `Boost · ${Math.max(0, Math.round((c.boostHeatingUntilEpoch*1000 - Date.now())/60000))} min left` : '+1°C for 1 h';
 const boostBtn = `<button class='boost-btn ${c.boostHeatingActive?"active":""}' id='heatBoostBtn' type='button' ${c.boostHeatingActive?"disabled":""}>${bh}</button>`;
 $('main').innerHTML = `
  <div class='card hero-card ${heating?"active":""}'>
   <div class='hero-section'>
    <div class='hero-section-label'>Set temperature</div>
    ${slider}
    ${boostBtn}
   </div>
  </div>

  <div class='card'>
   <div class='card-title'>Heating mode</div>
   <div class='seg' data-seg='heating-mode' role='radiogroup' aria-label='Heating mode'>${seg}</div>
   <p style='color:var(--text-3);font-size:.78rem;margin:.4rem 0 0'>What the heat pump is trying to do. "Auto" lets it decide based on outdoor temperature.</p>
  </div>

  <a class='install-link' href='/schedule'>
   <span><strong>Schedule</strong> · weekly blocks of target room temperature</span>
   <svg class='ico'><use href='/icons.svg#arrow-right'/></svg>
  </a>

  ${renderCurveCard(d)}

  <div class='card'>
   <div class='card-title'>Off-peak curve boost</div>
   <p style='color:var(--text-2);font-size:.86rem;margin:0 0 .6rem'>
    Shift the <strong>heating curve</strong> by this much during off-peak hours
    (${windowsLabel}) — i.e. nudge the flow target up or down. Positive
    values pre-heat on cheap rates; negative is a setback. Doesn't
    touch the room setpoint, so it plays nicely with the schedule.
   </p>
   <label class='toggle' style='margin-bottom:.6rem'>
    <input type='checkbox' id='hsEn' ${en?'checked':''}>
    <span class='sw'></span>
    <span style='font-size:.95rem;font-weight:500;display:inline-flex;align-items:center;gap:.45rem'>
     <svg class='ico' style='color:var(--text-2)'><use href='/icons.svg#moon'/></svg>
     Enable night uplift
    </span>
   </label>
   <label style='display:flex;flex-direction:column;gap:.2rem;font-size:.82rem;color:var(--text-2)'>
    Offset (°C, −5 to +5)
    <input type='number' inputmode='decimal' id='hsOff' min='-5' max='5' step='0.5' value='${off}'>
   </label>
   <div style='display:flex;align-items:center;gap:.8rem;margin-top:.7rem'>
    <button class='btn primary' onclick='saveSchedule()'>Save</button>
    <span id='hsStatus' role='status' aria-live='polite' style='font-size:.82rem;color:var(--text-3)'></span>
   </div>
   <p style='color:var(--text-3);font-size:.75rem;margin:.55rem 0 0'>
    Off-peak hours are set in <a href='/config/energy' style='color:var(--accent);text-decoration:none'>Settings → Energy → Tariffs</a>.
   </p>
  </div>

  <a class='install-link' href='/diagnostics'>
   <span><strong>Installer settings</strong> · load compensation, flow temps, water-law</span>
   <svg class='ico'><use href='/icons.svg#arrow-right'/></svg>
  </a>`;
}

// Page-specific live-data refresh — delegates to the shared helper in
// /heatsync.js (UI_HELPERS_JS::refreshIndoorAndRender). curveEditing
// is our page-specific lock; render() is the heating-detail renderer.
async function refresh(){
 await refreshIndoorAndRender({
  extraGuard: () => curveEditing,
  render: (indoor) => { latestHeatingIndoor = indoor; render(indoor); },
 });
}
// Skeleton placeholder so the page isn't visibly empty for the ~1 s
// before /api/live returns. First refresh() replaces this.
$('main').innerHTML = `<div class='card'>
 <div class='card-title'><span class='skel' style='width:8em'></span></div>
 <div style='padding:.5rem 0'><span class='skel xl' style='width:100%'></span></div>
</div>
<div class='card'>
 <div class='card-title'><span class='skel' style='width:6em'></span></div>
 <div style='padding:.5rem 0'><span class='skel lg' style='width:80%'></span></div>
</div>`;
refreshConfig(); refresh(); setInterval(refresh, 2000); setInterval(refreshConfig, 30000);
)JS";

void registerRoutes(WebServer &server) {
    server.on("/heating",    HTTP_GET, [](){
        if (!requireAuth()) return;
        sendHtml(HEATING_DETAIL_HTML_GZ, HEATING_DETAIL_HTML_GZ_LEN);
    });
    server.on("/heating.js", HTTP_GET, [](){
        serveGzippedJs(HEATING_PAGE_JS_GZ, HEATING_PAGE_JS_GZ_LEN);
    });
}

}   // namespace routes::heating
