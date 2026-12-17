// /dashboard — DASHBOARD_HTML literal + /dashboard.js asset.
//
// Extracted from web_server.cpp as part of Phase C.1 (2026-05-29).
// "/" stays mounted in web_server.cpp because handleDashboard has
// onboarding-redirect logic that touches cfgPtr — moving it would
// drag a global out for one caller. registerRoutes() here only
// owns the JS asset.
//
// DASHBOARD_HTML lives at GLOBAL namespace scope (not inside
// routes::dashboard) because captive_portal.cpp references it via
// `extern const char DASHBOARD_HTML[] PROGMEM;` — putting it in
// a namespace would mangle the symbol and break that extern.

#include "src/web/routes/dashboard.h"
#include "src/web/web_helpers.h"
#include "src/web/ui_styles.h"       // UI_HEAD / UI_BRAND_NAV / UI_SUBTABS macros
#include "src/build/web_assets_gz.h" // DASHBOARD_PAGE_JS_GZ

// Exported so the captive-portal server can reuse it for its `/demo` route.
// `extern const` gives external linkage — by default C++ const has internal
// linkage, which is why a plain `const char DASHBOARD_HTML[]` won't link
// across translation units.
extern const char DASHBOARD_HTML[] PROGMEM;
const char DASHBOARD_HTML[] PROGMEM =
    UI_HEAD("HeatSync")
    R"H(<body><div class='app'>
)H"
    UI_BRAND_NAV
    R"H(

<!-- Identity + outdoor temp now live in the sticky app bar (#brandSub,
     #appOutside). The dashboard goes straight into the device heroes,
     with a one-line "why" banner above and a trust line below. -->
<div id='whyBanner' class='why-banner' hidden>
 <span class='dot'></span>
 <span id='whyText'>—</span>
 <button class='away-btn' id='awayBtn' type='button'>Away</button>
</div>

<!-- Safe-mode banner. Rendered when /api/status reports safeMode.active.
     Safe mode disables MQTT + bus writes + BLE + fetches, so the rest
     of the dashboard sits empty; without this banner users see 'Connecting'
     forever and blame the WiFi. Explains what's happening + how to
     recover (reboot to try again, or roll back to previous firmware
     from /system if the crash keeps repeating). -->
<div id='safeModeBanner' class='card' role='alert' hidden
     style='border-color:var(--bad);background:linear-gradient(180deg,rgba(248,113,113,0.08),transparent);margin-bottom:1rem'>
 <div style='display:flex;align-items:flex-start;gap:.7rem'>
  <svg class='ico' style='flex-shrink:0;color:var(--bad);margin-top:.15rem'><use href='/icons.svg#alert'/></svg>
  <div style='flex:1'>
   <div style='font-weight:600;color:var(--bad);margin-bottom:.3rem'>Safe mode active</div>
   <p style='margin:0 0 .6rem;font-size:.9rem;color:var(--text-2);line-height:1.45'>
    The device rebooted 3 times in under 60 seconds and entered safe mode to prevent a crash loop.
    Bus writes, MQTT, BLE and background fetches are disabled — that's why the dashboard is empty.
    <br><br>
    <strong>Try a reboot first</strong> — most safe-mode entries clear cleanly on a healthy restart. If it keeps recurring, roll back to the previous firmware from <a href='/system' style='color:var(--accent)'>System</a>.
   </p>
   <div style='display:flex;gap:.55rem;flex-wrap:wrap'>
    <button type='button' id='safeModeRebootBtn' class='btn danger sm'>Reboot now</button>
    <a href='/system' class='btn sm' style='background:transparent;border:1px solid var(--border);color:var(--text-2)'>Open System page →</a>
   </div>
  </div>
 </div>
</div>

<div id='devices'></div>
<div id='billPanel' class='card' hidden style='padding:.9rem 1rem'></div>
<div id='weekPanel' class='week-panel' hidden></div>
<!-- Firmware update banner — visible only when a newer version is
     available than the one we're running. Sat above the room cards
     originally; pushed below them after a UX review flagged that it
     was burying the primary content (current state, controls) below
     the fold on shorter phones. The Update is rarely time-critical;
     the user has all day to install it. -->
<div id='updateBanner' class='card' hidden style='border-color:var(--accent);background:linear-gradient(180deg,rgba(34,211,238,0.06),transparent)'>
 <div style='display:flex;align-items:center;gap:.8rem;flex-wrap:wrap'>
  <svg class='ico' style='color:var(--accent);flex-shrink:0'><use href='/icons.svg#sparkles'/></svg>
  <div style='flex:1;min-width:12rem'>
   <div style='font-weight:600;font-size:.96rem'>Update available — <span id='updateLatest'>—</span></div>
   <div style='color:var(--text-3);font-size:.8rem;margin-top:.15rem'>You're on <span id='updateCurrent'>—</span> · released <span id='updateReleased'>—</span></div>
  </div>
  <a id='updateNotesLink' href='#' target='_blank' style='color:var(--accent);font-size:.85rem;text-decoration:none'>What's new →</a>
  <button class='btn primary' id='updateInstallBtn' type='button' style='padding:.5rem 1rem;font-size:.88rem'>Install</button>
 </div>
 <div id='updateProgress' hidden style='margin-top:.6rem;font-size:.84rem;color:var(--text-2)'>
  Installing — the device will reboot when complete. Don't power-cycle until the new version shows in Settings.
 </div>
 <ul id='updateHighlights' hidden style='margin:.7rem 0 0;padding:0 0 0 1.15rem;color:var(--text-2);font-size:.85rem;line-height:1.45'></ul>
</div>
<div id='weatherPanel' class='card weather-panel' hidden></div>
<div id='carbonPanel' class='card' hidden></div>
<div id='perfPanel' class='card' hidden></div>
<div id='defrostPanel' class='card' hidden></div>
<div id='trustLine' class='trust-line' hidden>
 <svg class='ico' style='color:var(--ok)'><use href='/icons.svg#check'/></svg>
 <span id='trustText'>System healthy</span>
 <span id='trustExtra' class='trust-extra'></span>
</div>

<div id='emptyState' class='card' hidden>
 <div class='card-title'>No devices yet</div>
 <p style='color:var(--text-2);font-size:.9rem;margin:0'>
  HeatSync hasn't seen any traffic on the bus yet. Check the wiring (F1/F2 on the indoor unit) — polarity is forgiving on most Samsung units.
  Once packets start flowing this page will populate automatically.
 </p>
</div>

</div>
<script src='/dashboard.js'></script>
</body></html>)H";

static const char DASHBOARD_PAGE_JS[] PROGMEM = R"JS(
const $=id=>document.getElementById(id);
const fmt=(v,unit,d=1)=>v==null||(typeof v==='number'&&isNaN(v))?'—':`${(+v).toFixed(d)}${unit||''}`;
const fmtInt=v=>v==null?'—':v.toString();
const titlecase=s=>s? s[0].toUpperCase()+s.slice(1).replace('_',' '):'—';
const oduModeLabel=v=>({0:'standby',1:'cooling',2:'heating',3:'dhw',4:'defrost'}[v])||('mode '+v);
const heatCoolLabel=v=>({0:'cool',1:'heat'}[v])||('state '+v);

// ─── In-tab history (sessionStorage-backed) ─────────────────────────────
// Rolling buffer per metric, ~24 min at 2 s polling. Saved every 30 s so a
// refresh doesn't wipe it. Closing the tab is the natural "clear".
// 2026-06-16: at page load we also bootstrap from /api/history (PSRAM-
// backed time-series on the device) so the spark charts have an HOUR
// of context immediately, not just the most-recent 24 min of polling.
const HIST_MAX = 720;
const history = {};
(function loadHistory(){
 try {
  const stored = sessionStorage.getItem('hs.history');
  if (stored) Object.assign(history, JSON.parse(stored));
 } catch(e){}
})();

// Decode /api/history binary wire format:
//   header (10 B) : 'HSHIST00' + u16_be record_count
//   records (8 B) : i32_be timestamp_sec + i32_be value_scaled (×100)
// Returns [[tsMs, value], ...] with tsMs converted from seconds-since-boot
// to ms-epoch using the provided `bootEpochMs` anchor.
async function fetchHistoryBin(metric, sinceSec, res, bootEpochMs){
 const url = `/api/history?metric=${encodeURIComponent(metric)}`
   + (sinceSec ? `&since=${sinceSec}` : '')
   + (res      ? `&res=${res}`        : '');
 const r = await fetch(url);
 if (!r.ok) return [];
 const buf = await r.arrayBuffer();
 if (buf.byteLength < 10) return [];
 const dv = new DataView(buf);
 // Magic check
 const sig = String.fromCharCode(...new Uint8Array(buf, 0, 8));
 if (sig !== 'HSHIST00') return [];
 const n = dv.getUint16(8, false /*BE*/);
 const out = [];
 for (let i = 0; i < n; i++) {
  const off = 10 + i*8;
  const tsSec = dv.getUint32(off, false);
  const val   = dv.getInt32(off + 4, false);
  // value scale: 100. Sentinel INT32_MIN means "no data" (skip).
  if (val === -0x80000000) continue;
  out.push([bootEpochMs + tsSec*1000, val / 100]);
 }
 return out;
}

// Bootstrap the in-page `history` dict from the device's PSRAM ring
// at page-load. Pulls the last hour at second resolution for each
// metric used by a spark() somewhere on the dashboard. Each metric's
// chart effectively gets 1 hour of pre-existing context the moment
// the page renders, instead of building up gradually from /api/live.
async function bootstrapHistoryFromPsram(){
 try {
  // Anchor sample timestamps (seconds-since-boot on device) to ms-epoch
  // for the client. /api/diagnose exposes system.uptimeSec; one fetch
  // gives us everything we need.
  const diag = await (await fetch('/api/diagnose')).json();
  const uptimeSec = (diag && diag.system && diag.system.uptimeSec) || 0;
  if (!uptimeSec) return;
  const bootEpochMs = Date.now() - uptimeSec*1000;
  // Last hour, second-resolution (3600 records each).
  const metrics = ['outdoorTemp','roomTemp','tankTemp','flowActual',
                   'flowTarget','currentA','powerW','compFreq'];
  for (const m of metrics) {
   const rows = await fetchHistoryBin(m, 0, 'sec', bootEpochMs);
   if (!rows.length) continue;
   // Merge with existing history (sessionStorage may already have some).
   // Strategy: replace if the existing buffer has fewer samples.
   const existing = history[m] || [];
   if (rows.length > existing.length) history[m] = rows.slice(-HIST_MAX);
  }
  saveHistory();
 } catch(e){
  console.warn('history bootstrap failed:', e);
 }
}
// Fire after load — non-blocking, charts will redraw on the next refresh().
deferOnLoad(bootstrapHistoryFromPsram, 1200);

// 2026-06-16 perf helpers ───────────────────────────────────────
// deferOnLoad(fn, ms): defer the initial call of a refreshXxx() to
// after window.load + ms. Used for non-critical-path data fetches
// (weather, carbon, cost, energy chart, update-check) so they don't
// compete with /api/live + /api/config + /dashboard.js for ESP32 CPU
// during the visible paint window. Subsequent setInterval calls run
// at their normal cadence.
function deferOnLoad(fn, ms){
 const start = () => setTimeout(fn, ms || 0);
 if (document.readyState === 'complete') start();
 else window.addEventListener('load', start, { once: true });
}
// pollWhenVisible(fn, intervalMs): wraps setInterval with a
// document.hidden gate, so the ESP32 isn't hammered while the user
// is on another tab. Also wires a visibilitychange listener that
// fires fn() once when the tab becomes visible again, so the
// dashboard catches up instantly instead of waiting for the next
// tick. Returns the interval id (for parity with setInterval).
function pollWhenVisible(fn, intervalMs){
 const tick = () => { if (!document.hidden) fn(); };
 document.addEventListener('visibilitychange', () => {
  if (!document.hidden) fn();
 });
 return setInterval(tick, intervalMs);
}
let saveT = null;
function saveHistory(){
 if (saveT) return;
 saveT = setTimeout(() => {
  saveT = null;
  try { sessionStorage.setItem('hs.history', JSON.stringify(history)); }
  catch(e){ /* quota / private mode — fail silently */ }
 }, 30000);
}
function pushSample(key, v){
 if (v == null || (typeof v === 'number' && isNaN(v))) return;
 const arr = history[key] || (history[key] = []);
 arr.push([Date.now(), +v]);
 if (arr.length > HIST_MAX) arr.shift();
}
function spark(key, opts){
 const arr = history[key];
 if (!arr || arr.length < 3) return '';
 opts = opts || {};
 const w = 360, h = opts.h || 32, pad = 3;
 const vs = arr.map(s => s[1]);
 let lo = Math.min(...vs), hi = Math.max(...vs);
 if (opts.overlay) {
  const arr2 = history[opts.overlay];
  if (arr2 && arr2.length) {
   for (const s of arr2) { lo = Math.min(lo, s[1]); hi = Math.max(hi, s[1]); }
  }
 }
 const range = (hi - lo) || 1;
 const t0 = arr[0][0], tN = arr[arr.length - 1][0];
 const tSpan = (tN - t0) || 1;
 const toXY = (s) => {
  const x = pad + ((s[0] - t0) / tSpan) * (w - 2*pad);
  const y = h - pad - ((s[1] - lo) / range) * (h - 2*pad);
  return [x, y];
 };
 const dPath = arr => 'M' + arr.map(s => toXY(s).map(n => n.toFixed(1)).join(',')).join(' L');
 const baseColor = opts.color || 'var(--accent)';
 const muted = 'rgba(163,163,163,.45)';
 let svg = `<svg class='spark' viewBox='0 0 ${w} ${h}' preserveAspectRatio='none'>`;
 if (opts.overlay && history[opts.overlay] && history[opts.overlay].length > 1) {
  svg += `<path d='${dPath(history[opts.overlay])}' fill='none' stroke='${muted}' stroke-width='1.2' stroke-dasharray='3 3'/>`;
 }
 svg += `<path d='${dPath(arr)}' fill='none' stroke='${baseColor}' stroke-width='1.6' stroke-linecap='round' stroke-linejoin='round'/>`;
 // Tiny annotation: span + last + min/max
 const minutes = Math.round(tSpan / 60000);
 const lastV = arr[arr.length-1][1];
 svg += `</svg>`;
 svg += `<div class='spark-meta'><span>${minutes}m</span>`;
 svg += `<span>min ${lo.toFixed(1)} · max ${hi.toFixed(1)}</span></div>`;
 return `<div class='spark-wrap'>${svg}</div>`;
}

