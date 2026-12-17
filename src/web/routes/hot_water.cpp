// /hot-water — DHW detail page + its sibling JS.
// Extracted from web_server.cpp as part of the Phase C.1 architecture
// pass (2026-05-29). The HTML + JS PROGMEM blobs are gzipped at build
// time by scripts/gzip-assets.py and served via the shared
// sendHtml() / serveGzippedJs() helpers in web_helpers.h.

#include "src/web/routes/hot_water.h"
#include "src/web/web_helpers.h"
#include "src/web/ui_styles.h"      // UI_HEAD / UI_BRAND_NAV macros expanded by the PROGMEM literals
#include "src/build/web_assets_gz.h" // HOT_WATER_DETAIL_HTML_GZ + HOT_WATER_PAGE_JS_GZ

namespace routes::hot_water {

static const char HOT_WATER_DETAIL_HTML[] PROGMEM =
    UI_HEAD("Hot water — HeatSync")
    R"H(<body><div class='app'>
)H"
    UI_BRAND_NAV
    R"H(

<a href='/' class='back-link'><svg class='ico'><use href='/icons.svg#arrow-left'/></svg> Home</a>

<h1 class='detail-title'>Hot water</h1>
<p class='detail-sub' id='detailState'>—</p>

<div id='dhwSchedStrip' class='callout' hidden style='margin:.4rem 0 .9rem;font-size:.85rem'>
 <div style='display:flex;align-items:center;gap:.5rem;flex-wrap:wrap'>
  <span style='font-weight:600' id='dhwSchedStripIcon'>•</span>
  <span id='dhwSchedStripText'>Smart schedule active</span>
  <a href='/config/energy' style='margin-left:auto;color:var(--accent);text-decoration:none;font-size:.78rem'>Configure →</a>
 </div>
</div>

<div id='main'></div>

</div>
<script src='/hot-water.js'></script></body></html>)H";

static const char HOT_WATER_PAGE_JS[] PROGMEM = R"JS(
const $=id=>document.getElementById(id);
const titlecase = s => s ? s[0].toUpperCase()+s.slice(1).replace('_',' '):'—';
let configCache = null;
// Shared tariff helpers — defined in ui_demo.cpp as window.* globals.
function tariffWindowsText(){ return window.tariffWindowsTextOf(configCache); }
async function refreshConfig(){
 try { configCache = await (await fetch('/api/config')).json(); } catch(e){}
}

// Smart-schedule status strip. Polls /api/dhw-schedule/status and
// renders a one-line summary at the top of the page with a deep-link
// to /config/energy where the mode is set.
async function refreshSchedStrip(){
 try {
  const j = await (await fetch('/api/dhw-schedule/status')).json();
  const strip = document.getElementById('dhwSchedStrip');
  if (!j.enabled) { strip.hidden = true; return; }
  strip.hidden = false;
  const txt = document.getElementById('dhwSchedStripText');
  const icon = document.getElementById('dhwSchedStripIcon');
  if ((j.mode === 2 || j.mode === 3) && j.effWindow) {
   const fmtTime = ep => { const d=new Date(ep*1000);
    return d.toLocaleTimeString([], {hour:'2-digit', minute:'2-digit'}); };
   icon.textContent = j.mode === 3 ? '£' : '';
   const label = j.mode === 3 ? 'Combo mode' : 'Efficiency mode';
   const note  = j.mode === 3 ? ' (warmest off-peak hour)' : '';
   txt.innerHTML = `<strong>${label}</strong> — heating between ` +
     `<strong>${fmtTime(j.effWindow.startEpoch)}–${fmtTime(j.effWindow.endEpoch)}</strong>` +
     ` (forecast peak ${j.effWindow.forecastPeakC.toFixed(1)} °C)${note}`;
  } else if (j.mode === 4 && j.effWindow) {
   const fmtTime = ep => { const d=new Date(ep*1000);
    return d.toLocaleTimeString([], {hour:'2-digit', minute:'2-digit'}); };
   icon.textContent = '£';
   txt.innerHTML = `<strong>Agile mode</strong> — cheapest block ` +
     `<strong>${fmtTime(j.effWindow.startEpoch)}–${fmtTime(j.effWindow.endEpoch)}</strong>` +
     ` (avg ${j.effWindow.forecastPeakC.toFixed(2)}p/kWh)`;
  } else if (j.mode === 1) {
   icon.textContent = '';
   txt.innerHTML = `<strong>Carbon mode</strong> — heating during the daily greenest window`;
  } else if (j.mode === 0) {
   icon.textContent = '£';
   txt.innerHTML = `<strong>Tariff mode</strong> — heating during off-peak hours`;
  } else {
   strip.hidden = true;
  }
 } catch(e){}
}
refreshSchedStrip(); setInterval(refreshSchedStrip, 60000);

