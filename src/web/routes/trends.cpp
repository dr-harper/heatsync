// /trends — multi-panel time-series dashboard backed by the PSRAM
// telemetry rings. uPlot for the chart engine; HSHIST00 decoder in JS
// pulls binary samples from /api/history.

#include "src/web/routes/trends.h"
#include "src/web/web_helpers.h"
#include "src/web/ui_styles.h"
#include "src/build/web_assets_gz.h"

namespace routes::trends {

static const char TRENDS_HTML[] PROGMEM =
    UI_HEAD("Trends — HeatSync")
    R"H(<link rel='stylesheet' href='/uplot.css'>
<body><div class='app wide'>
)H"
    UI_BRAND_NAV
    UI_SUBTABS
    R"H(

<h1 class='hero'>Trends</h1>
<p class='hero-sub'>Sensor histories from the device's PSRAM rings. Pick a time range — drag-select on any chart to zoom; double-click to reset.</p>

<div class='card' style='padding:.6rem .9rem'>
 <div class='btn-row' style='gap:.4rem;flex-wrap:wrap'>
  <button class='btn ghost rng' data-rng='3600'   style='padding:.35rem .8rem;font-size:.82rem'>1 hour</button>
  <button class='btn primary rng' data-rng='86400'  style='padding:.35rem .8rem;font-size:.82rem'>24 hours</button>
  <button class='btn ghost rng' data-rng='604800' style='padding:.35rem .8rem;font-size:.82rem'>7 days</button>
  <span style='flex:1'></span>
  <span class='chip muted' id='rngStatus'>loading…</span>
 </div>
</div>

<div class='card'>
 <div class='card-title'><span>Water &amp; flow temperatures</span></div>
 <p style='color:var(--text-2);font-size:.82rem;margin:.1rem 0 .5rem'>flowActual = leaving water, waterInlet = returning. Δ between them is the heat delivered.</p>
 <div id='chartFlow' style='width:100%;height:260px'></div>
</div>

<div class='card'>
 <div class='card-title'><span>Compressor &amp; power</span></div>
 <p style='color:var(--text-2);font-size:.82rem;margin:.1rem 0 .5rem'>compFreq on the left axis (Hz, modulation), powerW on the right axis (electrical input).</p>
 <div id='chartComp' style='width:100%;height:240px'></div>
</div>

<div class='card'>
 <div class='card-title'><span>Tank &amp; room</span></div>
 <p style='color:var(--text-2);font-size:.82rem;margin:.1rem 0 .5rem'>DHW tank temperature vs target, plus room temperature. Recovery cycles show as clear ramps.</p>
 <div id='chartIndoor' style='width:100%;height:240px'></div>
</div>

<div class='card'>
 <div class='card-title'><span>Outdoor &amp; efficiency</span></div>
 <p style='color:var(--text-2);font-size:.82rem;margin:.1rem 0 .5rem'>Outdoor air temperature on the left axis (°C), coefficient of performance on the right. COP gated by power threshold.</p>
 <div id='chartOutdoor' style='width:100%;height:240px'></div>
</div>

</div>
<script src='/uplot.js'></script>
<script src='/trends.js'></script>
</body></html>)H";

static const char TRENDS_PAGE_JS[] PROGMEM = R"JS(
// /trends — multi-panel time-series viewer.
// Stage 1 of task #178. Single time range, no defrost overlay yet — those
// come in subsequent commits. The HSHIST00 decoder is shared with the
// dashboard sparklines so we know the wire format is solid.

const $ = id => document.getElementById(id);

let bootEpochMs = null;   // set once at page load via /api/diagnose
let currentRangeSec = 86400;     // default: last 24 h
const charts = {};

// Decode binary HSHIST00 → [[tsMs, value], ...].
// Header: 'HSHIST00' (8 B) + u16_be record count. Each record is
// i32_be timestamp_sec (since boot) + i32_be value×100. INT32_MIN
// is the "no-value" sentinel.
async function fetchHist(metric, sinceSec, res){
 const url = `/api/history?metric=${encodeURIComponent(metric)}`
   + (sinceSec ? `&since=${sinceSec}` : '')
   + (res      ? `&res=${res}`        : '');
 const r = await fetch(url);
 if (!r.ok) return [];
 const buf = await r.arrayBuffer();
 if (buf.byteLength < 10) return [];
 const dv = new DataView(buf);
 const sig = String.fromCharCode(...new Uint8Array(buf, 0, 8));
 if (sig !== 'HSHIST00') return [];
 const n = dv.getUint16(8, false);
 const out = [];
 for (let i = 0; i < n; i++){
  const off = 10 + i*8;
  const ts = dv.getUint32(off, false);
  const v  = dv.getInt32(off + 4, false);
  if (v === -0x80000000) continue;
  out.push([bootEpochMs/1000 + ts, v / 100]);   // uPlot wants seconds-epoch
 }
 return out;
}