// ─── Animated number tween ───────────────────────────────────────────────
const tweenState={};
function tweenNumber(id, target, decimals=1, suffix='°'){
 const el=document.getElementById(id);
 if(!el) return;
 if(target==null||isNaN(target)){ el.innerHTML='—'; tweenState[id]=null; return; }
 const start = tweenState[id] ?? target;
 if(Math.abs(start-target) < 0.05){
  el.innerHTML = target.toFixed(decimals) + (suffix?`<span class='deg'>${suffix}</span>`:'');
  tweenState[id] = target;
  return;
 }
 const dur = 700, t0 = performance.now();
 const step = (t) => {
  const k = Math.min(1, (t-t0)/dur);
  const ease = 1 - Math.pow(1-k, 3);
  const v = start + (target-start)*ease;
  tweenState[id] = v;
  el.innerHTML = v.toFixed(decimals) + (suffix?`<span class='deg'>${suffix}</span>`:'');
  if (k < 1) requestAnimationFrame(step);
 };
 requestAnimationFrame(step);
}

// ─── Change-pulse: brief coral glow when a key value updates ────────────
const lastVals={};
function pulseIfChanged(id, value){
 const prev = lastVals[id];
 lastVals[id] = value;
 if (prev !== undefined && prev !== value){
  const el = document.getElementById(id);
  if (el){ el.classList.remove('pulsed'); void el.offsetWidth; el.classList.add('pulsed'); }
 }
}

// ─── Hero dial geometry ──────────────────────────────────────────────────
// 270° arc, opening at the bottom — start at 7:30, sweep CW to 4:30.
// Path math: clock-angle (0=12 o'clock, CW). 225° = bottom-left, 135° = bottom-right.
const DIAL_R = 110, DIAL_CX = 140, DIAL_CY = 140;
const ARC_START_CLOCK = 225, ARC_SWEEP_DEG = 270;
const TEMP_MIN = 14, TEMP_MAX = 28;
const ARC_LENGTH = 2 * Math.PI * DIAL_R * (ARC_SWEEP_DEG / 360);

function clockToXY(deg){
 const r = (deg - 90) * Math.PI / 180;  // clock 0° (top) → SVG -90°
 return [DIAL_CX + DIAL_R * Math.cos(r), DIAL_CY + DIAL_R * Math.sin(r)];
}
function arcPath(){
 const [sx, sy] = clockToXY(ARC_START_CLOCK);
 const [ex, ey] = clockToXY(ARC_START_CLOCK + ARC_SWEEP_DEG);
 return `M ${sx} ${sy} A ${DIAL_R} ${DIAL_R} 0 1 1 ${ex} ${ey}`;
}
function tempToArcPct(t){
 if (t==null||isNaN(t)) return 0;
 const p = (t - TEMP_MIN) / (TEMP_MAX - TEMP_MIN);
 return Math.max(0, Math.min(1, p));
}
function tempToMarker(t){
 const pct = tempToArcPct(t);
 const clock = ARC_START_CLOCK + pct * ARC_SWEEP_DEG;
 return clockToXY(clock);
}
function modeLabel(m){
 return ({heat:'Heating',cool:'Cooling',auto:'Auto',dry:'Dry',fan_only:'Fan',off:'Off'})[m] || titlecase(m);
}
function setBodyMode(d){
 let m='idle';
 if (d.power===false || d.mode==='off') m='idle';
 else if (d.mode==='heat' || d.mode==='auto') m=d.mode;
 else if (d.mode==='cool' || d.mode==='dry') m='cool';
 document.body.dataset.mode = m;
}

function heroBlock(d){
 const arcD = arcPath();
 return `<div class='card dial-card' id='heroCard'>
  <div class='dial-head'>
   <span>${d.name} <span class='addr'>· ${d.address}</span></span>
   <span>${d.power===true ? 'on' : d.power===false ? 'off' : '—'}</span>
  </div>
  <div class='dial-wrap'>
   <svg class='dial-svg' viewBox='0 0 280 280'>
    <path class='dial-bg' d='${arcD}'/>
    <path class='dial-arc' id='heroArc' d='${arcD}'
          stroke-dasharray='0 ${ARC_LENGTH.toFixed(1)}'/>
    <circle class='dial-target-mark' id='heroTargetMark' cx='140' cy='250' r='6'/>
   </svg>
   <div class='dial-center'>
    <div class='dial-temp' id='heroTemp'>—</div>
    <div class='dial-target-text'>
     <span class='arrow'>→</span> target <span id='heroTarget'>—</span>
    </div>
    <div class='dial-modeline' id='heroModeline'></div>
   </div>
  </div>
  <div class='dial-row'>
   <div><span class='k'>Flow</span> <span class='v' id='heroFlow'>—</span></div>
   <div><span class='k'>Tank</span> <span class='v' id='heroTank'>—</span></div>
  </div>
  ${d.errorCode!=null && d.errorCode!==0 ? `<div class='callout bad' style='margin-top:.85rem'>Fault E${d.errorCode}${d.errorDescription ? ` — ${d.errorDescription}` : ''}</div>` : ''}
 </div>`;
}

function updateHero(d){
 setBodyMode(d);
 // animated room temp
 tweenNumber('heroTemp', d.roomTemp, 1, '°');
 // target text + marker
 const tgt = $('heroTarget');
 if (tgt) tgt.textContent = (d.targetTemp!=null && !isNaN(d.targetTemp)) ? d.targetTemp.toFixed(1)+'°' : '—';
 const arc = $('heroArc');
 if (arc){
  const pct = tempToArcPct(d.roomTemp);
  const lit = pct * ARC_LENGTH;
  arc.setAttribute('stroke-dasharray', `${lit.toFixed(1)} ${(ARC_LENGTH - lit).toFixed(1)}`);
 }
 const mk = $('heroTargetMark');
 if (mk && d.targetTemp!=null){
  const [x,y] = tempToMarker(d.targetTemp);
  mk.setAttribute('cx', x.toFixed(1));
  mk.setAttribute('cy', y.toFixed(1));
 }
 // mode line
 const ml = $('heroModeline');
 if (ml){
  const chips = [];
  if (d.mode) chips.push(`<span class='chip'>${modeLabel(d.mode)}</span>`);
  if (d.fan && d.fan!=='unknown') chips.push(`<span class='chip muted'>fan · ${d.fan}</span>`);
  if (d.humidity!=null && !isNaN(d.humidity)) chips.push(`<span class='chip muted'>${Math.round(d.humidity)}% RH</span>`);
  if (d.altMode!=null && d.altMode > 0) chips.push(`<span class='chip muted'>preset ${d.altMode}</span>`);
  if (d.waterLawOffset!=null && !isNaN(d.waterLawOffset)) {
   const sign = d.waterLawOffset >= 0 ? '+' : '';
   chips.push(`<span class='chip'>curve ${sign}${d.waterLawOffset.toFixed(1)}°</span>`);
  }
  ml.innerHTML = chips.join('');
 }
 // row stats
 const flow = $('heroFlow');
 if (flow) flow.textContent = (d.flowActual!=null && !isNaN(d.flowActual)) ? d.flowActual.toFixed(1)+' °C' : '—';
 const tank = $('heroTank');
 if (tank) tank.textContent = (d.tankTemp!=null && !isNaN(d.tankTemp)) ? d.tankTemp.toFixed(1)+' °C' : '—';
 // pulses
 pulseIfChanged('heroTemp', d.roomTemp);
 pulseIfChanged('heroFlow', d.flowActual);
 pulseIfChanged('heroTank', d.tankTemp);
}

function row(label, value, klass){
 const c=klass?` class='value ${klass}'`:" class='value'";
 return `<div class='row'><span class='label'>${label}</span><span${c}>${value}</span></div>`;
}
function pillStatus(state, label){
 return `<span class='status'><span class='dot ${state}'></span><span>${label}</span></span>`;
}
// Segmented-control renderer. `kind` matches the API route slug
// (e.g. 'dhw-mode' → POST /api/control/dhw-mode). `active` is the
// currently-active key, `opts` is [{k,label}, ...].
const SEG_LABELS = { 'dhw-mode': 'Hot water mode', 'heating-mode': 'Heating mode', 'ms-mode': 'Whole-home mode' };
function seg(kind, active, opts){
 const label = SEG_LABELS[kind] || kind;
 return `<div class='seg' data-seg='${kind}' role='radiogroup' aria-label='${label}'>` +
  opts.map(o => {
   const isActive = active === o.k;
   return `<button role='radio' aria-checked='${isActive}' tabindex='${isActive?"0":"-1"}' data-val='${o.k}' class='${isActive?"active":""}'>${o.label}</button>`;
  }).join('') +
 `</div>`;
}
// Optimistic-hold: same trick as dhwToggleHold but per-segment, so
// re-renders don't snap the active button back to the stale bus value
// before the heat pump's broadcast catches up.
const modeHold = {};        // kind → key
const modeHoldUntil = {};   // kind → ms
function activeMode(kind, fallback){
 if (modeHold[kind] && Date.now() < (modeHoldUntil[kind]||0)) return modeHold[kind];
 return fallback;
}

// Live load-comp status (polled separately from /api/live so we don't
// bloat the per-device payload). Held in a module-level cache the
// heatingBlock renderer reads each tick.
let loadCompCache = null;
async function refreshLoadCompCache(){
 try { loadCompCache = await (await fetch('/api/load-comp/status')).json(); } catch(e){}
}

// /api/config cache — single fetch, refreshed when modals save. Drives
// zoneLabelCache, the active-automation hint on the heating hero, and
// the schedule summary on the DHW hero.
let configCache = null, zoneLabelCache = 'Living room';
async function refreshConfigCache(){
 try {
  configCache = await (await fetch('/api/config')).json();
  if (configCache && configCache.zoneLabel && configCache.zoneLabel.length) {
   zoneLabelCache = configCache.zoneLabel;
  }
 } catch(e){}
}
// Kept on-load — refreshConfigCache is on the critical path because
// the tariff window math reads from configCache.
refreshConfigCache();
pollWhenVisible(refreshConfigCache, 60000);

// Local hour (0-23) for "is the off-peak window active right now"
// checks. We're trusting the browser's clock here — bus-side decisions
// still use the ESP's NTP-synced time.
function hourNow(){ return new Date().getHours(); }

// Tariff-window helpers — all features that ask "is it off-peak right
// now?" funnel through these so multi-window support lights up across
// home page, detail pages, modals, and HA-cookbook scrapers at once.
// Tariff helpers live in ui_demo.cpp (UI_DEMO_JS) as window.* globals
// so all pages share one copy. Local wrappers pass our own configCache.
function tariffWindows()    { return window.tariffWindowsOf(configCache); }
function tariffWindowsText(){ return window.tariffWindowsTextOf(configCache); }
function activeTariffWindow(h){ return window.activeTariffWindowOf(configCache, h); }

// Whole-card tap on a hero navigates to its detail page. We listen for
// clicks on [data-hero-link] but ignore clicks that originated inside a
// proper interactive element (slider, ± button, power button).
document.addEventListener('click', (ev) => {
 const hero = ev.target.closest('[data-hero-link]');
 if (!hero) return;
 if (ev.target.closest('.slider-row, .power-btn, button, input, .icon-btn, [data-dhw-toggle], label.toggle')) return;
 const link = hero.dataset.heroLink === 'dhw' ? '/hot-water' : '/heating';
 location.href = link;
});
// Deferred — load-comp annotation is a subscript on the heating card,
// not blocking initial render.
deferOnLoad(refreshLoadCompCache, 300);
pollWhenVisible(refreshLoadCompCache, 15000);

