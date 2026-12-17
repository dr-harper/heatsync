// /schedule — weekly heating schedule editor page + its sibling JS.
// Extracted from web_server.cpp as part of Phase C.1 (2026-05-29).

#include "src/web/routes/schedule.h"
#include "src/web/web_helpers.h"
#include "src/web/ui_styles.h"
#include "src/build/web_assets_gz.h"

namespace routes::schedule {

// ─── /schedule — weekly heating schedule editor ───────────────────────────
// Block-based editor. Up to 12 blocks of (days, start, end, target).
// Mirrors the structure of /api/schedule/heating exactly so save is a
// straightforward POST of every block's fields.
static const char SCHEDULE_HTML[] PROGMEM =
    UI_HEAD("Schedule — HeatSync")
    R"H(<body><div class='app'>
)H"
    UI_BRAND_NAV
    R"H(

<a href='/heating' class='back-link'><svg class='ico'><use href='/icons.svg#arrow-left'/></svg> Heating</a>

<h1 class='detail-title'>Heating schedule</h1>
<p class='detail-sub'>Hold a target room temperature at specific times of the week. Up to 12 blocks. The default takes over when no block applies.</p>

<div class='card'>
 <div style='display:flex;align-items:center;justify-content:space-between;gap:1rem'>
  <span style='font-size:.95rem;font-weight:500'>Enable schedule</span>
  <label class='toggle'><input type='checkbox' id='schedEnable'><span class='sw'></span></label>
 </div>
 <hr style='border:0;border-top:1px solid var(--border);margin:.85rem 0'>
 <label style='display:flex;align-items:center;justify-content:space-between;gap:1rem;font-size:.86rem;color:var(--text-2);font-weight:500'>
  Default temperature
  <span style='display:inline-flex;align-items:center;gap:.4rem'>
   <input type='number' inputmode='decimal' id='schedDefaultC' min='5' max='32' step='0.5' style='width:5.2rem;margin:0;text-align:right'>
   <span style='color:var(--text-3)'>°C</span>
  </span>
 </label>
 <p style='color:var(--text-3);font-size:.78rem;margin:.35rem 0 0'>
  Applied whenever no enabled block matches the current time.
 </p>
</div>

<div class='card'>
 <div class='card-title'>
  <span>Week at a glance</span>
  <span class='chip muted' id='hmRange' style='font-size:.7rem'>—</span>
 </div>
 <p style='color:var(--text-3);font-size:.78rem;margin:0 0 .65rem'>
  Each cell is a 30 min slot, coloured by the target temperature
  that would be held at that time. Hover for the exact value.
 </p>
 <div id='heatmap' class='hm-grid' aria-label='Heating schedule heatmap'></div>
 <div class='hm-legend' id='hmLegend' hidden>
  <span class='hm-leg-item'><span class='hm-swatch hm-cool'></span>cooler</span>
  <span class='hm-leg-item'><span class='hm-swatch hm-default'></span>default</span>
  <span class='hm-leg-item'><span class='hm-swatch hm-warm'></span>warmer</span>
  <span style='margin-left:auto;color:var(--text-3);font-size:.75rem'>vertical line = now</span>
 </div>
</div>

<style>
 .hm-grid{
   display:grid;grid-template-columns:2.6rem repeat(48, 1fr);
   gap:1px;background:var(--border);padding:1px;border-radius:6px;
   font-size:.65rem;color:var(--text-3);user-select:none;
   position:relative}
 .hm-grid .hm-corner{background:var(--surface)}
 .hm-grid .hm-hour{background:var(--surface);text-align:center;
   font-variant-numeric:tabular-nums;padding:.18rem 0;line-height:1}
 .hm-grid .hm-day{background:var(--surface);text-align:right;
   padding-right:.35rem;display:flex;align-items:center;justify-content:flex-end;
   font-weight:500;color:var(--text-2)}
 .hm-grid .hm-cell{background:var(--surface);min-height:1.05rem;
   transition:filter .12s,outline .12s}
 .hm-grid .hm-cell:hover{filter:brightness(1.4);outline:1px solid var(--accent);
   outline-offset:-1px;z-index:2;position:relative}
 .hm-grid .hm-cell.hm-default{background:rgba(148,163,184,.18)}
 .hm-grid .hm-cell.hm-now{box-shadow:inset 0 0 0 1px var(--accent)}
 .hm-grid .hm-now-line{position:absolute;top:1.45rem;bottom:0;
   width:1px;background:var(--accent);pointer-events:none;
   box-shadow:0 0 0 1px rgba(34,211,238,.25);z-index:3}
 .hm-legend{display:flex;align-items:center;gap:.85rem;
   margin-top:.6rem;font-size:.78rem;color:var(--text-2);flex-wrap:wrap}
 .hm-leg-item{display:inline-flex;align-items:center;gap:.35rem}
 .hm-swatch{display:inline-block;width:.9rem;height:.9rem;border-radius:3px}
 .hm-cool{background:rgb(96,165,250)}
 .hm-default{background:rgba(148,163,184,.4)}
 .hm-warm{background:rgb(248,113,113)}
 @media (max-width:540px){
   .hm-grid{grid-template-columns:2rem repeat(48, 1fr);font-size:.58rem}
   .hm-grid .hm-cell{min-height:.85rem}
 }