// Auto-pick the resolution the device should serve given the requested
// window. Matches the device-side `res=auto` heuristic but predictable
// for the panel-rendering code.
function pickRes(rangeSec){
 if (rangeSec <= 3600)   return 'sec';
 if (rangeSec <= 86400)  return 'min';
 return 'hr';
}

// Build the {x, y1, y2, ...} arrays uPlot needs from a list of
// [metric, samples] pairs. Aligns on x by merging timestamps —
// samples may not be exactly co-timestamped because each metric is
// sampled independently. Cheap merge: sort union of x, look up each
// y by nearest neighbour. Good enough at 1-min res or coarser.
function alignSeries(seriesByMetric){
 // Build sorted union of timestamps.
 const xSet = new Set();
 for (const samples of Object.values(seriesByMetric)) {
  for (const [t, _v] of samples) xSet.add(t);
 }
 const xs = Array.from(xSet).sort((a,b) => a - b);
 const result = { x: xs };
 for (const [metric, samples] of Object.entries(seriesByMetric)) {
  // Build index of t -> v for fast lookup. Where a metric has no
  // sample at this exact x we leave null (uPlot draws a gap).
  const m = new Map(samples);
  result[metric] = xs.map(t => m.has(t) ? m.get(t) : null);
 }
 return result;
}

// uPlot config helper — common look across all panels.
function panelOpts(width, height, series){
 return {
  width: width,
  height: height,
  cursor: { sync: { key: 'trends' } },   // crosshair syncs across panels
  legend: { live: true },
  scales: { x: { time: true } },
  series: series,
  axes: [
   { stroke: 'var(--text-2)', grid: { stroke: 'var(--border)' } },
   { stroke: 'var(--text-2)', grid: { stroke: 'var(--border)' } },
  ],
 };
}

// Generic single-axis panel — N metrics, all in same units.
async function renderSingleAxis(slot, metrics, colors, labels){
 const res = pickRes(currentRangeSec);
 const results = {};
 await Promise.all(metrics.map(async (m, i) => {
  results[m] = await fetchHist(m, currentRangeSec, res);
 }));
 const aligned = alignSeries(results);
 const data = [aligned.x, ...metrics.map(m => aligned[m])];
 const el = $(slot);
 if (data[0].length === 0) {
  el.innerHTML = '<p style="color:var(--text-3);padding:1.2rem;text-align:center">No data in this range yet.</p>';
  return;
 }
 const series = [
  {},  // x axis placeholder
  ...metrics.map((m, i) => ({
   label: labels[i] || m,
   stroke: colors[i],
   width: 1.6,
   spanGaps: false,
  })),
 ];
 if (charts[slot]) charts[slot].destroy();
 const rect = el.getBoundingClientRect();
 const opts = panelOpts(rect.width, parseInt(el.style.height) || 240, series);
 charts[slot] = new uPlot(opts, data, el);
}

// Dual-axis panel — series split into left (axis 0) and right (axis 1).
async function renderDualAxis(slot, leftMetrics, rightMetrics, leftColors, rightColors, leftLabels, rightLabels, leftUnit, rightUnit){
 const res = pickRes(currentRangeSec);
 const allMetrics = [...leftMetrics, ...rightMetrics];
 const results = {};
 await Promise.all(allMetrics.map(async m => {
  results[m] = await fetchHist(m, currentRangeSec, res);
 }));
 const aligned = alignSeries(results);
 const data = [aligned.x, ...allMetrics.map(m => aligned[m])];
 const el = $(slot);
 if (data[0].length === 0) {
  el.innerHTML = '<p style="color:var(--text-3);padding:1.2rem;text-align:center">No data in this range yet.</p>';
  return;
 }
 const series = [
  {},
  ...leftMetrics.map((m, i) => ({
   label: leftLabels[i],  stroke: leftColors[i],  width: 1.6, scale: 'L',
  })),
  ...rightMetrics.map((m, i) => ({
   label: rightLabels[i], stroke: rightColors[i], width: 1.6, scale: 'R',
  })),
 ];
 if (charts[slot]) charts[slot].destroy();
 const rect = el.getBoundingClientRect();
 const opts = {
  ...panelOpts(rect.width, parseInt(el.style.height) || 240, series),
  scales: {
   x: { time: true },
   L: { auto: true },
   R: { auto: true },
  },
  axes: [
   { stroke: 'var(--text-2)', grid: { stroke: 'var(--border)' } },
   { scale: 'L', stroke: 'var(--text-2)', grid: { stroke: 'var(--border)' },
     label: leftUnit },
   { scale: 'R', side: 1, stroke: 'var(--text-2)', grid: { show: false },
     label: rightUnit },
  ],
 };
 charts[slot] = new uPlot(opts, data, el);
}