// ± stepper for the indoor unit's room target. Mirrors the DHW target
// stepper but writes to /api/control/heating-target instead.
const HEAT_TARGET_MIN = 14, HEAT_TARGET_MAX = 32;
let heatTargetHold = null, heatTargetHoldUntil = 0;
function heatTargetCell(d){
 const hold = (heatTargetHold!=null && Date.now() < heatTargetHoldUntil) ? heatTargetHold : null;
 const live = hold!=null ? hold : d.targetTemp;
 const known = live!=null && !isNaN(live);
 const cur = known ? Math.round(live * 2) / 2 : null;   // 0.5 °C grid
 const atMin = cur!=null && cur <= HEAT_TARGET_MIN;
 const atMax = cur!=null && cur >= HEAT_TARGET_MAX;
 return `<span class='step' data-current='${cur ?? ""}'>
  <button data-heat-step='-0.5' ${(!known||atMin)?'disabled':''} aria-label='Lower target'>−</button>
  <span class='step-val'>${known?cur.toFixed(1)+' °C':'—'}</span>
  <button data-heat-step='+0.5' ${(!known||atMax)?'disabled':''} aria-label='Raise target'>+</button>
 </span>`;
}
document.addEventListener('click', async (ev) => {
 const btn = ev.target.closest('[data-heat-step]');
 if (!btn || btn.disabled) return;
 const wrap = btn.closest('.step');
 const current = parseFloat(wrap.dataset.current);
 if (isNaN(current)) return;
 const next = Math.max(HEAT_TARGET_MIN, Math.min(HEAT_TARGET_MAX, current + parseFloat(btn.dataset.heatStep)));
 if (next === current) return;
 heatTargetHold = next;
 heatTargetHoldUntil = Date.now() + 8000;
 wrap.dataset.current = next;
 wrap.querySelector('.step-val').textContent = next.toFixed(1) + ' °C';
 try {
  const r = await fetch(`/api/control/heating-target?value=${next}`, {method:'POST'});
  const j = await r.json();
  if (!j.ok) throw new Error(j.error || 'write failed');
 } catch (e) {
  toast(`Heating target write failed: ${e.message}`, {type:'error'});
  heatTargetHold = null;
 }
});

// Cache outdoor heat/cool capability so the heating-mode picker can
// hide modes the unit physically doesn't support. ENUM_out_operation_
// heatcool: 0 = cool-only, 1 = heat-only, 2 = reversible.
let heatingCapability = null;   // null = unknown, fall back to all 4 options
function pickHeatingModeOptions(){
 if (heatingCapability === 1) {
  return [{k:'off',label:'Off'}, {k:'heat',label:'Heat'}];
 }
 if (heatingCapability === 0) {
  return [{k:'off',label:'Off'}, {k:'cool',label:'Cool'}];
 }
 // 2 (reversible) or unknown — show everything.
 return [
  {k:'off',label:'Off'}, {k:'heat',label:'Heat'},
  {k:'cool',label:'Cool'}, {k:'auto',label:'Auto'},
 ];
}

function heatingBlock(d){
 // Unified state vocabulary across both heroes:
 //   Off    — power is off
 //   Idle   — on but not currently driving the temperature
 //   Heating to X — actively pushing the temperature up
 //   Cooling to X — actively pulling down
 const activelyHeating = d.power !== false && d.mode === 'heat' &&
   d.roomTemp != null && d.targetTemp != null && d.roomTemp < d.targetTemp - 0.2;
 const activelyCooling = d.power !== false && d.mode === 'cool' &&
   d.roomTemp != null && d.targetTemp != null && d.roomTemp > d.targetTemp + 0.2;
 // State word: just the verb. The target value is already shown on
 // the temperature slider below, so duplicating it in the subtitle
 // ("Heating to 22°" + slider showing 22 °C) was visual noise.
 const stateWord = d.power === false ? 'Off'
   : activelyHeating ? 'Heating'
   : activelyCooling ? 'Cooling'
   : 'Idle';
 // Current temp on its own line below the state word — keeps the
 // hero hierarchy clean.
 const roomNow = (d.roomTemp != null && !isNaN(d.roomTemp))
   ? `<div class='hero-now'>${d.roomTemp.toFixed(1)} °C now</div>` : '';

 // Slider for room target — consult the optimistic hold so the value
 // doesn't snap back to the device's stale reading while the bus
 // echoes our write (~1-3 s lag, hold window is 8 s). Without this the
 // slider visibly bounces back between ± clicks.
 const heatHoldActive = heatTargetHold!=null && Date.now() < heatTargetHoldUntil;
 const heatLive = heatHoldActive ? heatTargetHold : d.targetTemp;
 const targetVal = (heatLive != null && !isNaN(heatLive))
   ? Math.round(heatLive * 2) / 2 : null;
 // Slider bounds: prefer firmware-reported FSV_1041/1042 (0x4250/1)
 // when present. Falls back to the default 14–32 range pre-EHS or if
 // the unit hasn't broadcast the FSV registers yet.
 const heatMin = (d.fsvHeatTargetMin != null && !isNaN(d.fsvHeatTargetMin))
   ? d.fsvHeatTargetMin : 14;
 const heatMax = (d.fsvHeatTargetMax != null && !isNaN(d.fsvHeatTargetMax))
   ? d.fsvHeatTargetMax : 32;
 const slider = renderTargetSlider({
  control:'heating-target', min:heatMin, max:heatMax, step:0.5,
  value:targetVal, unit:'°C', decimals:1,
 });
 // Active-automation hint: surfaces the *why* in plain language —
 // e.g. "Night uplift active, +1.0° until 07:00". Picks the most
 // relevant active automation; we don't want to drown the slider in
 // 4 different chips. Engineer-grade chips (load comp settled, flow
 // delta, cycle warnings) live on /diagnostics now.
 let autoHint = '';
 if (configCache && configCache.heatNightEnabled) {
  const activeWin = activeTariffWindow();
  if (activeWin) {
   const off = configCache.heatNightOffset || 0;
   const sign = off >= 0 ? '+' : '';
   autoHint = `Night uplift active · ${sign}${off.toFixed(1)}° until ${String(activeWin.endHour).padStart(2,'0')}:00`;
  }
 }
 // Heating power switch — ON sets mode=heat, OFF sets mode=off.
 // (Cool/auto stay accessible via the /heating page's mode picker.)
 // Apply optimistic hold so the visual doesn't bounce during the
 // round-trip; otherwise read the live state.
 const heatingHoldActive = heatingToggleHold!=null && Date.now() < heatingToggleHoldUntil;
 const heatingOnLive = d.power !== false && d.mode !== 'off' && d.mode != null;
 const heatingOn = heatingHoldActive ? heatingToggleHold : heatingOnLive;
 const heatingKnown = d.mode != null;
 const heatingSwitch = `<label class='toggle' aria-label='Heating power' ${heatingKnown?'':'style="opacity:.4;pointer-events:none"'}>
  <input type='checkbox' data-heating-toggle ${heatingOn?'checked':''}>
  <span class='sw'></span>
 </label>`;

 // 2026-06-16: room-temp sparkline below the slider. PSRAM-backed
 // history bootstrap fills 1 hour on load; refresh() extends live.
 const roomChart = spark('roomTemp', { h: 36, color: 'var(--accent)' });

 return `<div class='card hero-card ${activelyHeating?'active':''}' data-hero-link='heating' role='link' tabindex='0' aria-label='Open heating details'>
  <div class='hero-head'>
   <div class='hero-head-left'>
    <div class='hero-head-label'><svg class='ico'><use href='/icons.svg#flame'/></svg> ${(zoneLabelCache||'Living room').toUpperCase()}</div>
    <div class='hero-state ${d.power===false?'muted':''}'>${stateWord}${roomNow}</div>
   </div>
   ${heatingSwitch}
  </div>
  <div class='hero-section'>
   ${slider}
  </div>
  ${roomChart}
  ${autoHint ? `<div class='hero-hint'><svg class='ico'><use href='/icons.svg#calendar'/></svg> ${autoHint}</div>` : ''}
  <div class='hero-footer-link'>Details <svg class='ico'><use href='/icons.svg#arrow-right'/></svg></div>
 </div>`;
}
// ± stepper for DHW target. Works whether or not DHW is currently on —
// changes the setpoint regardless of power state. Optimistic-held for
// 8 s so re-renders don't snap the value back before the bus catches up.
const DHW_TARGET_MIN = 30, DHW_TARGET_MAX = 65;
let dhwTargetHold = null, dhwTargetHoldUntil = 0;
function dhwTargetCell(d){
 const hold = (dhwTargetHold!=null && Date.now() < dhwTargetHoldUntil) ? dhwTargetHold : null;
 const live = hold!=null ? hold : d.dhwTarget;
 const known = live!=null && !isNaN(live);
 const cur = known ? Math.round(live) : null;
 const atMin = cur!=null && cur <= DHW_TARGET_MIN;
 const atMax = cur!=null && cur >= DHW_TARGET_MAX;
 return `<span class='step' data-current='${cur??""}'>
  <button data-dhw-step='-1' ${(!known||atMin)?'disabled':''} aria-label='Lower target'>−</button>
  <span class='step-val'>${known?cur+' °C':'—'}</span>
  <button data-dhw-step='+1' ${(!known||atMax)?'disabled':''} aria-label='Raise target'>+</button>
 </span>`;
}
document.addEventListener('click', async (ev) => {
 const btn = ev.target.closest('[data-dhw-step]');
 if (!btn || btn.disabled) return;
 const wrap = btn.closest('.step');
 const current = parseInt(wrap.dataset.current,10);
 if (isNaN(current)) return;
 const next = Math.max(DHW_TARGET_MIN, Math.min(DHW_TARGET_MAX, current + parseInt(btn.dataset.dhwStep,10)));
 if (next === current) return;
 dhwTargetHold = next;
 dhwTargetHoldUntil = Date.now() + 8000;
 // Optimistic visual: rewrite the cell immediately so the user gets feedback
 // before the next live refresh runs.
 wrap.dataset.current = next;
 wrap.querySelector('.step-val').textContent = next + ' °C';
 try {
  const r = await fetch(`/api/control/dhw-target?value=${next}`, {method:'POST'});
  const j = await r.json();
  if (!j.ok) throw new Error(j.error || 'write failed');
 } catch (e) {
  toast(`Hot water target write failed: ${e.message}`, {type:'error'});
  dhwTargetHold = null;
 }
});

// Schedule summary text — sourced from the shared configCache plus a
// cached /api/dhw-schedule/status snapshot (filled by refreshDhwSched).
// `short` returns one line for the hero hint; `false` returns the
// fuller description (currently unused, kept for future modal).
let dhwSchedCache = null;
async function refreshDhwSched(){
 try { dhwSchedCache = await (await fetch('/api/dhw-schedule/status')).json(); }
 catch(e){}
}
deferOnLoad(refreshDhwSched, 1400); pollWhenVisible(refreshDhwSched, 60000);

function dhwSchedSummary(short){
 const c = configCache;
 if (!c) return 'loading…';
 if (!c.dhwSchedEnabled) return 'manual (no schedule)';
 const fullT = c.dhwSchedFullTarget|0;
 const mode = c.dhwSchedMode || 0;
 // Mode-aware windowing.
 //   0 = tariff   → "off-peak HH:MM-HH:MM → 55°"
 //   1 = carbon   → "greenest 3 h today → 55°"
 //   2 = efficiency → "warmest hour HH:MM-HH:MM → 55°"
 //   3 = combo   → "warmest off-peak HH:MM-HH:MM → 55°"
 // Modes 2 and 3 share the same dhwEffWindow* state in firmware, so the
 // window-time rendering is identical; only the leading icon + label differ.
 if (mode === 2 || mode === 3) {
  const label = (mode === 3) ? 'warmest off-peak' : 'warmest';
  const longLabel = (mode === 3) ? 'Combo · warmest off-peak' : 'Efficiency · warmest';
  if (dhwSchedCache && dhwSchedCache.effWindow) {
   const fmtTime = ep => { const d=new Date(ep*1000);
    return d.toLocaleTimeString([], {hour:'2-digit', minute:'2-digit'}); };
   const s = fmtTime(dhwSchedCache.effWindow.startEpoch);
   const e = fmtTime(dhwSchedCache.effWindow.endEpoch);
   if (short) return `${label} ${s}–${e} → ${fullT}°`;
   return `${longLabel} ${s}–${e} → ${fullT}°C · top-up <${c.dhwSchedHardLimit|0} → ${c.dhwSchedMidTarget|0}°C`;
  }
  if (short) return `${mode===3?'combo':'efficiency'} · awaiting forecast`;
  return `${longLabel} · awaiting weather forecast`;
 }
 if (mode === 1) {
  if (short) return `greenest 3 h → ${fullT}°`;
  return `Carbon · greenest 3 h window → ${fullT}°C · top-up <${c.dhwSchedHardLimit|0} → ${c.dhwSchedMidTarget|0}°C`;
 }
 if (mode === 4) {
  if (dhwSchedCache && dhwSchedCache.effWindow) {
   const fmtTime = ep => { const d=new Date(ep*1000);
    return d.toLocaleTimeString([], {hour:'2-digit', minute:'2-digit'}); };
   const s = fmtTime(dhwSchedCache.effWindow.startEpoch);
   const e = fmtTime(dhwSchedCache.effWindow.endEpoch);
   const avgP = dhwSchedCache.effWindow.forecastPeakC;  // re-used as avg pence
   if (short) return `cheapest ${s}–${e} → ${fullT}°`;
   return `Agile · cheapest ${s}–${e} (avg ${avgP.toFixed(2)}p) → ${fullT}°C`;
  }
  if (short) return `agile · awaiting prices`;
  return `Agile · waiting for half-hourly price cache`;
 }
 const windows = tariffWindowsText();
 if (short) return `£ off-peak ${windows} → ${fullT}°`;
 return `Tariff · ${windows} → ${fullT}°C · top-up <${c.dhwSchedHardLimit|0} → ${c.dhwSchedMidTarget|0}°C`;
}