</style>

<div class='card'>
 <div class='card-title'><span>Blocks</span><span class='chip muted' id='blockCount'>0</span></div>
 <div id='blocksList'></div>
 <div class='btn-row' style='margin-top:.85rem'>
  <button class='btn ghost' id='addBlock' type='button'>+ Add block</button>
 </div>
 <p style='color:var(--text-3);font-size:.75rem;margin:.55rem 0 0'>
  Overlapping blocks resolve top-down — earlier blocks win. Drag to reorder coming later.
 </p>
</div>

<div class='btn-row'>
 <button class='btn primary' id='saveSched' type='button'>Save schedule</button>
</div>
<div class='callout' id='schedStatus' hidden></div>

</div>
<script src='/schedule.js'></script></body></html>)H";

static const char SCHEDULE_PAGE_JS[] PROGMEM = R"JS(
const $=id=>document.getElementById(id);
const DAY_LETTERS = ['M','T','W','T','F','S','S'];

let sched = null;

async function loadSched(){
 try {
  sched = await (await fetch('/api/schedule/heating')).json();
  $('schedEnable').checked = !!sched.enabled;
  $('schedDefaultC').value  = sched.defaultC;
  renderBlocks();
  renderHeatmap();
 } catch(e){ toast('Load failed: ' + e.message, {type:'error'}); }
}

// ─── Heatmap ──────────────────────────────────────────────────────────────
// Renders a 7×48 grid (days × half-hour slots). Each cell is coloured by
// the setpoint that the schedule would hold at that slot — derived by
// running the same block-matching logic the device uses server-side
// (heatSchedBlockMatches): first enabled block whose daysMask + window
// matches wins; otherwise the default temperature. Cells warmer than
// the default tint red, cooler tint blue, default-ish are neutral.
// Vertical line marks the current half-hour. Hover for a tooltip.
function blockMatchesAt(b, dayMonFirst, minute) {
 if (!b.enabled) return false;
 if (!((b.daysMask >> dayMonFirst) & 1)) return false;
 const sM = b.startHour * 60 + b.startMin;
 const eM = b.endHour   * 60 + b.endMin;
 if (sM === eM) return false;     // empty block
 if (sM < eM)   return minute >= sM && minute < eM;
 return minute >= sM || minute < eM;   // wraps midnight
}

function setpointAt(dayMonFirst, minute) {
 if (!sched || !sched.enabled) return sched ? sched.defaultC : NaN;
 for (let i = 0; i < sched.blocks.length; i++) {
  if (blockMatchesAt(sched.blocks[i], dayMonFirst, minute)) {
   return sched.blocks[i].targetC;
  }
 }
 return sched.defaultC;
}

function hmColor(t, def, lo, hi) {
 // Symmetric scale around the default. Within ±0.1° → neutral.
 if (Math.abs(t - def) < 0.1) return 'rgba(148,163,184,.18)';
 if (t > def) {
   const f = Math.min(1, (t - def) / Math.max(0.1, hi - def));
   // warm — interpolate from neutral toward warm red (var(--hot))
   return `rgba(248,113,113,${(0.20 + f * 0.55).toFixed(2)})`;
 } else {
   const f = Math.min(1, (def - t) / Math.max(0.1, def - lo));
   // cool — interpolate from neutral toward cyan/blue
   return `rgba(96,165,250,${(0.20 + f * 0.55).toFixed(2)})`;
 }
}