async function renderAll(){
 $('rngStatus').textContent = 'loading…';
 // 1. Anchor bootEpochMs from /api/diagnose if we don't have it.
 if (bootEpochMs === null) {
  try {
   const d = await (await fetch('/api/diagnose')).json();
   bootEpochMs = Date.now() - d.system.uptimeSec * 1000;
  } catch(e) { bootEpochMs = Date.now(); }
 }
 await Promise.all([
  renderSingleAxis('chartFlow',
   ['flowActual', 'waterInlet', 'flowTarget'],
   ['#60a5fa', '#f59e0b', '#94a3b8'],
   ['flow out (°C)', 'water in (°C)', 'target (°C)']),
  renderDualAxis('chartComp',
   ['compFreq'], ['powerW'],
   ['#a78bfa'],  ['#ef4444'],
   ['compressor (Hz)'], ['power (W)'],
   'Hz', 'W'),
  renderSingleAxis('chartIndoor',
   ['tankTemp', 'dhwTarget', 'roomTemp'],
   ['#fb923c', '#fbbf24', '#34d399'],
   ['tank (°C)', 'DHW target (°C)', 'room (°C)']),
  renderDualAxis('chartOutdoor',
   ['outdoorTemp'], ['cop'],
   ['#38bdf8'],    ['#22c55e'],
   ['outdoor (°C)'], ['COP'],
   '°C', 'COP'),
 ]);
 const labelMap = { 3600: 'last 1 h · sec res', 86400: 'last 24 h · min res', 604800: 'last 7 d · hr res' };
 $('rngStatus').textContent = labelMap[currentRangeSec] || 'loaded';
}

// Wire time-range buttons.
document.querySelectorAll('.rng').forEach(b => b.addEventListener('click', () => {
 currentRangeSec = parseInt(b.dataset.rng);
 document.querySelectorAll('.rng').forEach(x => x.classList.replace('primary','ghost'));
 b.classList.replace('ghost','primary');
 renderAll();
}));

// Re-layout on window resize so charts stay full-width.
let resizeTimer = null;
window.addEventListener('resize', () => {
 clearTimeout(resizeTimer);
 resizeTimer = setTimeout(renderAll, 200);
});

renderAll();
)JS";

void registerRoutes(WebServer &server) {
    server.on("/trends", HTTP_GET, [](){
        if (!requireAuth()) return;
        sendHtml(TRENDS_HTML_GZ, TRENDS_HTML_GZ_LEN);
    });
    server.on("/trends.js", HTTP_GET, [](){
        serveGzippedJs(TRENDS_PAGE_JS_GZ, TRENDS_PAGE_JS_GZ_LEN);
    });
    // Vendored uPlot — served once, browser-cached. Long max-age since the
    // library URL changes every build only if we bump the version.
    // Use ::server (the global from web_server.cpp) inside lambdas; the
    // function parameter `server` shadows it but globals stay reachable
    // via the scope-resolution operator.
    server.on("/uplot.js", HTTP_GET, [](){
        ::server.sendHeader("Cache-Control", "public, max-age=86400");
        ::server.sendHeader("Content-Encoding", "gzip");
        ::server.send_P(200, "application/javascript",
                        reinterpret_cast<PGM_P>(UPLOT_JS_GZ), UPLOT_JS_GZ_LEN);
    });
    server.on("/uplot.css", HTTP_GET, [](){
        ::server.sendHeader("Cache-Control", "public, max-age=86400");
        ::server.sendHeader("Content-Encoding", "gzip");
        ::server.send_P(200, "text/css",
                        reinterpret_cast<PGM_P>(UPLOT_CSS_GZ), UPLOT_CSS_GZ_LEN);
    });
}

}   // namespace routes::trends