function dhwBlock(d){
 const known = d.dhwPower===true || d.dhwPower===false;
 const on    = (dhwToggleHold!=null) ? dhwToggleHold : (d.dhwPower===true);
 const titleTip = known ? 'Toggle hot water' : 'state unknown';

 // Headline state — unified vocabulary across both heroes (see heatingBlock).
 const activelyHeating = on &&
   d.tankTemp != null && d.dhwTarget != null && d.tankTemp < d.dhwTarget - 0.5;
 // State word: just the verb. Target value is duplicated by the
 // slider, so the subtitle stays short ("Heating" / "Idle").
 const stateWord = !known ? '—'
   : !on ? 'Off'
   : activelyHeating ? 'Heating'
   : 'Idle';
 const tankNow = (d.tankTemp != null && !isNaN(d.tankTemp))
   ? `<div class='hero-now'>${d.tankTemp.toFixed(1)} °C now</div>` : '';

 // Power switch — replaces the round .power-btn so on/off state is
 // expressed by the same toggle shape used across settings, matching
 // Material 3 / iOS HIG patterns. data-dhw-toggle is preserved so the
 // existing change-event handler + optimistic hold flow keeps working.
 const power = `<label class='toggle' aria-label='${titleTip}' ${known?'':'style="opacity:.4;pointer-events:none"'}>
  <input type='checkbox' data-dhw-toggle ${on?'checked':''}>
  <span class='sw'></span>
 </label>`;

 // Temperature slider — consult the optimistic hold so re-renders
 // don't snap back to the stale device value while the bus echoes
 // our write (causes visible bouncing during quick ± taps).
 const dhwHoldActive = dhwTargetHold!=null && Date.now() < dhwTargetHoldUntil;
 const dhwLive = dhwHoldActive ? dhwTargetHold : d.dhwTarget;
 const targetVal = (dhwLive != null && !isNaN(dhwLive))
   ? Math.round(dhwLive) : null;
 // Slider bounds: prefer firmware-reported FSV_1031/1032 (0x424E/F)
 // when present so the slider matches what the unit will accept; fall
 // back to a sensible default range otherwise. d.fsvDhwTargetMin/Max
 // come from src/ha/live_state.h, surfaced via /api/live.
 const dhwMin = (d.fsvDhwTargetMin != null && !isNaN(d.fsvDhwTargetMin))
   ? Math.round(d.fsvDhwTargetMin) : 30;
 const dhwMax = (d.fsvDhwTargetMax != null && !isNaN(d.fsvDhwTargetMax))
   ? Math.round(d.fsvDhwTargetMax) : 65;
 const slider = renderTargetSlider({
  control:'dhw-target', min:dhwMin, max:dhwMax, step:1,
  value:targetVal, unit:'°C',
 });

 // Schedule hint surfaces the *why* without an installer-grade modal.
 const schedHint = (configCache && configCache.dhwSchedEnabled)
   ? `Schedule active · ${dhwSchedSummary(true)}`
   : '';

 // 2026-06-16: tank-temp sparkline. Bootstrap pre-fills 1 hour from
 // PSRAM /api/history on page load; /api/live polls extend it live.
 const tankChart = spark('tankTemp', { h: 36, color: 'var(--accent)' });

 return `<div class='card hero-card ${activelyHeating?'active':''}' data-hero-link='dhw' role='link' tabindex='0' aria-label='Open hot water details'>
  <div class='hero-head'>
   <div class='hero-head-left'>
    <div class='hero-head-label'><svg class='ico'><use href='/icons.svg#droplet'/></svg> HOT WATER</div>
    <div class='hero-state ${!known?'muted':''}'>${stateWord}${tankNow}</div>
   </div>
   ${power}
  </div>
  <div class='hero-section'>
   ${slider}
  </div>
  ${tankChart}
  ${schedHint ? `<div class='hero-hint'><svg class='ico'><use href='/icons.svg#calendar'/></svg> ${schedHint}</div>` : ''}
  <div class='hero-footer-link'>Details <svg class='ico'><use href='/icons.svg#arrow-right'/></svg></div>
 </div>`;
}
// Delegated click for both segmented pickers. Optimistic update first,
// then POST; alert on failure (re-renders will heal the visual).
document.addEventListener('click', async (ev) => {
 const btn = ev.target.closest('.seg button');
 if (!btn) return;
 const segEl = btn.closest('.seg');
 const kind = segEl.dataset.seg;
 const val  = btn.dataset.val;
 // Clicking the currently-active option used to silently return here;
 // the audit flagged that as a trap when the previous write failed
 // and the user retries. Now we re-fire so retries land. Idempotent
 // POSTs on Samsung control endpoints so the double-write is safe.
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
 } catch (e) {
  toast(`${kind} failed: ${e.message}`, {type:'error'});
 }
});
// renderTargetSlider + the input/change/click handlers live in
// UI_HELPERS_JS (served at /heatsync.js, loaded from UI_HEAD). The
// dashboard-specific writeTargetWithHold below routes between the
// DHW and heating endpoints + updates both per-page hold globals.

async function writeTargetWithHold(control, value){
 // Set the optimistic-hold globals so the next refresh doesn't snap
 // the visual back before the heat pump broadcasts the new value.
 if (control === 'dhw-target') { dhwTargetHold = value; dhwTargetHoldUntil = Date.now() + 8000; }
 if (control === 'heating-target') { heatTargetHold = value; heatTargetHoldUntil = Date.now() + 8000; }
 const ep = control === 'dhw-target' ? '/api/control/dhw-target'
          : control === 'heating-target' ? '/api/control/heating-target' : null;
 if (!ep) return;
 try {
  const r = await fetch(`${ep}?value=${value}`, {method:'POST'});
  const j = await r.json();
  if (!j.ok) throw new Error(j.error || 'write failed');
 } catch(e){
  toast(`${control} write failed: ${e.message}`, {type:'error'});
 }
}

// Optimistic-hold so the next live refresh doesn't immediately revert the
// toggle visual before the heat pump has broadcast the new state back.
let dhwToggleHold = null;
let dhwToggleHoldUntil = 0;
// Handles BOTH:
//  - the `<input data-dhw-toggle>` checkbox inside the legacy iOS-style
//    toggle (still rendered on /config, /wizard etc.)
//  - the new round power button (.power-btn) on the dashboard hero
async function dhwTogglePower(want){
 dhwToggleHold = want;
 dhwToggleHoldUntil = Date.now() + 8000;
 try {
  const r = await fetch(`/api/control/dhw-power?on=${want?1:0}`, {method:'POST'});
  const j = await r.json();
  if (!j.ok) throw new Error(j.error || 'write failed');
 } catch (e) {
  dhwToggleHold = !want;
  toast('Hot water toggle failed: ' + e.message, {type:'error'});
 }
}
// Old checkbox toggle (still on /config, /wizard etc.) fires 'change'.
document.addEventListener('change', async (ev) => {
 const el = ev.target.closest('input[data-dhw-toggle]');
 if (!el || el.disabled) return;
 el.disabled = true;
 try { await dhwTogglePower(el.checked); if (el.dhwToggleHold === false) el.checked = false; }
 finally { setTimeout(() => { el.disabled = false; }, 1500); }
});
// Quiet-mode switch on the Modes card — same change-event flow as
// data-dhw-toggle. quietTogglePower already sets the optimistic hold
// + falls back to the toast on POST failure.
document.addEventListener('change', async (ev) => {
 const el = ev.target.closest('input[data-quiet-toggle]');
 if (!el || el.disabled) return;
 el.disabled = true;
 try { await quietTogglePower(el.checked); }
 finally { setTimeout(() => { el.disabled = false; }, 1500); }
});
// Heating power switch on the heating hero head.
document.addEventListener('change', async (ev) => {
 const el = ev.target.closest('input[data-heating-toggle]');
 if (!el || el.disabled) return;
 el.disabled = true;
 try { await heatingTogglePower(el.checked); }
 finally { setTimeout(() => { el.disabled = false; }, 1500); }
});
// New round power button on the dashboard hero — click toggles state.
document.addEventListener('click', async (ev) => {
 const btn = ev.target.closest('button[data-dhw-toggle]');
 if (!btn || btn.disabled) return;
 const wasOn = btn.classList.contains('on');
 const want = !wasOn;
 // Optimistic visual swap so the button feels responsive.
 btn.disabled = true;
 btn.classList.toggle('on', want);
 try { await dhwTogglePower(want); }
 finally { setTimeout(() => { btn.disabled = false; }, 1500); }
});
// Clear the hold once it expires so subsequent refreshes reflect reality.
setInterval(() => {
 if (dhwToggleHold!=null && Date.now() > dhwToggleHoldUntil) dhwToggleHold = null;
 if (quietToggleHold!=null && Date.now() > quietToggleHoldUntil) quietToggleHold = null;
 if (heatingToggleHold!=null && Date.now() > heatingToggleHoldUntil) heatingToggleHold = null;
}, 1000);

// ── Quiet-mode toggle on the Modes card ────────────────────────────
// Same optimistic-hold pattern as dhwTogglePower: pin the requested
// state for 8 s so the toggle doesn't snap back during the round-trip
// between POST and the next /api/live tick that confirms the indoor
// unit accepted the write.
let quietToggleHold = null;
let quietToggleHoldUntil = 0;

async function quietTogglePower(want){
 quietToggleHold = want;
 quietToggleHoldUntil = Date.now() + 8000;
 try {
  const r = await fetch(`/api/control/quiet-mode?value=${want?1:0}`, {method:'POST'});
  const j = await r.json();
  if (!j.ok) throw new Error(j.error || 'write failed');
 } catch (e) {
  quietToggleHold = !want;
  toast('Quiet mode toggle failed: ' + e.message, {type:'error'});
 }
}
window.quietTogglePower = quietTogglePower;   // for onclick= attribute

// ── Heating power switch on the hero ───────────────────────────────
// ON  → POST mode=heat (the dashboard's default — cooling/auto stay
//        available on the /heating detail page).
// OFF → POST mode=off.
// Optimistic hold tracks the requested STATE (true=on, false=off);
// renderers consult d.power / d.mode and apply the hold during the
// round-trip so the switch doesn't snap back.
let heatingToggleHold = null;
let heatingToggleHoldUntil = 0;

async function heatingTogglePower(want){
 heatingToggleHold = want;
 heatingToggleHoldUntil = Date.now() + 8000;
 try {
  const r = await fetch(`/api/control/heating-mode?mode=${want?'heat':'off'}`, {method:'POST'});
  const j = await r.json();
  if (!j.ok) throw new Error(j.error || 'write failed');
 } catch (e) {
  heatingToggleHold = !want;
  toast('Heating toggle failed: ' + e.message, {type:'error'});
 }
}
function refrigerantBlock(d){
 if(d.evaIn==null && d.evaOut==null) return '';
 return `<div class='card'>
  <div class='card-title'>Refrigerant</div>
  <div class='row'><span class='label'>Eva in</span><span class='value'>${fmt(d.evaIn,' °C')}</span></div>
  <div class='row'><span class='label'>Eva out</span><span class='value'>${fmt(d.evaOut,' °C')}</span></div>
  ${spark('evaIn')}
 </div>`;
}
// Feeds the sticky app bar: outdoor-temp chip + unit-identity subtitle
// (e.g. "12 kW NASA HP"). Detailed outdoor diagnostics (compressor Hz,
// voltage, current, energy, fan rpm, refrigerant temps) live on
// /diagnostics — only the glanceable bits surface here.
function updateAppBar(devices){
 const outdoor = devices.find(d => d.type==='outdoor');
 const indoor  = devices.find(d => d.type==='indoor');

 // Outdoor temperature chip on the right of the app bar.
 const out = outdoor && outdoor.outdoorTemp;
 const chip = $('appOutside');
 if (chip){
  if (out != null && !isNaN(out)) {
   chip.hidden = false;
   chip.querySelector('.val').textContent = out.toFixed(1) + '°';
  } else {
   chip.hidden = true;
  }
 }

 // Brand subtitle: unit identity. Prefer indoor's 0x4212 capacity
 // when present (more reliable on EHS heat-pump installs); fall back
 // to outdoor's 0x82E3 productCapaKw. Stays hidden until plausible.
 const sub = $('brandSub');
 if (sub){
  const indoor = devices.find(x => x.type === 'indoor');
  const cap = (indoor && indoor.indoorCapacityKw) ?? (outdoor && outdoor.productCapaKw);
  if (cap != null && !isNaN(cap) && cap >= 1 && cap <= 80) {
   sub.hidden = false;
   sub.textContent = `${cap.toFixed(1).replace(/\.0$/, '')} kW NASA HP`;
  } else {
   sub.hidden = true;
  }
 }

 // Dataset hint on <body> lets CSS or any other helpers react to the
 // current system state (heating / cooling / idle / dhw / defrost).
 let state = '';
 if (outdoor && outdoor.oduMode != null) state = oduModeLabel(outdoor.oduMode);
 else if (indoor && indoor.power === false) state = 'idle';
 else if (indoor && indoor.mode) state = indoor.mode;
 if (state) document.body.dataset.sysState = state;

 // "Why" banner — one-line explanation of what the system is doing
 // right now, paired with the outdoor temp. Sits above the heroes.
 const why = $('whyBanner');
 if (why){
  const parts = [];
  if (configCache && configCache.awayActive) {
   parts.push('Away mode · setback active');
  } else if (indoor) {
   if (indoor.power === false) parts.push('Heat pump off');
   else if (indoor.roomTemp != null && indoor.targetTemp != null) {
    if (indoor.roomTemp < indoor.targetTemp - 0.2) parts.push(`Heating to ${indoor.targetTemp.toFixed(0)}°`);
    else if (indoor.roomTemp > indoor.targetTemp + 0.2 && indoor.mode === 'cool') parts.push(`Cooling to ${indoor.targetTemp.toFixed(0)}°`);
    else parts.push(`Holding ${indoor.targetTemp.toFixed(0)}°`);
   }
  }
  if (out != null && !isNaN(out)) parts.push(`${out.toFixed(0)}° outside`);
  if (parts.length) {
   why.hidden = false;
   $('whyText').textContent = parts.join(' · ');
   why.classList.toggle('away', !!(configCache && configCache.awayActive));
   const btn = $('awayBtn');
   if (btn) btn.textContent = (configCache && configCache.awayActive) ? 'Home' : 'Away';
  } else {
   why.hidden = true;
  }
 }
}