function renderHeatmap(){
 if (!sched) return;
 const DAYS = ['Mon','Tue','Wed','Thu','Fri','Sat','Sun'];
 const def = +sched.defaultC || 18;
 // Find range across enabled blocks so the colour scale adapts to
 // the actual schedule — a schedule that only varies 18–21 °C still
 // shows visible contrast.
 let lo = def, hi = def, anyEnabled = false;
 sched.blocks.forEach(b => {
   if (b.enabled) { lo = Math.min(lo, b.targetC); hi = Math.max(hi, b.targetC); anyEnabled = true; }
 });
 $('hmLegend').hidden = !anyEnabled;
 $('hmRange').textContent = anyEnabled
   ? `${lo.toFixed(1)}–${hi.toFixed(1)} °C · default ${def.toFixed(1)} °C`
   : `default ${def.toFixed(1)} °C only`;

 const html = [];
 html.push("<div class='hm-corner'></div>");
 for (let h = 0; h < 24; h++) {
   // 30-min cells; only label every 3 hours to avoid clutter.
   const label = (h % 3 === 0) ? String(h).padStart(2,'0') : '';
   html.push(`<div class='hm-hour' style='grid-column:span 2'>${label}</div>`);
 }
 const HH = (m) => String(Math.floor(m/60)).padStart(2,'0') + ':' +
                   String(m%60).padStart(2,'0');
 for (let d = 0; d < 7; d++) {
   html.push(`<div class='hm-day'>${DAYS[d]}</div>`);
   for (let slot = 0; slot < 48; slot++) {
     const minute = slot * 30;
     const t = setpointAt(d, minute);
     const bg = hmColor(t, def, lo, hi);
     const tooltip = `${DAYS[d]} ${HH(minute)} · ${t.toFixed(1)} °C`;
     html.push(`<div class='hm-cell' style='background:${bg}' title='${tooltip}'></div>`);
   }
 }
 $('heatmap').innerHTML = html.join('');

 // Position the "now" vertical line. Grid has 49 columns total
 // (label + 48 slots). The data columns occupy 48 / 49 of the width,
 // starting at the right edge of column 1.
 const now = new Date();
 const minNow = now.getHours() * 60 + now.getMinutes();
 const dataFrac = minNow / (24 * 60);
 // Insert a span across the grid. Position via inline style — left
 // offset = label width + (dataFrac × remaining width).
 const labelW = (window.innerWidth <= 540) ? 2.0 : 2.6;  // rem; matches CSS
 const grid = $('heatmap');
 // Remove existing "now" line if any
 const old = grid.querySelector('.hm-now-line');
 if (old) old.remove();
 const line = document.createElement('div');
 line.className = 'hm-now-line';
 line.style.left = `calc(${labelW}rem + 2px + (100% - ${labelW}rem - 2px) * ${dataFrac.toFixed(4)})`;
 grid.appendChild(line);
}

function renderBlocks(){
 if (!sched) return;
 const enabled = sched.blocks.filter(b => b.enabled);
 $('blockCount').textContent = enabled.length;
 $('blocksList').innerHTML = sched.blocks.map((b, idx) => {
  if (!b.enabled && (b.startHour===0 && b.endHour===0)) return '';   // hide truly empty slots
  const days = DAY_LETTERS.map((d, i) => {
   const on = (b.daysMask >> i) & 1;
   return `<button type='button' class='day-chip ${on?"on":""}' data-block='${idx}' data-day='${i}'>${d}</button>`;
  }).join('');
  const hh = (h, m) => String(h).padStart(2,'0') + ':' + String(m).padStart(2,'0');
  return `<div class='sched-block ${b.enabled?"":"off"}' data-block='${idx}'>
   <div class='sched-block-head'>
    <div class='day-chips'>${days}</div>
    <div style='display:flex;align-items:center;gap:.35rem'>
     <label class='toggle' style='gap:.4rem'>
      <input type='checkbox' data-field='enabled' ${b.enabled?'checked':''}>
      <span class='sw'></span>
     </label>
     <button type='button' class='icon-btn' data-action='delete' aria-label='Delete block'>
      <svg class='ico'><use href='/icons.svg#x'/></svg>
     </button>
    </div>
   </div>
   <div class='sched-block-row'>
    <span class='sched-label'>From</span>
    <input type='time' data-field='start' value='${hh(b.startHour, b.startMin)}'>
    <span class='sched-label'>to</span>
    <input type='time' data-field='end' value='${hh(b.endHour, b.endMin)}'>
   </div>
   <div class='sched-block-row'>
    <span class='sched-label'>Target</span>
    <input type='number' inputmode='decimal' data-field='target' min='14' max='32' step='0.5' value='${b.targetC}'>
    <span style='color:var(--text-3)'>°C</span>
   </div>
  </div>`;
 }).join('') || `<p style='color:var(--text-3);font-size:.88rem;margin:.5rem 0 0'>No blocks yet — tap "+ Add block" below.</p>`;
}

// Day-chip toggle
document.addEventListener('click', (ev) => {
 const chip = ev.target.closest('.day-chip');
 if (!chip || !sched) return;
 const i = parseInt(chip.dataset.block);
 const d = parseInt(chip.dataset.day);
 sched.blocks[i].daysMask ^= (1 << d);
 chip.classList.toggle('on');
});