let dhwTargetHold = null, dhwTargetHoldUntil = 0;
let dhwToggleHold = null, dhwToggleHoldUntil = 0;
const modeHold = {}, modeHoldUntil = {};
function activeMode(kind, fallback){
 if (modeHold[kind] && Date.now() < modeHoldUntil[kind]) return modeHold[kind];
 return fallback;
}

// renderTargetSlider + slider input/change/click handlers live in
// /heatsync.js (UI_HELPERS_JS). writeTargetWithHold stays here so it
// can write the DHW-page-specific dhwTargetHold global.
async function writeTargetWithHold(control, value){
 if (control === 'dhw-target') { dhwTargetHold = value; dhwTargetHoldUntil = Date.now() + 8000; }
 try {
  const r = await fetch(`/api/control/${control}?value=${value}`, {method:'POST'});
  const j = await r.json();
  if (!j.ok) throw new Error(j.error || 'write failed');
 } catch(e){ toast(`${control} write failed: ${e.message}`, {type:'error'}); }
}

document.addEventListener('click', async (ev) => {
 const btn = ev.target.closest('.seg button');
 if (!btn) return;
 // Silent no-op on re-click of active was removed — see dashboard.cpp.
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

// Power button — same optimistic-hold pattern as the dashboard.
document.addEventListener('click', async (ev) => {
 const btn = ev.target.closest('button[data-dhw-toggle]');
 if (!btn || btn.disabled) return;
 const next = !btn.classList.contains('on');
 btn.classList.toggle('on', next);
 dhwToggleHold = next;
 dhwToggleHoldUntil = Date.now() + 8000;
 try {
  const r = await fetch(`/api/control/dhw-power?value=${next?'on':'off'}`, {method:'POST'});
  const j = await r.json();
  if (!j.ok) throw new Error(j.error || 'write failed');
 } catch(e){ toast(`Hot water toggle failed: ${e.message}`, {type:'error'}); btn.classList.toggle('on', !next); dhwToggleHold = null; }
});

document.addEventListener('click', async (ev) => {
 if (ev.target.id !== 'dhwBoostBtn') return;
 ev.target.disabled = true;
 try {
  const r = await fetch('/api/control/dhw-boost', {method:'POST'});
  const j = await r.json();
  if (!j.ok) throw new Error(j.error || 'boost failed');
  await refreshConfig();
 } catch(e){ toast('Boost: ' + e.message, {type:'error'}); ev.target.disabled = false; }
});

async function saveSchedule(){
 const fd = new FormData();
 fd.append('dhwSchedEnabled', $('msEn').checked ? '1' : '0');
 const modeSel = document.querySelector('input[name="msMode"]:checked');
 if (modeSel) fd.append('dhwSchedMode', modeSel.value);
 fd.append('dhwSchedFullTarget', $('msFull').value);
 fd.append('dhwSchedMidTarget',  $('msMid').value);
 fd.append('dhwSchedHardLimit',  $('msHard').value);
 $('msStatus').textContent = 'Saving…';
 try {
  const r = await fetch('/api/config', { method:'POST', body: fd });
  const j = await r.json();
  if (!j.ok) throw new Error(j.error || 'save failed');
  await refreshConfig();
  $('msStatus').textContent = 'Saved';
  setTimeout(() => $('msStatus').textContent = '', 1500);
  renderDhwPreview();  // mode changed → re-render the preview chart
 } catch(e){ $('msStatus').textContent = 'Failed: ' + e.message; }
}

// ─── 24-hour DHW preview chart ────────────────────────────────────────
// SVG line chart of the next 24 h forecast temperature, with off-peak
// windows shaded and the active scheduler's chosen heating window
// highlighted. Lets the user *see* why Combo mode picked the slot it
// did, instead of just reading a one-line status string.
//
// Three data sources merged client-side:
//   /api/weather              → hourly[] forecast temperature, firstHourEpoch
//   /api/config               → tariffWindows[] (off-peak hour ranges)
//   /api/dhw-schedule/status  → effWindow {startEpoch, endEpoch} when mode 2/3
//
// Render is idempotent; called once at page load + whenever the
// schedule mode changes. Hidden if the schedule is disabled or weather
// isn't configured.
async function renderDhwPreview(){
 const card = $('dhwPreviewCard');
 if (!card) return;
 try {
  const [w, c, s] = await Promise.all([
   fetch('/api/weather').then(r => r.json()).catch(() => ({})),
   fetch('/api/config').then(r => r.json()).catch(() => ({})),
   fetch('/api/dhw-schedule/status').then(r => r.json()).catch(() => ({})),
  ]);
  // Hide entirely when there's nothing meaningful to show.
  if (!s.enabled || !w.valid || !w.hourly || w.hourly.length === 0) {
   card.hidden = true;
   return;
  }
  card.hidden = false;

  // 24-h slice starting from the most recent hour boundary.
  const nowEpoch = Math.floor(Date.now() / 1000);
  const firstEpoch = w.firstHourEpoch || nowEpoch;
  let startIdx = Math.max(0, Math.floor((nowEpoch - firstEpoch) / 3600));
  const endIdx = Math.min(w.hourly.length, startIdx + 24);
  const hours = [];
  for (let i = startIdx; i < endIdx; i++) {
   const slotEpoch = firstEpoch + i * 3600;
   const slotTm    = new Date(slotEpoch * 1000);
   hours.push({
    epoch: slotEpoch,
    tempC: w.hourly[i],
    localHour: slotTm.getHours(),
   });
  }
  if (hours.length === 0) { card.hidden = true; return; }

  // Temp range — pad ±2 °C and clamp axis to whole degrees.
  const temps = hours.map(h => h.tempC).filter(t => t != null);
  const tMin = Math.floor(Math.min(...temps) - 1.5);
  const tMax = Math.ceil(Math.max(...temps) + 1.5);
  const tRange = Math.max(1, tMax - tMin);

  // Off-peak windows from tariff config — array of {startHour, endHour}.
  // Used to shade hours whose local-time falls inside any window.
  const offPeak = (c.tariffWindows || []).filter(w =>
   w && w.startHour !== w.endHour);
  const isOffPeakHour = (h) => offPeak.some(w => {
   if (w.startHour <= w.endHour) return h >= w.startHour && h < w.endHour;
   return h >= w.startHour || h < w.endHour;   // wraps midnight
  });

  // SVG geometry.
  const W = 360, H = 130;
  const padL = 28, padR = 8, padT = 8, padB = 22;
  const innerW = W - padL - padR;
  const innerH = H - padT - padB;
  const colW = innerW / hours.length;
  const xOf  = (i) => padL + i * colW + colW / 2;
  const yOf  = (t) => padT + innerH - ((t - tMin) / tRange) * innerH;

  // Build the heating-window highlight rect (only meaningful for
  // modes 2 / 3 which set s.effWindow). Convert epoch → SVG x.
  let winRect = '';
  if (s.effWindow && s.effWindow.startEpoch && s.effWindow.endEpoch) {
   const winStart = (s.effWindow.startEpoch - firstEpoch - startIdx * 3600) / 3600;
   const winEnd   = (s.effWindow.endEpoch   - firstEpoch - startIdx * 3600) / 3600;
   const x0 = padL + Math.max(0, winStart) * colW;
   const x1 = padL + Math.min(hours.length, winEnd) * colW;
   if (x1 > x0) {
    winRect = `<rect x='${x0.toFixed(1)}' y='${padT}' width='${(x1-x0).toFixed(1)}' height='${innerH}' fill='rgba(34,211,238,0.18)' stroke='rgba(34,211,238,0.55)' stroke-width='1'/>`;
   }
  }

  // Off-peak shading — per-hour rects (so wrap-midnight is handled
  // naturally). Stacked under the heating-window highlight.
  const offRects = hours.map((h, i) =>
   isOffPeakHour(h.localHour)
    ? `<rect x='${(padL + i * colW).toFixed(1)}' y='${padT}' width='${colW.toFixed(1)}' height='${innerH}' fill='rgba(140,158,255,0.08)'/>`
    : ''
  ).join('');

  // Temperature line (path) + small dots at each hour.
  const linePath = hours.map((h, i) => {
   if (h.tempC == null) return '';
   return `${i === 0 ? 'M' : 'L'}${xOf(i).toFixed(1)},${yOf(h.tempC).toFixed(1)}`;
  }).join(' ');
  const dots = hours.map((h, i) =>
   h.tempC != null
    ? `<circle cx='${xOf(i).toFixed(1)}' cy='${yOf(h.tempC).toFixed(1)}' r='1.6' fill='var(--accent)'/>`
    : ''
  ).join('');

  // Y-axis ticks (every ~5 °C). X-axis labels every 6 hours.
  let yTicks = '';
  const yStep = tRange > 12 ? 5 : (tRange > 6 ? 2 : 1);
  for (let t = Math.ceil(tMin / yStep) * yStep; t <= tMax; t += yStep) {
   const y = yOf(t).toFixed(1);
   yTicks += `<text x='${padL - 4}' y='${y}' text-anchor='end' dominant-baseline='middle' font-size='9' fill='var(--text-3)'>${t}°</text>`;
   yTicks += `<line x1='${padL}' y1='${y}' x2='${W - padR}' y2='${y}' stroke='var(--border)' stroke-width='0.5' stroke-dasharray='2 3'/>`;
  }
  let xLabels = '';
  for (let i = 0; i < hours.length; i += 6) {
   const h = hours[i];
   const lbl = String(h.localHour).padStart(2, '0');
   xLabels += `<text x='${xOf(i).toFixed(1)}' y='${H - 6}' text-anchor='middle' font-size='9' fill='var(--text-3)'>${lbl}</text>`;
  }

  $('dhwPreviewBody').innerHTML =
   `<svg viewBox='0 0 ${W} ${H}' style='width:100%;height:auto;display:block' aria-label='Next 24 hours preview'>
     ${offRects}
     ${winRect}
     ${yTicks}
     ${xLabels}
     <path d='${linePath}' fill='none' stroke='var(--accent)' stroke-width='1.6'/>
     ${dots}
   </svg>`;

  // Legend — only show items that are actually painted.
  const legend = [];
  legend.push(`<span><span style='display:inline-block;width:.7rem;height:.2rem;background:var(--accent);vertical-align:middle;margin-right:.3rem'></span>Forecast temperature</span>`);
  if (offPeak.length > 0) {
   legend.push(`<span><span style='display:inline-block;width:.7rem;height:.7rem;background:rgba(140,158,255,0.18);vertical-align:middle;margin-right:.3rem;border-radius:1px'></span>Off-peak hours</span>`);
  }
  if (winRect) {
   legend.push(`<span><span style='display:inline-block;width:.7rem;height:.7rem;background:rgba(34,211,238,0.20);border:1px solid rgba(34,211,238,0.55);vertical-align:middle;margin-right:.3rem;border-radius:1px'></span>Scheduled heating</span>`);
  }
  $('dhwPreviewLegend').innerHTML = legend.join('');
 } catch(e){
  console.error('[dhwPreview] ', e);
  card.hidden = true;
 }
}
// Render once at first refresh + every 5 min thereafter. The schedule
// status doesn't move faster than that (per-minute tick, but the
// effWindow only changes at midnight or when weather refreshes).
setTimeout(renderDhwPreview, 1500);
setInterval(renderDhwPreview, 300000);

// Anti-legionella card. Reads from the indoor unit's broadcast of
// FSV3041–3045 (polled by fsvPoller); writes via /api/control/legionella.
// Two states — collapsed (current values + Edit button) and expanded
// (form with Save/Cancel). State held in `legionellaEditing`.
const DAY_NAMES = ['Sunday','Monday','Tuesday','Wednesday','Thursday','Friday','Saturday','Every day'];
let legionellaEditing = false;
// Latest indoor snapshot from refresh(). Stashed so the Edit click
// handler can render the editor immediately without waiting for the
// next /api/live tick (which is suspended while the editor is open).
let latestIndoor = null;

function renderLegionellaCard(d){
 const en  = d.disinfectionEnabled;
 const day = d.disinfectionDay;
 const hr  = d.disinfectionHour;
 const tgt = d.disinfectionTargetC;
 const dur = d.disinfectionDurationMin;
 // Only render once we've seen at least the enable bit — keeps the
 // page tidy if the device hasn't broadcast yet (fresh boot etc.).
 if (en == null) return '';
 const dayLbl = (day != null && day >= 0 && day <= 7) ? DAY_NAMES[day] : '—';
 const hrLbl  = (hr  != null && hr  >= 0 && hr  <= 23) ? String(hr).padStart(2,'0') + ':00' : '—';
 const tgtLbl = (tgt != null && !isNaN(tgt)) ? tgt.toFixed(0) + '°C' : '—';
 const durLbl = (dur != null && dur > 0) ? dur + ' min' : '—';
 const statusBadge = en
   ? `<span class='chip ok' style='font-size:.7rem'>ENABLED</span>`
   : `<span class='chip muted' style='font-size:.7rem'>DISABLED</span>`;
 // dayOpts is recomputed inside the editor block (where dayVal lives)
 // so it picks up the live-input fallback. Kept here too in case the
 // read-only view ever wants to render a select.

 if (!legionellaEditing) {
  return `<div class='card'>
   <div class='card-title'>
    <span><svg class='ico'><use href='/icons.svg#alert'/></svg> Anti-legionella</span>
    ${statusBadge}
   </div>
   <p style='color:var(--text-2);font-size:.86rem;margin:0 0 .6rem'>
    Once-weekly disinfection cycle — heats the tank hot enough to kill legionella bacteria.
   </p>
   <div class='row'><span class='label'>When</span><span class='value'>${dayLbl}, ${hrLbl} · ${durLbl}</span></div>
   <div class='row'><span class='label'>Target</span><span class='value'>${tgtLbl}</span></div>
   <div style='margin-top:.7rem;display:flex;justify-content:flex-end'>
    <button class='settings-link' id='legionellaEdit' type='button' style='margin-left:0'>
     <svg class='ico'><use href='/icons.svg#settings'/></svg>Edit
    </button>
   </div>
  </div>`;
 }

 // Expanded editor. Belt-and-braces against the inputs-reset-mid-edit
 // bug: if the editor is already in the DOM, prefer the live <input>
 // values over the device snapshot. That way ANY re-render (refresh
 // tick, mode-picker click, future paths) preserves what the user has
 // typed. Falls back to device snapshot, then sensible defaults.
 const liveEn   = $('lcEn');
 const liveDay  = $('lcDay');
 const liveHr   = $('lcHour');
 const liveTgt  = $('lcTgt');
 const liveDur  = $('lcDur');
 const enVal    = liveEn  ? liveEn.checked        : !!en;
 const tgtVal   = liveTgt ? liveTgt.value         : ((tgt != null && !isNaN(tgt)) ? tgt.toFixed(0) : '65');
 const durVal   = liveDur ? liveDur.value         : ((dur != null && dur > 0) ? dur : 60);
 const hrVal    = liveHr  ? liveHr.value          : ((hr  != null && hr  >= 0) ? hr  : 4);
 const dayVal   = liveDay ? parseInt(liveDay.value, 10) : ((day != null && day >= 0) ? day : 6);
 const dayOpts  = DAY_NAMES.map((n, i) =>
   `<option value='${i}' ${dayVal===i?'selected':''}>${n}</option>`).join('');
 return `<div class='card'>
  <div class='card-title'>
   <span><svg class='ico'><use href='/icons.svg#alert'/></svg> Anti-legionella · edit</span>
  </div>
  <div class='callout warn' style='font-size:.78rem;margin:.1rem 0 .9rem'>
   These settings normally live behind the wired remote's installer
   PIN. HeatSync writes them directly on the bus. Stay inside the
   suggested ranges; 60 °C for 30 min is the WHO guidance.
  </div>
  <label class='toggle' style='margin-bottom:.7rem'>
   <input type='checkbox' id='lcEn' ${enVal?'checked':''}>
   <span class='sw'></span>
   <span style='font-size:.95rem;font-weight:500;display:inline-flex;align-items:center;gap:.45rem'>
    <svg class='ico' style='color:var(--text-2)'><use href='/icons.svg#flame'/></svg>
    Enable disinfection cycle
   </span>
  </label>
  <div style='display:grid;grid-template-columns:1fr 1fr;gap:.55rem'>
   <label style='display:flex;flex-direction:column;gap:.2rem;font-size:.82rem;color:var(--text-2);grid-column:1/-1'>
    Day
    <select id='lcDay' style='margin-top:0'>${dayOpts}</select>
   </label>
   <label style='display:flex;flex-direction:column;gap:.2rem;font-size:.82rem;color:var(--text-2)'>
    Hour (0–23)
    <input type='number' inputmode='decimal' id='lcHour' min='0' max='23' step='1' value='${hrVal}'>
   </label>
   <label style='display:flex;flex-direction:column;gap:.2rem;font-size:.82rem;color:var(--text-2)'>
    Duration (min)
    <input type='number' inputmode='decimal' id='lcDur' min='5' max='60' step='1' value='${durVal}'>
   </label>
   <label style='display:flex;flex-direction:column;gap:.2rem;font-size:.82rem;color:var(--text-2);grid-column:1/-1'>
    Target (°C, 50–70)
    <input type='number' inputmode='decimal' id='lcTgt' min='50' max='70' step='1' value='${tgtVal}'>
   </label>
  </div>
  <div style='display:flex;justify-content:flex-end;gap:.5rem;margin-top:.85rem;align-items:center'>
   <span id='lcStatus' role='status' aria-live='polite' style='font-size:.82rem;color:var(--text-3);flex:1'></span>
   <button class='btn' id='legionellaCancel' type='button' style='background:transparent;border:1px solid var(--border);color:var(--text-2);padding:.45rem .85rem;font-size:.85rem'>Cancel</button>
   <button class='btn primary sm' id='legionellaSave' type='button'>Save</button>
  </div>
 </div>`;
}

// Event delegation — Edit / Cancel / Save buttons on the legionella
// card. The card markup re-renders on every refresh() tick, so we
// can't bind a handler once. Delegated click is simpler than
// re-binding after each render.
document.addEventListener('click', async (ev) => {
 if (ev.target.closest('#legionellaEdit')) {
  legionellaEditing = true;
  // refresh() now bails when legionellaEditing is true, so draw the
  // editor explicitly using the latest snapshot we've already cached.
  if (latestIndoor) render(latestIndoor);
  return;
 }
 if (ev.target.closest('#legionellaCancel')) {
  legionellaEditing = false;
  refresh();
  return;
 }
 const saveBtn = ev.target.closest('#legionellaSave');
 if (!saveBtn) return;
 const status = $('lcStatus');
 const fd = new FormData();
 fd.append('enabled',     $('lcEn').checked ? '1' : '0');
 fd.append('day',         $('lcDay').value);
 fd.append('hour',        $('lcHour').value);
 fd.append('durationMin', $('lcDur').value);
 fd.append('targetC',     $('lcTgt').value);
 status.textContent = 'Saving…';
 saveBtn.disabled = true;
 try {
  const r = await fetch('/api/control/legionella', {method:'POST', body: fd});
  const j = await r.json();
  if (!j.ok) throw new Error(j.error || 'save failed');
  status.textContent = 'Saved — re-reading from bus…';
  // Wait a couple of seconds so the bus echoes back the new values
  // before we collapse the editor and show them.
  setTimeout(() => { legionellaEditing = false; refresh(); }, 2200);
 } catch(e){
  status.textContent = 'Failed: ' + e.message;
  saveBtn.disabled = false;
 }
});

function render(d){
 const known = d.dhwPower===true || d.dhwPower===false;
 const on = (dhwToggleHold!=null && Date.now() < dhwToggleHoldUntil) ? dhwToggleHold : (d.dhwPower===true);
 const heating = on && d.tankTemp!=null && d.dhwTarget!=null && d.tankTemp < d.dhwTarget - 0.5;
 const tgt = d.dhwTarget!=null ? `${Math.round(d.dhwTarget)}°` : '—';
 const stateWord = !known ? '—' : !on ? 'Off' : heating ? `Heating to ${tgt}` : 'Idle';
 const tankNow = d.tankTemp!=null ? ` <span style='color:var(--text-3);font-weight:400'>· ${d.tankTemp.toFixed(1)} °C now</span>` : '';
 $('detailState').innerHTML = stateWord + tankNow;

 const dhwHoldActive = dhwTargetHold!=null && Date.now() < dhwTargetHoldUntil;
 const live = dhwHoldActive ? dhwTargetHold : d.dhwTarget;
 const targetVal = (live!=null && !isNaN(live)) ? Math.round(live) : null;
 const slider = renderTargetSlider({control:'dhw-target', min:30, max:65, step:1, value:targetVal, unit:'°C'});

 const power = `<button class='power-btn ${on?"on":""}' data-dhw-toggle aria-label='Toggle hot water' ${known?"":"disabled"}><svg class='ico ico-lg'><use href='/icons.svg#power'/></svg></button>`;

 const modeKey = (d.dhwMode||'').toLowerCase();
 const active = activeMode('dhw-mode', modeKey);
 const opts = [['eco','Eco'],['standard','Standard'],['power','Power'],['force','Force']];
 const seg = opts.map(([k,l]) => {
  const isActive = k === active;
  return `<button class='${isActive?"active":""}' role='radio' aria-checked='${isActive}' tabindex='${isActive?"0":"-1"}' data-val='${k}'>${l}</button>`;
 }).join('');

 const c = configCache || {};
 const en = !!c.dhwSchedEnabled;
 const windowsLabel = tariffWindowsText();

 const bd = c.boostDhwActive ? `Boost · ${Math.max(0, Math.round((c.boostDhwUntilEpoch*1000 - Date.now())/60000))} min left` : '+5°C for 1 h';
 const boostBtn = `<button class='boost-btn ${c.boostDhwActive?"active":""}' id='dhwBoostBtn' type='button' ${c.boostDhwActive?"disabled":""}>${bd}</button>`;
 $('main').innerHTML = `
  <div class='card hero-card ${heating?"active":""}'>
   <div class='detail-power-row'>
    <div class='hero-section-label' style='margin-bottom:0'>Set temperature</div>
    ${power}
   </div>
   <div class='hero-section'>
    ${slider}
    ${boostBtn}
   </div>
  </div>

  <div class='card'>
   <div class='card-title'>Mode</div>
   <div class='seg' data-seg='dhw-mode' role='radiogroup' aria-label='Hot water mode'>${seg}</div>
   <p style='color:var(--text-3);font-size:.78rem;margin:.4rem 0 0'>
    <strong>Eco</strong> — heat pump only · <strong>Standard</strong> — balanced ·
    <strong>Power</strong> — fast · <strong>Force</strong> — backup heater on demand.
   </p>
  </div>

  ${renderLegionellaCard(d)}

  <div class='card'>
   <div class='card-title'>Schedule</div>
   <p style='color:var(--text-2);font-size:.86rem;margin:0 0 .6rem'>
    Heat the tank fully during a "preferred" window. Outside it, only kick
    in if the tank drops below the hard limit, then top up to the mid target.
   </p>
   <label class='toggle' style='margin-bottom:.7rem'>
    <input type='checkbox' id='msEn' ${en?'checked':''}>
    <span class='sw'></span>
    <span style='font-size:.95rem;font-weight:500;display:inline-flex;align-items:center;gap:.45rem'>
     <svg class='ico' style='color:var(--text-2)'><use href='/icons.svg#calendar'/></svg>
     Enable schedule
    </span>
   </label>
   <div style='font-size:.82rem;color:var(--text-2);margin:.4rem 0 .35rem'>What counts as the preferred window?</div>
   <style>
    .ms-mode{display:flex;align-items:flex-start;gap:.5rem;padding:.6rem .7rem;
      border:1px solid var(--border);border-radius:8px;cursor:pointer;
      background:transparent;transition:background .12s,border-color .12s}
    .ms-mode:has(input:checked){background:rgba(34,211,238,.10);
      border-color:rgba(34,211,238,.35)}
    .ms-mode strong{font-size:.88rem;display:block;color:var(--text)}
    /* iOS / dark-mode browsers render the inner radio dot too faint to
       see. accent-color tints both the ring and the dot to our cyan;
       width/height ensures a tappable target. */
    .ms-mode input[type=radio]{accent-color:var(--accent);
      width:1.05rem;height:1.05rem;flex-shrink:0;margin:.05rem 0 0}
   </style>
   <div style='display:flex;flex-direction:column;gap:.4rem;margin-bottom:.7rem'>
    <label class='ms-mode'>
     <input type='radio' name='msMode' value='0' ${(c.dhwSchedMode||0)==0?'checked':''}>
     <span>
      <strong>£ Tariff windows</strong>
      <span style='color:var(--text-3);font-size:.78rem'>Off-peak hours · ${windowsLabel}</span>
     </span>
    </label>
    <label class='ms-mode'>
     <input type='radio' name='msMode' value='1' ${(c.dhwSchedMode||0)==1?'checked':''}>
     <span>
      <strong>Greenest grid hours</strong>
      <span style='color:var(--text-3);font-size:.78rem'>Lowest-carbon 3 h window each day</span>
     </span>
    </label>
    <label class='ms-mode'>
     <input type='radio' name='msMode' value='2' ${(c.dhwSchedMode||0)==2?'checked':''}>
     <span>
      <strong>Warmest outdoor air</strong>
      <span style='color:var(--text-3);font-size:.78rem'>Hottest hour of the day · best COP</span>
     </span>
    </label>
    <label class='ms-mode'>
     <input type='radio' name='msMode' value='3' ${(c.dhwSchedMode||0)==3?'checked':''}>
     <span>
      <strong>£ Cheapest <em>and</em> warmest</strong>
      <span style='color:var(--text-3);font-size:.78rem'>Warmest off-peak hour · best COP × tariff</span>
     </span>
    </label>
    <label class='ms-mode'>
     <input type='radio' name='msMode' value='4' ${(c.dhwSchedMode||0)==4?'checked':''}>
     <span>
      <strong>£ Cheapest half-hour (Agile)</strong>
      <span style='color:var(--text-3);font-size:.78rem'>Cheapest contiguous slots from live Agile prices</span>
     </span>
    </label>
   </div>
   <div style='display:grid;grid-template-columns:1fr 1fr;gap:.55rem'>
    <label style='display:flex;flex-direction:column;gap:.2rem;font-size:.82rem;color:var(--text-2)'>
     Full target (°C)
     <input type='number' inputmode='decimal' id='msFull' min='30' max='65' step='1' value='${c.dhwSchedFullTarget||55}'>
    </label>
    <label style='display:flex;flex-direction:column;gap:.2rem;font-size:.82rem;color:var(--text-2)'>
     Mid target (°C)
     <input type='number' inputmode='decimal' id='msMid' min='30' max='65' step='1' value='${c.dhwSchedMidTarget||45}'>
    </label>
    <label style='display:flex;flex-direction:column;gap:.2rem;font-size:.82rem;color:var(--text-2);grid-column:1/-1'>
     Hard limit (°C)
     <input type='number' inputmode='decimal' id='msHard' min='20' max='60' step='1' value='${c.dhwSchedHardLimit||40}'>
    </label>
   </div>
   <div style='display:flex;align-items:center;gap:.8rem;margin-top:.7rem'>
    <button class='btn primary' onclick='saveSchedule()'>Save</button>
    <span id='msStatus' role='status' aria-live='polite' style='font-size:.82rem;color:var(--text-3)'></span>
   </div>
  </div>

  <div class='card' id='dhwPreviewCard' hidden>
   <div class='card-title'>Next 24 hours</div>
   <div id='dhwPreviewBody'></div>
   <div id='dhwPreviewLegend' style='display:flex;gap:1rem;font-size:.74rem;color:var(--text-3);margin-top:.5rem;flex-wrap:wrap;align-items:center'></div>
  </div>

  <a class='install-link' href='/diagnostics'>
   <span><strong>Installer settings</strong> · backup heater, mixing valve, deep FSV</span>
   <svg class='ico'><use href='/icons.svg#arrow-right'/></svg>
  </a>`;
}

// Page-specific live-data refresh — delegates to the shared helper in
// /heatsync.js (UI_HELPERS_JS::refreshIndoorAndRender). legionellaEditing
// is our page-specific lock; renderDhwPreview re-paints the SVG chart
// that render(indoor) blows away on every tick.
async function refresh(){
 await refreshIndoorAndRender({
  extraGuard: () => legionellaEditing,
  render: (indoor) => { latestIndoor = indoor; render(indoor); },
  postRender: renderDhwPreview,
 });
}
// Skeleton placeholder while /api/live + /api/config respond.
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
    server.on("/hot-water",    HTTP_GET, [](){
        if (!requireAuth()) return;
        sendHtml(HOT_WATER_DETAIL_HTML_GZ, HOT_WATER_DETAIL_HTML_GZ_LEN);
    });
    server.on("/hot-water.js", HTTP_GET, [](){
        serveGzippedJs(HOT_WATER_PAGE_JS_GZ, HOT_WATER_PAGE_JS_GZ_LEN);
    });
}

}   // namespace routes::hot_water