// Away-mode toggle
document.addEventListener('click', async (ev) => {
 if (ev.target.id !== 'awayBtn') return;
 const on = !(configCache && configCache.awayActive);
 ev.target.disabled = true;
 try {
  const r = await fetch(`/api/control/away?on=${on?1:0}`, {method:'POST'});
  const j = await r.json();
  if (!j.ok) throw new Error(j.error || 'away failed');
  await refreshConfigCache();
 } catch(e){ toast('Away: ' + e.message, {type:'error'}); }
 ev.target.disabled = false;
});

// Trust line — green tick + uptime when healthy; warning chip + fault
// detail when an indoor or outdoor unit is broadcasting an error code.
let statusCache = null;
async function refreshStatusCache(){
 try { statusCache = await (await fetch('/api/status')).json(); } catch(e){}
 // Safe-mode banner. Rendered as soon as /api/status is available;
 // hides again if a reboot cleared safeMode. Poll cadence (30 s) is
 // fast enough that recovery is visible without a manual refresh.
 const sm = statusCache && statusCache.safeMode;
 const b = $('safeModeBanner');
 if (b && sm) b.hidden = !sm.active;
}
deferOnLoad(refreshStatusCache, 500);
pollWhenVisible(refreshStatusCache, 30000);

// Reboot button on the safe-mode banner. Same POST as /api/restart
// hit by /system, but reachable from the empty dashboard so users
// aren't hunting for the fix while everything else is greyed out.
document.addEventListener('click', async (e) => {
 if (e.target.id !== 'safeModeRebootBtn') return;
 e.target.disabled = true;
 e.target.textContent = 'Rebooting…';
 try {
  await fetch('/api/restart', { method: 'POST' });
  // Device drops for ~8-10 s. Reload after a delay to catch the
  // fresh boot without leaving the user staring at a dead page.
  setTimeout(() => window.location.reload(), 10000);
 } catch (err) {
  e.target.textContent = 'Reboot failed';
  e.target.disabled = false;
 }
});

// 7-day energy widget. Polls /api/energy/daily every 5 minutes and on
// first refresh. Renders a bar chart of kWh consumed per day with a
// COP label per bar. Today is highlighted; days without data are
// skipped server-side so we only render real entries.
let weekCache = null;
async function refreshWeekCache(){
 try { weekCache = await (await fetch('/api/energy/daily')).json(); renderWeekPanel(); } catch(e){}
}
// Below-the-fold weekly energy chart — deferred furthest.
deferOnLoad(refreshWeekCache, 1700);
pollWhenVisible(refreshWeekCache, 5 * 60 * 1000);

// Bill-so-far tile. Derives month-to-date, projected end-of-month
// and last-month totals from /api/energy/monthly (which sums the
// 30-day daily-energy ring × the configured tariff). Pounds are
// what actually change behaviour, so this sits above the kWh chart.
let billCache = null;
async function refreshBillCache(){
 try { billCache = await (await fetch('/api/energy/monthly')).json(); renderBillPanel(); } catch(e){}
}
function fmtGbp(pence){
 if (pence == null || isNaN(pence)) return '£—';
 const pounds = pence / 100;
 return '£' + pounds.toFixed(pounds < 10 ? 2 : (pounds < 100 ? 2 : 0));
}
const MONTHS = ['Jan','Feb','Mar','Apr','May','Jun','Jul','Aug','Sep','Oct','Nov','Dec'];
function renderBillPanel(){
 const p = $('billPanel');
 if (!p || !billCache || !billCache.current) return;
 const c = billCache.current;
 const l = billCache.lastMonth || {};
 p.hidden = false;
 const proj = (c.projectedPence && c.projectedPence > c.pence) ? c.projectedPence : c.pence;
 p.innerHTML = `
  <div style='display:flex;justify-content:space-between;align-items:baseline;gap:.6rem;flex-wrap:wrap'>
   <div>
    <div style='color:var(--text-3);font-size:.72rem;text-transform:uppercase;letter-spacing:.06em'>This month — ${MONTHS[c.month-1]}</div>
    <div style='font-size:1.6rem;font-weight:600;line-height:1.1'>${fmtGbp(c.pence)}</div>
    <div style='color:var(--text-2);font-size:.82rem;margin-top:.25rem'>
     ${c.kwhElec.toFixed(0)} kWh · day ${c.daysElapsed}/${c.daysTotal}
    </div>
   </div>
   <div style='text-align:right'>
    <div style='color:var(--text-3);font-size:.72rem'>Projected end-of-month</div>
    <div style='font-size:1.1rem;font-weight:500'>${fmtGbp(proj)}</div>
    <div style='color:var(--text-3);font-size:.72rem;margin-top:.5rem'>${MONTHS[l.month-1] || 'Last month'}: ${fmtGbp(l.pence)}</div>
   </div>
  </div>`;
}
deferOnLoad(refreshBillCache, 1500);
pollWhenVisible(refreshBillCache, 5 * 60 * 1000);