// Field changes — straight to model.
document.addEventListener('change', (ev) => {
 const wrap = ev.target.closest('.sched-block');
 if (!wrap || !sched) return;
 const i = parseInt(wrap.dataset.block);
 const f = ev.target.dataset.field;
 if (f === 'enabled') {
  sched.blocks[i].enabled = ev.target.checked;
  wrap.classList.toggle('off', !ev.target.checked);
  renderBlocks();   // re-render to recompute count
 } else if (f === 'start' || f === 'end') {
  const [h, m] = ev.target.value.split(':').map(x => parseInt(x, 10));
  if (f === 'start') { sched.blocks[i].startHour = h; sched.blocks[i].startMin = m; }
  else                { sched.blocks[i].endHour   = h; sched.blocks[i].endMin   = m; }
 } else if (f === 'target') {
  sched.blocks[i].targetC = parseFloat(ev.target.value);
 }
 renderHeatmap();
});

// Delete block
document.addEventListener('click', (ev) => {
 const btn = ev.target.closest('[data-action="delete"]');
 if (!btn || !sched) return;
 const wrap = btn.closest('.sched-block');
 const i = parseInt(wrap.dataset.block);
 sched.blocks[i] = { daysMask:0, startHour:0, startMin:0, endHour:0, endMin:0, targetC:17, enabled:false };
 renderBlocks();
 renderHeatmap();
});

// Add block — find the first disabled empty slot.
$('addBlock').addEventListener('click', () => {
 if (!sched) return;
 const free = sched.blocks.findIndex(b => !b.enabled && b.startHour===0 && b.endHour===0);
 if (free === -1) { toast('Block limit reached (12). Delete one first.', {type:'info'}); return; }
 sched.blocks[free] = { daysMask:0x1F, startHour:18, startMin:0, endHour:21, endMin:0, targetC:21, enabled:true };
 renderBlocks();
 renderHeatmap();
});

// Day-chip toggles also drive the heatmap.
document.addEventListener('click', (ev) => {
 const chip = ev.target.closest('.day-chip');
 if (chip) renderHeatmap();
});

// Default temp + schedule enable both affect the heatmap.
$('schedDefaultC').addEventListener('input', () => {
 if (!sched) return;
 const v = parseFloat($('schedDefaultC').value);
 if (!isNaN(v)) { sched.defaultC = v; renderHeatmap(); }
});
$('schedEnable').addEventListener('change', () => {
 if (!sched) return;
 sched.enabled = $('schedEnable').checked;
 renderHeatmap();
});

// Tick the "now" line forward without re-rendering all cells.
setInterval(() => {
 if (sched) renderHeatmap();
}, 60000);

$('saveSched').addEventListener('click', async () => {
 if (!sched) return;
 const fd = new FormData();
 fd.append('enabled',  $('schedEnable').checked ? '1' : '0');
 fd.append('defaultC', $('schedDefaultC').value);
 sched.blocks.forEach((b, i) => {
  fd.append(`b${i}DaysMask`,  b.daysMask);
  fd.append(`b${i}StartHour`, b.startHour);
  fd.append(`b${i}StartMin`,  b.startMin);
  fd.append(`b${i}EndHour`,   b.endHour);
  fd.append(`b${i}EndMin`,    b.endMin);
  fd.append(`b${i}TargetC`,   b.targetC);
  fd.append(`b${i}Enabled`,   b.enabled ? '1' : '0');
 });
 const m = $('schedStatus'); m.hidden = false; m.className = 'callout';
 m.textContent = 'Saving…';
 try {
  const r = await fetch('/api/schedule/heating', {method:'POST', body: fd});
  const j = await r.json();
  if (!j.ok) throw new Error(j.error || 'save failed');
  m.className = 'callout ok';
  m.textContent = 'Saved. The next minute-tick will apply your changes.';
  setTimeout(() => { m.hidden = true; }, 2200);
 } catch(e){
  m.className = 'callout bad';
  m.textContent = 'Failed: ' + e.message;
 }
});

loadSched();
)JS";


void registerRoutes(WebServer &server) {
    server.on("/schedule",    HTTP_GET, [](){
        if (!requireAuth()) return;
        sendHtml(SCHEDULE_HTML_GZ, SCHEDULE_HTML_GZ_LEN);
    });
    server.on("/schedule.js", HTTP_GET, [](){
        serveGzippedJs(SCHEDULE_PAGE_JS_GZ, SCHEDULE_PAGE_JS_GZ_LEN);
    });
}

}   // namespace routes::schedule