// ─── Weather forecast panel ──────────────────────────────────────────────
// Polls /api/weather every 5 min — Open-Meteo refresh upstream is 30 min
// so 5 min on our end is plenty. Hidden until configured + first fetch
// completes. Renders the next 24 h as a tiny SVG line chart with min/max
// chips, plus a cold-snap warning if the next 12 h drops below 0 °C.
let weatherCache = null;
async function refreshWeather(){
 try {
  weatherCache = await (await fetch('/api/weather')).json();
  renderWeatherPanel();
 } catch(e){}
}
function renderWeatherPanel(){
 const p = $('weatherPanel');
 if (!p) return;
 const w = weatherCache;
 // Hide until configured AND fetched — partial states feel broken.
 if (!w || !w.valid || !Array.isArray(w.hourly) || w.hourly.length < 2) {
  p.hidden = true;
  return;
 }
 p.hidden = false;
 // Trim to next 24 hours starting from "now". firstHourEpoch is the
 // epoch of hourly[0]; if hourly[0] is in the past, slice forward.
 const nowEpoch = Math.floor(Date.now() / 1000);
 const startEpoch = w.firstHourEpoch || nowEpoch;
 const offsetHours = Math.max(0, Math.floor((nowEpoch - startEpoch) / 3600));
 const series = w.hourly.slice(offsetHours, offsetHours + 24).filter(v => v != null);
 if (series.length < 2) { p.hidden = true; return; }
 const lo = Math.min(...series), hi = Math.max(...series);
 const range = (hi - lo) || 1;
 const W = 320, H = 64, padT = 4, padB = 14;
 const toY = v => padT + (1 - (v - lo) / range) * (H - padT - padB);
 const stepX = W / (series.length - 1);
 const path = series.map((v, i) => `${(i*stepX).toFixed(1)},${toY(v).toFixed(1)}`).join(' ');
 // Cold-snap callout: next 12 h with anything below freezing → highlight.
 const next12 = series.slice(0, 12);
 const coldSnap = next12.some(v => v < 0);
 const minNext12 = Math.min(...next12);
 // Hour labels at 0/6/12/18 indices for orientation.
 const labels = [];
 for (let i = 0; i < series.length; i += 6) {
  const t = new Date((startEpoch + (offsetHours + i) * 3600) * 1000);
  const h = t.getHours().toString().padStart(2, '0');
  labels.push(`<text x='${(i*stepX).toFixed(0)}' y='${H-2}' font-size='9' fill='var(--text-3)' text-anchor='${i===0?'start':i>=series.length-3?'end':'middle'}'>${h}h</text>`);
 }
 // Interactive points + per-point JSON for the chart-tooltip helper
 // (UI_CHART_INTERACT). Dots are rendered for visual affordance —
 // they sit faint by default and brighten on hover/tap. The pts[]
 // payload binds each x-coord to the user-facing label string so
 // the tap handler can show the right tooltip without recomputing.
 const dots = [], pts = [];
 for (let i = 0; i < series.length; i++) {
  const t = new Date((startEpoch + (offsetHours + i) * 3600) * 1000);
  const hh = t.getHours().toString().padStart(2, '0');
  const x = (i*stepX).toFixed(1);
  const y = toY(series[i]).toFixed(1);
  dots.push(`<circle class='chart-dot' cx='${x}' cy='${y}' r='1.6'/>`);
  pts.push([+x, `${hh}:00 · ${series[i].toFixed(1)} °C`]);
 }
 const place = w.place || `${(+w.lat).toFixed(2)},${(+w.lon).toFixed(2)}`;
 const stroke = coldSnap ? 'var(--bad)' : 'var(--accent)';
 // JSON-escape: the data attribute uses single quotes, so encode any
 // embedded single quotes in the label (none today, but defensive).
 const ptsAttr = JSON.stringify(pts).replace(/'/g, '&#39;');
 p.innerHTML = `<div class='card-title'>
   <span><svg class='ico'><use href='/icons.svg#thermometer'/></svg> Next 24 h · ${place}</span>
   <span class='chip muted' style='font-size:.7rem'>min ${lo.toFixed(0)}° · max ${hi.toFixed(0)}°</span>
  </div>
  <svg class='chart' viewBox='0 0 ${W} ${H}' style='width:100%;height:auto;display:block;color:${stroke}' data-chart-points='${ptsAttr}' aria-label='24-hour outdoor temperature forecast — tap or hover for hour-by-hour values'>
   <line class='chart-guide' x1='0' y1='${padT}' x2='0' y2='${H-padB}'/>
   <polyline points='${path}' fill='none' stroke='${stroke}' stroke-width='2' stroke-linejoin='round' stroke-linecap='round'/>
   ${dots.join('')}
   ${labels.join('')}
  </svg>
  ${coldSnap ? `<p style='color:var(--bad);font-size:.85rem;margin:.4rem 0 0'><strong>Cold snap incoming.</strong> Drops to ${minNext12.toFixed(0)} °C in the next 12 h — pre-heat on off-peak.</p>` : ''}`;
}
deferOnLoad(refreshWeather, 800);
pollWhenVisible(refreshWeather, 5 * 60 * 1000);

// ─── Carbon-intensity panel ────────────────────────────────────────────
// Visible only when enabled + a successful fetch is in the cache. Shows
// current intensity (gCO₂/kWh) as the headline number, colour-coded
// against the standard National Grid bands, plus a 24h sparkline of
// the forecast. Polls /api/carbon/status every 5 min.
let carbonCache = null;
async function refreshCarbon(){
 try {
  carbonCache = await (await fetch('/api/carbon/status')).json();
  renderCarbonPanel();
 } catch(e){}
}
function carbonBand(g){
 // National Grid's standard bands: very-low (<100), low (100-200),
 // moderate (200-300), high (300-400), very-high (>400). Mapped to
 // our existing CSS palette.
 if (g == null || isNaN(g)) return { color:'var(--text-3)', label:'—' };
 if (g < 100) return { color:'var(--ok)',     label:'very low' };
 if (g < 200) return { color:'var(--ok)',     label:'low' };
 if (g < 300) return { color:'var(--text-2)', label:'moderate' };
 if (g < 400) return { color:'var(--warn)',   label:'high' };
 return { color:'var(--bad)', label:'very high' };
}
function renderCarbonPanel(){
 const p = $('carbonPanel');
 if (!p) return;
 const c = carbonCache;
 if (!c || !c.enabled || !c.valid || !Array.isArray(c.forecast) || c.forecast.length < 2) {
  p.hidden = true; return;
 }
 p.hidden = false;
 const now = c.currentG;
 const band = carbonBand(now);
 // Find min/max in the next 24 h (forecast already 48 half-hour slots).
 const next24 = c.forecast.slice(0, 48);
 const lo = Math.min(...next24);
 const hi = Math.max(...next24);
 // Sparkline (240×60 viewBox). Each slot is 30 min.
 const W = 320, H = 60, padT = 4, padB = 12;
 const stepX = W / (next24.length - 1);
 const range = (hi - lo) || 1;
 const toY = v => padT + (1 - (v - lo) / range) * (H - padT - padB);
 const path = next24.map((v, i) => `${(i*stepX).toFixed(1)},${toY(v).toFixed(1)}`).join(' ');
 // Hour ticks at 0/6/12/18/24
 const startEpoch = c.firstSlotEpoch || (Date.now()/1000);
 const ticks = [];
 for (let i = 0; i < next24.length; i += 12) {
  const t = new Date((startEpoch + i * 1800) * 1000);
  const h = t.getHours().toString().padStart(2, '0');
  ticks.push(`<text x='${(i*stepX).toFixed(0)}' y='${H-2}' font-size='9' fill='var(--text-3)' text-anchor='${i===0?'start':i>=next24.length-3?'end':'middle'}'>${h}h</text>`);
 }
 // Green-hour window: find the three consecutive slots with the lowest mean.
 let bestStart = 0, bestMean = Infinity;
 for (let i = 0; i + 6 <= next24.length; i++) {
  const m = (next24[i] + next24[i+1] + next24[i+2] + next24[i+3] + next24[i+4] + next24[i+5]) / 6;
  if (m < bestMean) { bestMean = m; bestStart = i; }
 }
 const bestT = new Date((startEpoch + bestStart * 1800) * 1000);
 const bestEnd = new Date((startEpoch + (bestStart + 6) * 1800) * 1000);
 const greenHint = `<p style='color:var(--text-3);font-size:.8rem;margin:.4rem 0 0'>Greenest 3 h window: <strong>${bestT.getHours().toString().padStart(2,'0')}:${bestT.getMinutes().toString().padStart(2,'0')}–${bestEnd.getHours().toString().padStart(2,'0')}:${bestEnd.getMinutes().toString().padStart(2,'0')}</strong> at ~${bestMean.toFixed(0)} gCO₂/kWh.</p>`;
 // Interactive points + per-point JSON for the chart-tooltip helper
 // (UI_CHART_INTERACT). 48 half-hour slots → 48 faint dots; tap or
 // hover to inspect a specific slot's intensity.
 const dots = [], pts = [];
 for (let i = 0; i < next24.length; i++) {
  const t = new Date((startEpoch + i * 1800) * 1000);
  const hh = t.getHours().toString().padStart(2,'0');
  const mm = t.getMinutes().toString().padStart(2,'0');
  const x = (i*stepX).toFixed(1);
  const y = toY(next24[i]).toFixed(1);
  dots.push(`<circle class='chart-dot' cx='${x}' cy='${y}' r='1.5'/>`);
  pts.push([+x, `${hh}:${mm} · ${next24[i]} gCO₂/kWh`]);
 }
 const ptsAttr = JSON.stringify(pts).replace(/'/g, '&#39;');
 p.innerHTML = `<div class='card-title'>
   <span><svg class='ico'><use href='/icons.svg#zap'/></svg> Grid carbon — ${c.region || c.postcode}</span>
   <span class='chip muted' style='font-size:.7rem'>${band.label}</span>
  </div>
  <div style='display:flex;align-items:baseline;gap:.4rem;margin-top:.2rem'>
   <span style='font-size:1.8rem;font-weight:600;color:${band.color}'>${now}</span>
   <span style='color:var(--text-2);font-size:.85rem'>gCO₂/kWh now · 24 h range ${lo}–${hi}</span>
  </div>
  <svg class='chart' viewBox='0 0 ${W} ${H}' style='width:100%;height:auto;display:block;margin-top:.3rem;color:${band.color}' data-chart-points='${ptsAttr}' aria-label='24-hour carbon intensity forecast — tap or hover for half-hour-by-half-hour values'>
   <line class='chart-guide' x1='0' y1='${padT}' x2='0' y2='${H-padB}'/>
   <polyline points='${path}' fill='none' stroke='${band.color}' stroke-width='2' stroke-linejoin='round' stroke-linecap='round'/>
   ${dots.join('')}
   ${ticks.join('')}
  </svg>
  ${greenHint}`;
}
deferOnLoad(refreshCarbon, 1100);
pollWhenVisible(refreshCarbon, 5 * 60 * 1000);

function ydayToLabel(yday, year){
 // Reconstruct a Date from yday+year — Jan 1 + N days.
 const d = new Date(year, 0, yday + 1);
 return ['S','M','T','W','T','F','S'][d.getDay()];
}

// kWh / £ / COP toggle. Defaults to kWh. Sessionstorage so a refresh
// remembers the preferred unit. Range slider also flips between 7 and
// 30-day views.
// localStorage so the selection survives a tab close, not just a
// page refresh. sessionStorage was reset on every fresh browser
// open, which was the wrong default for a setting the user
// explicitly chose. Old hs.* sessionStorage keys are abandoned —
// no migration needed since they're trivial UI prefs.
let weekUnit = localStorage.getItem('hs.weekUnit') || 'kwh';
let weekRange = parseInt(localStorage.getItem('hs.weekRange')||'7', 10);
function renderWeekPanel(){
 const p = $('weekPanel');
 if (!p || !weekCache) return;
 const days = weekCache.days || [];
 const todayE = weekCache.todayElec;
 const todayT = weekCache.todayThermal;
 const todayBar = (todayE != null);
 // Build full series; trim to weekRange (showing the latest N days).
 const full = days.map(d => ({ ...d, isToday:false }));
 if (todayBar) full.push({ yday:-1, year:0, kwhElec:todayE, kwhThermal:todayT, isToday:true });
 const series = full.slice(-weekRange);
 if (!series.length) { p.hidden = true; return; }
 // First-week empty state — show a friendly placeholder rather than
 // a bar chart with two anaemic stubs. Threshold at 2 days so a
 // fresh install isn't staring at an empty chart for a full week.
 if (series.length < 2 && !todayBar) {
  p.hidden = false;
  p.innerHTML = `<div class='card-title'>Last 7 days</div>
    <p style='color:var(--text-3);font-size:.86rem;margin:.4rem 0 0;line-height:1.5'>
     Daily totals start building up after your first cycle. The
     7-day chart unlocks once we have a couple of days of data —
     usually within 48 h of first install.
    </p>`;
  return;
 }
 p.hidden = false;
 const tarPk = (configCache && configCache.tariffPeakPence) || 30;
 const tarOp = (configCache && configCache.tariffOffPeakPence) || 8;
 const valOf = d => {
  if (weekUnit === 'cop')  return d.kwhElec > 0 ? d.kwhThermal / d.kwhElec : 0;
  if (weekUnit === 'cost') return d.kwhElec * ((tarPk + tarOp) / 2) / 100;  // rough £/day at midpoint rate
  return d.kwhElec;
 };
 const max = Math.max(...series.map(d => valOf(d) || 0), 0.001);
 const totalE = series.reduce((s,d) => s + (d.kwhElec||0), 0);
 const totalT = series.reduce((s,d) => s + (d.kwhThermal||0), 0);
 const avgCop = totalE > 0 ? (totalT / totalE) : 0;
 const totalCost = totalE * ((tarPk + tarOp) / 2) / 100;
 const summary = weekUnit === 'cop'  ? `avg ${avgCop.toFixed(2)}× COP`
              : weekUnit === 'cost' ? `£${totalCost.toFixed(2)} total`
              : `${totalE.toFixed(0)} kWh total`;
 const bars = series.map(d => {
  const v = valOf(d);
  const h = Math.round((v / max) * 60) + 4;
  const cop = d.kwhElec > 0 ? (d.kwhThermal / d.kwhElec) : 0;
  const today = d.isToday;
  const lbl = today ? 'T' : ydayToLabel(d.yday, d.year);
  const tip = `${d.kwhElec.toFixed(1)} kWh · COP ${cop.toFixed(2)}${d.outdoorAvg!=null?` · ${d.outdoorAvg.toFixed(1)}° outside`:''}`;
  return `<div class='week-bar ${today?"today":""}' title='${tip}'>
   <div class='week-bar-fill' style='height:${h}px'></div>
   <div class='week-bar-day'>${lbl}</div>
  </div>`;
 }).join('');
 // Weather overlay — SVG polyline mapping outdoor temps to the chart's
 // vertical range. Drawn behind the bars so the bars still dominate.
 let weather = '';
 const temps = series.map(d => d.outdoorAvg).filter(v => v != null);
 if (temps.length >= 2) {
  const tMin = Math.min(...temps) - 1;
  const tMax = Math.max(...temps) + 1;
  const tRange = (tMax - tMin) || 1;
  const W = 100, H = 64;
  const pts = series.map((d, i) => {
   if (d.outdoorAvg == null) return null;
   const x = series.length > 1 ? (i / (series.length - 1)) * W : 50;
   const y = H - ((d.outdoorAvg - tMin) / tRange) * H;
   return x.toFixed(2) + ',' + y.toFixed(2);
  }).filter(Boolean).join(' ');
  weather = `<svg class='week-weather' viewBox='0 0 ${W} ${H}' preserveAspectRatio='none' aria-hidden='true'>
   <polyline points='${pts}' fill='none' stroke='var(--text-3)' stroke-width='1' stroke-linejoin='round' opacity='.6' vector-effect='non-scaling-stroke'/>
  </svg>`;
 }
 const unitTabs = ['kwh','cost','cop'].map(u => `<button class='${u===weekUnit?"active":""}' data-week-unit='${u}'>${u==='kwh'?'kWh':u==='cost'?'£':'COP'}</button>`).join('');
 const rangeTabs = [7,30].map(n => `<button class='${n===weekRange?"active":""}' data-week-range='${n}'>${n}d</button>`).join('');
 p.innerHTML = `
  <div class='week-head'>
   <span class='week-label'>Last ${series.length} days</span>
   <span class='week-cop'>${summary}</span>
  </div>
  <div class='week-bars-wrap'>
   ${weather}
   <div class='week-bars'>${bars}</div>
  </div>
  <div class='week-controls'>
   <div class='week-toggle'>${unitTabs}</div>
   <div class='week-toggle'>${rangeTabs}</div>
  </div>
 `;
}

document.addEventListener('click', (ev) => {
 const u = ev.target.closest('[data-week-unit]');
 if (u){ weekUnit = u.dataset.weekUnit; localStorage.setItem('hs.weekUnit', weekUnit); renderWeekPanel(); return; }
 const r = ev.target.closest('[data-week-range]');
 if (r){ weekRange = parseInt(r.dataset.weekRange,10); localStorage.setItem('hs.weekRange', String(weekRange)); renderWeekPanel(); }
});

// "Performance" card at the bottom of the home page — surfaces three
// things every heat-pump owner secretly wants to see at a glance:
//   • Calorimetric thermal output (kW)  — derived in firmware from
//     flow × ΔT × Cp, independent of Samsung's lifetime counter
//   • Outdoor electrical input (kW)     — straight from the bus
//   • Instantaneous COP                 — the ratio, only shown when
//     both inputs are non-trivial (powerW > 50 W standby, thermalW > 0)
//   • Quiet-mode state                  — three candidate registers
//     (0x4046 / 0x406E / 0x4129) shown together until we know which
//     one your firmware actually uses
// "Modes" card — a dedicated row for global heat-pump modes that
// apply across both heating and DHW. Currently just quiet mode; room
// to grow for away / boost / eco / etc. Sits between the heroes and
// the today summary so the user lands on it after scrolling past the
// primary controls. Returns '' when there's nothing to show yet.
function renderModesCard(devices){
 const indoor = devices.find(d => d.type === 'indoor');
 if (!indoor) return '';
 // Quiet — canonical tri-state with optimistic-hold override. When
 // null (bus hasn't broadcast 0x4046 since boot yet) we still render
 // the row but with a disabled toggle + "waiting" hint, so the card
 // doesn't pop in and out across the post-reboot minute. Better UX
 // than vanishing each OTA.
 const quietRaw = indoor.quietActive;
 const quietHoldActive = quietToggleHold!=null && Date.now() < quietToggleHoldUntil;
 const quiet = quietHoldActive ? quietToggleHold : quietRaw;
 const quietKnown = (quiet === true || quiet === false);
 const quietHint = quietKnown
   ? "Caps the outdoor compressor's max speed for lower noise. Slightly slower heat-up, less power draw."
   : "Waiting for the indoor unit to report current state…";
 const rows = [`<div class='mode-row'>
  <div class='mode-row-text'>
   <div class='mode-row-label'><svg class='ico' style='color:var(--text-2)'><use href='/icons.svg#moon'/></svg> Quiet mode</div>
   <div class='mode-row-hint'>${quietHint}</div>
  </div>
  <label class='toggle' aria-label='Quiet mode' ${quietKnown?'':'style="opacity:.4;pointer-events:none"'}>
   <input type='checkbox' data-quiet-toggle ${quiet===true?'checked':''} ${quietKnown?'':'disabled'}>
   <span class='sw'></span>
  </label>
 </div>`];
 return `<div class='card modes-card'>
  <div class='card-title' style='margin-bottom:.55rem'>Modes</div>
  ${rows.join('')}
 </div>`;
}

function renderPerfPanel(devices){
 const panel = $('perfPanel');
 if (!panel) return;
 const indoor  = devices.find(d => d.type === 'indoor');
 const outdoor = devices.find(d => d.type === 'outdoor');
 const thermal = indoor  ? indoor.thermalW  : null;
 const electric = outdoor ? outdoor.powerW   : null;
 const haveAny = (thermal != null && !isNaN(thermal)) ||
                 (electric != null && !isNaN(electric));
 if (!haveAny) { panel.hidden = true; return; }
 panel.hidden = false;

 const tKw = (thermal != null && !isNaN(thermal)) ? (thermal / 1000) : null;
 const eKw = (electric != null && !isNaN(electric)) ? (electric / 1000) : null;
 // COP only when both make physical sense — gating eKw > 0.05 kW
 // suppresses noise during standby, and thermal > 0 avoids the
 // brief negative-Q window during defrost.
 const validCop = tKw != null && eKw != null && eKw > 0.05 && tKw > 0;
 const cop = validCop ? (tKw / eKw) : null;

 const fmtKw = v => v == null ? '—' : v.toFixed(2);
 const fmtCop = v => v == null ? '—' : v.toFixed(1) + '×';

 // 2026-06-16: COP rolling-windows from PSRAM telemetry. copTrend is
 // populated by refreshCop() (deferred post-load, polled every 30s).
 const ct = window.copTrend || {};
 panel.innerHTML = `
  <div class='card-title' style='margin-bottom:.4rem'>
   <span>Performance</span>
  </div>
  <div style='display:grid;grid-template-columns:repeat(auto-fit, minmax(120px, 1fr));gap:.8rem'>
   <div>
    <div style='font-size:.72rem;color:var(--text-3);letter-spacing:.05em;text-transform:uppercase'>Thermal out</div>
    <div style='font-size:1.55rem;font-weight:600;line-height:1.05;margin-top:.1rem'>${fmtKw(tKw)}<span style='font-size:.85rem;color:var(--text-2);font-weight:400;margin-left:.2rem'>kW</span></div>
   </div>
   <div>
    <div style='font-size:.72rem;color:var(--text-3);letter-spacing:.05em;text-transform:uppercase'>Electrical in</div>
    <div style='font-size:1.55rem;font-weight:600;line-height:1.05;margin-top:.1rem'>${fmtKw(eKw)}<span style='font-size:.85rem;color:var(--text-2);font-weight:400;margin-left:.2rem'>kW</span></div>
   </div>
   <div>
    <div style='font-size:.72rem;color:var(--text-3);letter-spacing:.05em;text-transform:uppercase'>COP (live)</div>
    <div style='font-size:1.55rem;font-weight:600;line-height:1.05;margin-top:.1rem;color:${cop != null && cop >= 3 ? "var(--ok)" : cop != null && cop >= 2 ? "var(--text)" : "var(--text-2)"}'>${fmtCop(cop)}</div>
   </div>
  </div>
  <div style='display:grid;grid-template-columns:repeat(3, 1fr);gap:.8rem;margin-top:.85rem;padding-top:.7rem;border-top:1px solid var(--surface-3)'>
   <div>
    <div style='font-size:.7rem;color:var(--text-3);text-transform:uppercase;letter-spacing:.05em'>Last hour</div>
    <div style='font-size:1.1rem;font-weight:600;margin-top:.15rem'>${fmtCop(ct.hour)}<span style='font-size:.65rem;color:var(--text-3);font-weight:400;margin-left:.3rem'>${ct.samples?.hour||0} samples</span></div>
   </div>
   <div>
    <div style='font-size:.7rem;color:var(--text-3);text-transform:uppercase;letter-spacing:.05em'>Last 24h</div>
    <div style='font-size:1.1rem;font-weight:600;margin-top:.15rem'>${fmtCop(ct.day)}<span style='font-size:.65rem;color:var(--text-3);font-weight:400;margin-left:.3rem'>${ct.samples?.day||0} samples</span></div>
   </div>
   <div>
    <div style='font-size:.7rem;color:var(--text-3);text-transform:uppercase;letter-spacing:.05em'>Last 7d</div>
    <div style='font-size:1.1rem;font-weight:600;margin-top:.15rem'>${fmtCop(ct.week)}<span style='font-size:.65rem;color:var(--text-3);font-weight:400;margin-left:.3rem'>${ct.samples?.week||0} samples</span></div>
   </div>
  </div>
  <p style='color:var(--text-3);font-size:.72rem;margin:.5rem 0 0'>Thermal output calorimetrically derived from flow × ΔT. Rolling means filter standby + defrost. Loop glycol % is configurable in <a href='/config/device' style='color:var(--accent)'>Settings → Device</a>.</p>`;
}

// Periodic /api/cop fetch — fills window.copTrend that renderPerfPanel
// consumes. Cheap on the device (server-side aggregation in PSRAM),
// cheap on the wire (~150 B JSON).
async function refreshCop(){
 try {
  const r = await fetch('/api/cop');
  if (!r.ok) return;
  window.copTrend = await r.json();
 } catch(e){ /* swallow — perf card just shows '—' until next tick */ }
}
deferOnLoad(refreshCop, 1500);
pollWhenVisible(refreshCop, 30000);

// 2026-06-17: defrost stats card. Renders from /api/defrost/stats which
// summarises EVT_DEFROST_END events in the PSRAM state-timeline ring.
// Hidden when no defrosts have been recorded (fresh boot, or summer
// when the heat pump doesn't defrost). Shows last-24h count + total
// minutes + longest single cycle + currently-in-defrost indicator.
async function refreshDefrost(){
 try {
  const r = await fetch('/api/defrost/stats');
  if (!r.ok) return;
  const s = await r.json();
  const panel = document.getElementById('defrostPanel');
  if (!panel) return;
  // Hide when nothing to show. Always show during an active defrost
  // — useful diagnostic ("the compressor sound is louder because…").
  if (!s.in_defrost_now && (s.today_count||0) === 0 && (s.week_count||0) === 0) {
    panel.hidden = true;
    return;
  }
  panel.hidden = false;
  const liveBadge = s.in_defrost_now
    ? "<span style='display:inline-block;margin-left:.5rem;padding:.1rem .45rem;border-radius:.7rem;background:var(--warn);color:#000;font-size:.65rem;font-weight:600;text-transform:uppercase;letter-spacing:.04em'>defrosting now</span>"
    : "";
  const minStr = (s.today_total_min||0).toFixed(1);
  const longestStr = s.longest_today_sec ? Math.round(s.longest_today_sec/60*10)/10 + ' min' : '—';
  const lastAgeStr = (() => {
    if (!s.last_defrost_at) return '—';
    const ageSec = s.uptime_sec - s.last_defrost_at;
    if (ageSec < 60) return `${ageSec} s ago`;
    if (ageSec < 3600) return `${Math.round(ageSec/60)} min ago`;
    if (ageSec < 86400) return `${(ageSec/3600).toFixed(1)} h ago`;
    return `${(ageSec/86400).toFixed(1)} d ago`;
  })();
  panel.innerHTML = `
   <div class='card-title' style='margin-bottom:.4rem'>
    <span>Today's defrosts</span>${liveBadge}
   </div>
   <div style='display:grid;grid-template-columns:repeat(auto-fit,minmax(110px,1fr));gap:.8rem'>
    <div>
     <div style='font-size:.72rem;color:var(--text-3);letter-spacing:.05em;text-transform:uppercase'>Count (24h)</div>
     <div style='font-size:1.55rem;font-weight:600;line-height:1.05;margin-top:.1rem'>${s.today_count||0}</div>
    </div>
    <div>
     <div style='font-size:.72rem;color:var(--text-3);letter-spacing:.05em;text-transform:uppercase'>Total time</div>
     <div style='font-size:1.55rem;font-weight:600;line-height:1.05;margin-top:.1rem'>${minStr}<span style='font-size:.85rem;color:var(--text-2);font-weight:400;margin-left:.2rem'>min</span></div>
    </div>
    <div>
     <div style='font-size:.72rem;color:var(--text-3);letter-spacing:.05em;text-transform:uppercase'>Longest</div>
     <div style='font-size:1.55rem;font-weight:600;line-height:1.05;margin-top:.1rem'>${longestStr}</div>
    </div>
    <div>
     <div style='font-size:.72rem;color:var(--text-3);letter-spacing:.05em;text-transform:uppercase'>Last</div>
     <div style='font-size:1.55rem;font-weight:600;line-height:1.05;margin-top:.1rem'>${lastAgeStr}</div>
    </div>
   </div>
   <p style='color:var(--text-3);font-size:.72rem;margin:.5rem 0 0'>${(s.week_count||0)} defrost cycles over the last 7 days. Detected from refrigerant-reverse signature (flow temp drops below inlet while compressor running). Cold + humid weather → more defrosts.</p>`;
 } catch(e){ /* leave stale UI */ }
}
deferOnLoad(refreshDefrost, 1800);
pollWhenVisible(refreshDefrost, 30000);

function updateTrustLine(devices){
 const trust = $('trustLine');
 if (!trust) return;
 const faulty = devices.filter(d => d.errorCode != null && d.errorCode !== 0);
 const txt = $('trustText'), extra = $('trustExtra');
 const ico = trust.querySelector('.ico');
 // Short-cycling check: surface as a warning state when the compressor
 // has started > 6 times in the last hour. That's the rough mechanical-
 // wear threshold; persistent high counts shorten compressor life. Only
 // shown if no fault — faults take priority.
 const outdoor = devices.find(d => d.type === 'outdoor');
 const cycles = outdoor ? outdoor.cyclesPerHour : null;
 if (faulty.length) {
  trust.hidden = false;
  trust.classList.add('bad');
  ico.style.color = 'var(--bad)';
  ico.querySelector('use').setAttribute('href','/icons.svg#alert');
  const f = faulty[0];
  txt.textContent = `Fault on ${f.address} — error ${f.errorCode}`;
  extra.textContent = '';
 } else if (cycles != null && cycles > 6) {
  trust.hidden = false;
  trust.classList.add('bad');
  ico.style.color = 'var(--warn)';
  ico.querySelector('use').setAttribute('href','/icons.svg#alert');
  txt.textContent = `Short-cycling — ${cycles} compressor starts in the last hour`;
  extra.textContent = '';
 } else {
  trust.hidden = false;
  trust.classList.remove('bad');
  ico.style.color = 'var(--ok)';
  ico.querySelector('use').setAttribute('href','/icons.svg#check');
  txt.textContent = 'System healthy';
  // Surface cycles inline when present but below the threshold — it's
  // not bad news, just useful context for the curious.
  const parts = [];
  if (statusCache && statusCache.uptime) parts.push(`up ${statusCache.uptime}`);
  if (cycles != null && cycles > 0) parts.push(`${cycles} starts/hr`);
  extra.textContent = parts.join(' · ');
 }
}
// Running-cost cache. Used by both the system-status strip and the
// compact "today" row at the bottom of the dashboard.
let costCache = null;
async function refreshCostCache(){
 try { costCache = await (await fetch('/api/cost/status')).json(); } catch(e){}
}
// Visible in the TODAY card but a placeholder shows while loading.
deferOnLoad(refreshCostCache, 200);
pollWhenVisible(refreshCostCache, 30000);

// Today panel — promoted from a one-line summary to a real glanceable
// panel sitting under the device heroes. Three big numbers (cost / kWh /
// SCOP) with small labels above each, in the editorial serif. Whole
// panel is a link into /diagnostics where the breakdown lives.
function todayRow(devices){
 const c = costCache;
 const outdoor = devices.find(x => x.type==='outdoor');
 const indoor  = devices.find(x => x.type==='indoor');
 const cells = [];
 if (c) {
  const today = (c.todayPence/100).toFixed(2);
  cells.push(`<div class='today-cell'><span class='today-cell-label'>Cost</span><span class='today-cell-val'>£${today}</span></div>`);
  const kwh = (c.peakKwh + c.offPeakKwh).toFixed(1);
  cells.push(`<div class='today-cell'><span class='today-cell-label'>Used</span><span class='today-cell-val'>${kwh}<span class='today-cell-unit'>kWh</span></span></div>`);
 }
 const gen = indoor && indoor.energyGeneratedKwh;
 const con = outdoor && outdoor.energyKwh;
 if (gen != null && con != null && con > 0) {
  cells.push(`<div class='today-cell'><span class='today-cell-label'>SCOP</span><span class='today-cell-val'>${(gen/con).toFixed(2)}</span></div>`);
 }
 if (cells.length === 0) return '';
 // Per-mode breakdown bar (heating / DHW / defrost / standby), only
 // when we have data for at least two modes. Shows where today's £
 // went without a chart.
 let breakdown = '';
 if (c && (c.heatingKwh != null || c.dhwKwh != null)) {
  const h = +c.heatingKwh||0, d = +c.dhwKwh||0, f = +c.defrostKwh||0, s = +c.standbyKwh||0;
  const total = h + d + f + s;
  if (total > 0.1) {
   const pct = v => Math.max(0, (v / total) * 100);
   const pk = c.peakRate || 30, op = c.offPeakRate || 8;
   // Per-mode cost: when the device reports the (mode, tariff) split
   // (v0.8.3+), price each mode at its actual tariff at time of use.
   // Heating that ran on peak hours pays peak rate; DHW that ran
   // overnight pays off-peak. Falls back to the v0.8.2 blended rate
   // (todayPence / totalKwh) on older devices that don't expose the
   // per-tariff buckets.
   const hasSplit = c.heatingPeakKwh != null;
   let pence;
   if (hasSplit) {
    const cell = (pkKwh, opKwh) => Math.round((+pkKwh||0) * pk + (+opKwh||0) * op);
    const perMode = {
     heating: cell(c.heatingPeakKwh, c.heatingOffPeakKwh),
     dhw:     cell(c.dhwPeakKwh,     c.dhwOffPeakKwh),
     defrost: cell(c.defrostPeakKwh, c.defrostOffPeakKwh),
     standby: cell(c.standbyPeakKwh, c.standbyOffPeakKwh),
    };
    pence = (kind) => perMode[kind] || 0;
   } else {
    const effRate = total > 0 && c.todayPence != null
      ? (+c.todayPence) / total
      : (pk + op) / 2;
    pence = (kind, v) => Math.round(v * effRate);
   }
   const items = [
    {k:'heating', l:'Heating', v:h, c:'var(--hot)'},
    {k:'dhw',     l:'Hot water', v:d, c:'var(--accent)'},
    {k:'defrost', l:'Defrost', v:f, c:'var(--warn)'},
    {k:'standby', l:'Standby', v:s, c:'var(--text-3)'},
   ].filter(x => x.v > 0.05);
   const bar = items.map(x => `<span style='flex:${pct(x.v).toFixed(2)};background:${x.c}' title='${x.l} ${x.v.toFixed(1)} kWh (${pence(x.k, x.v)}p)'></span>`).join('');
   const legend = items.map(x => `<span class='today-leg'><span class='dot' style='background:${x.c}'></span>${x.l} ${pence(x.k, x.v)}p</span>`).join('');
   breakdown = `<div class='today-bar'>${bar}</div><div class='today-legend'>${legend}</div>`;
  }
 }
 return `<a class='today-panel' href='/diagnostics'>
  <div class='today-head'><span class='today-head-label'>Today</span><span class='today-head-arrow'>→</span></div>
  <div class='today-cells'>${cells.join('')}</div>
  ${breakdown}
 </a>`;
}

// (Old scopBlock and costBlock removed — replaced by todayRow above.
//  Their data is still served via /api/cost/status and /api/live;
//  /diagnostics is where you go for the full breakdown.)
function faultBanner(devices){
 const faulty = devices.filter(d => d.errorCode != null && d.errorCode !== 0);
 if (faulty.length === 0) return '';
 return faulty.map(d => `<div class='callout bad' style='margin-bottom:1rem'>
  <strong>Heat-pump fault on ${d.address}.</strong> Error code <code>${d.errorCode}</code>. Check the indoor unit display and the Samsung error reference.
 </div>`).join('');
}

// On the home page only the indoor unit becomes a hero card and the
// outdoor unit feeds the app bar. Anything else seen on the bus
// (wired remotes, third-party sensors, accessory addresses like
// 62.00.xx) is real but not useful as a glanceable card — full
// per-address detail is on /diagnostics.
function renderDevice(d){
 return '';
}

function recordHistory(j){
 // Push samples for any tracked metric on each refresh. Combines all
 // devices into one set of keyed series — only one indoor + one outdoor
 // typical, so naming collisions don't happen.
 for (const d of j.devices) {
  for (const k of ['roomTemp','targetTemp','outdoorTemp','evaIn','evaOut',
                   'flowTarget','flowActual','waterInlet','tankTemp',
                   'dhwTarget','powerW','energyKwh','currentA','voltageV',
                   'humidity']) {
   pushSample(k, d[k]);
  }
  // Track outdoor heat/cool capability for the mode picker.
  if (d.type === 'outdoor' && d.heatCool != null) heatingCapability = d.heatCool;
 }
 saveHistory();
}

let heroIndoor = null;

// First-paint skeleton — fills the dashboard with placeholder structure so
// the page is visibly complete from frame 1, instead of showing an empty
// frame for the ~1-2 s before /api/live returns. Real renderers replace
// these on the first successful refresh().
function renderSkeleton(){
 const skel = (w, cls) => `<span class='skel${cls?' '+cls:''}' style='width:${w}'></span>`;
 // Why banner — neutral dot + "Connecting…" until updateAppBar fills it.
 const wb = $('whyBanner');
 if (wb) {
  wb.hidden = false;
  const txt = $('whyText'); if (txt) txt.textContent = 'Connecting…';
  const btn = $('awayBtn');  if (btn) btn.hidden = true;
 }
 // Two hero card skeletons. Markup mirrors heatingBlock/dhwBlock closely
 // so the layout doesn't shift when the real cards swap in.
 const heroSkel = (label, icon) => `
  <div class='card hero-card'>
   <div class='hero-head'>
    <div class='hero-head-left'>
     <div class='hero-head-label'><svg class='ico'><use href='/icons.svg#${icon}'/></svg> ${label}</div>
     <div class='hero-state muted'>${skel('8em')}</div>
     <div class='hero-now'>${skel('6em')}</div>
    </div>
    <span class='hero-chev'><svg class='ico'><use href='/icons.svg#arrow-right'/></svg></span>
   </div>
   <div class='hero-section'>
    <div style='padding:.4rem 0'>${skel('100%','xl')}</div>
   </div>
  </div>`;
 const dev = $('devices');
 if (dev) dev.innerHTML = heroSkel('HOT WATER', 'droplet') + heroSkel('HEATING', 'flame');
 // Week panel — 7 vertical shimmer bars at varying heights.
 const wp = $('weekPanel');
 if (wp) {
  wp.hidden = false;
  const heights = [38, 26, 44, 32, 50, 28, 40];
  const bars = heights.map(h => `<div class='week-bar'><div class='week-bar-fill skel' style='height:${h}px'></div><div class='week-bar-day'>·</div></div>`).join('');
  wp.innerHTML = `<div class='week-head'><span class='week-label'>Last 7 days</span><span class='week-cop'>${skel('5em')}</span></div>
   <div class='week-bars-wrap'><div class='week-bars'>${bars}</div></div>`;
 }
 // Trust line stays hidden in skeleton — surfaces once we know whether
 // the system is healthy or faulted, otherwise "Connecting…" alongside
 // the "Connecting…" why-banner reads as duplicated noise.
}
renderSkeleton();

async function refresh(){
 try{
  const j=await (await fetch('/api/live')).json();
  if (!j.devices.length){
   $('devices').innerHTML='';
   $('heroSlot').innerHTML='';
   $('emptyState').hidden=false;
   return;
  }
  $('emptyState').hidden=true;
  recordHistory(j);
  const indoor = j.devices.find(x => x.type==='indoor');
  const rest = j.devices.filter(x => x !== indoor);
  if (indoor) {
   updateAppBar(j.devices);
   updateTrustLine(j.devices);
   const fault    = faultBanner(j.devices);
   // Skip rebuilding #devices while the user is touching any input —
   // see isUserEditing() in UI_EDIT_GUARD. The app bar + trust line
   // above still update, but the hero cards (DHW slider, heating
   // slider, ± steppers) stay put until the user is done editing.
   if (!isUserEditing()) {
    // Hero row wraps the two cards so the >=900px breakpoint can
    // place them side-by-side. On phones .hero-row falls back to
    // a plain block, identical to the old single-column stack.
    const heroes   = `<div class='hero-row'>${dhwBlock(indoor)}${heatingBlock(indoor)}</div>`;
    const others   = rest.map(renderDevice).filter(Boolean).join('');
    const modes    = renderModesCard(j.devices);
    const summary  = todayRow(j.devices);
    $('devices').innerHTML = fault + heroes + others + modes + summary;
   }
   renderPerfPanel(j.devices);
  } else {
   updateAppBar(j.devices);
   updateTrustLine(j.devices);
   $('devices').innerHTML = faultBanner(j.devices) + rest.map(renderDevice).filter(Boolean).join('') + todayRow(j.devices);
   renderPerfPanel(j.devices);
   document.body.dataset.mode = 'idle';
  }
 } catch(e) {
  // Surface render errors in DevTools so future regressions don't
  // hide behind a silent catch — used to mask things like the
  // serve.py stale-routes 404 that left the dashboard blank for
  // several commits. Doesn't toast (refresh() runs every 2 s, a
  // user-facing toast would spam) but the console.warn is enough
  // for debugging via Inspect → Console.
  console.warn('dashboard refresh failed:', e);
 }
}
// Main /api/live poll — initial call kept on critical path (hero
// cards depend on it). Subsequent cadence wrapped in pollWhenVisible
// so the device gets a break when the tab is backgrounded, and a
// snap-refresh when the user comes back.
refresh(); pollWhenVisible(refresh, 2000);

// ─── Update banner ──────────────────────────────────────────────────────
// Polls /api/update/status every 5 min. Renders the top banner only
// when newAvailable is true. Install button POSTs to /api/update/install
// and then shows "installing…" until the device reboots (the page just
// stops responding at that point — normal end state).
async function refreshUpdateBanner(){
 try {
  const b = $('updateBanner');
  if (!b) return;
  // Marketing-screenshot mode (`?nochrome=1` set by scripts/screenshots.sh):
  // force-hide the update banner so the dashboard hero shot doesn't have
  // an attention-stealing "Update available" card. The /config/firmware
  // page still shows its own panel — that's where updates belong.
  if (new URLSearchParams(location.search).get('nochrome')) {
    b.hidden = true; return;
  }
  const j = await (await fetch('/api/update/status')).json();
  if (!j.newAvailable) { b.hidden = true; return; }
  b.hidden = false;
  // Strip the git-describe suffix ("-N-gHASH-dirty") for display —
  // SemVer base only. Mirrors the helper on /config landing.
  const semverBase = v => (v || '').replace(/-\d+-g[0-9a-f]+(-dirty)?$/, '');
  $('updateLatest').textContent  = 'v' + semverBase(j.latest);
  $('updateCurrent').textContent = 'v' + semverBase(j.current);
  // Inline highlights from the manifest, if any. Plain newline-split
  // bullets — no markdown rendering on the device side, by design.
  const hl = $('updateHighlights');
  const lines = (j.notes || '').split('\n').map(s => s.trim()).filter(Boolean);
  if (lines.length) {
   hl.innerHTML = lines.map(l => `<li>${l.replace(/[<&]/g, c => c === '<' ? '&lt;' : '&amp;')}</li>`).join('');
   hl.hidden = false;
  } else {
   hl.hidden = true;
  }
  $('updateReleased').textContent = j.released ? new Date(j.released).toLocaleDateString() : '—';
  $('updateNotesLink').href = j.notesUrl || 'https://heatsync.dev/reference/changelog/';
  // Banner button always hands off to /update — that page owns the
  // full-screen progress overlay with reboot-detection + version
  // verification. `?install=auto` tells /update to start the install
  // immediately (user already chose Install from the banner so we
  // skip the confirm). If an install is already in progress, just
  // navigate without the auto flag — /update detects the running
  // install on load and enters the overlay.
  if (j.installing) {
   $('updateProgress').hidden = false;
   $('updateInstallBtn').disabled = false;
   $('updateInstallBtn').textContent = 'View progress →';
   $('updateInstallBtn').dataset.target = '/update';
  } else {
   $('updateProgress').hidden = true;
   $('updateInstallBtn').disabled = false;
   $('updateInstallBtn').textContent = 'Install';
   $('updateInstallBtn').dataset.target = '/update?install=auto';
  }
 } catch(e){}
}
document.addEventListener('click', (ev) => {
 if (ev.target.id !== 'updateInstallBtn') return;
 const target = ev.target.dataset.target || '/update?install=auto';
 window.location.href = target;
});
// 2026-06-16: deferred from on-load — was the slowest critical-path
// resource at 1066 ms (HTTPS fetch to update manifest), and the user
// can't act on the result until well after first paint anyway.
deferOnLoad(refreshUpdateBanner, 2000);
pollWhenVisible(refreshUpdateBanner, 5 * 60 * 1000);

// DHW + heating settings now live on /hot-water and /heating
// respectively (Phase C), and the off-peak window moved to /config
// → Tariffs (Phase D). Dashboard no longer mounts those modals.
)JS";

namespace routes::dashboard {

void registerRoutes(WebServer &server) {
    server.on("/dashboard.js", HTTP_GET, [](){
        serveGzippedJs(DASHBOARD_PAGE_JS_GZ, DASHBOARD_PAGE_JS_GZ_LEN);
    });
}

}   // namespace routes::dashboard
