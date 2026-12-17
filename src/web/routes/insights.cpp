// /insights — extracted from web_server.cpp as part of Phase C.1 (2026-05-29).

#include "src/web/routes/insights.h"
#include "src/web/web_helpers.h"
#include "src/web/ui_styles.h"
#include "src/build/web_assets_gz.h"

namespace routes::insights {

// ─── /insights — heat-loss + thermal-mass page ─────────────────────────────
// Fitted 1R1C model of the building, derived continuously from bus data.
// Three headline numbers (U, τ, C) + a scatter (samples vs ΔT) +
// cool-down event history with per-event fitted τ. Slot under Engineer.
static const char INSIGHTS_HTML[] PROGMEM =
    UI_HEAD("Insights — HeatSync")
    R"H(<body><div class='app wide'>
)H"
    UI_BRAND_NAV
    UI_SUBTABS
    R"H(

<h1 class='hero'>Building insights</h1>
<p class='hero-sub'>Your building's heat-loss coefficient (U), thermal mass (C), and time constant (τ), fitted continuously from how the heat pump actually behaves. <a href='/heatsync/reference/heat-loss/' target='_blank' style='color:var(--accent)'>How this works →</a></p>

<div id='headline'></div>

<div class='card' id='scatterCard' hidden>
 <div class='card-title'><span>Steady-state samples</span><span class='chip muted' id='scatterCount'>—</span></div>
 <p style='color:var(--text-2);font-size:.86rem;margin:0 0 .6rem'>Each point is a settled-state sample: thermal output (W) vs indoor−outdoor temperature delta (K). The line is your fitted heat-loss coefficient — its slope is U.</p>
 <div id='scatter'></div>
</div>

<div class='card' id='eventsCard' hidden>
 <div class='card-title'><span>Cool-down events</span><span class='chip muted' id='eventsCount'>—</span></div>
 <p style='color:var(--text-2);font-size:.86rem;margin:0 0 .6rem'>Overnight (or daytime DHW-only) periods where the heating was off long enough for the building to drift toward outdoor. The exponential decay rate gives τ for each event.</p>
 <div id='events'></div>
</div>

<div class='card'>
 <div class='card-title'><span>What this captures (and what it doesn't)</span></div>
 <p style='color:var(--text-2);font-size:.86rem;margin:0 0 .4rem'>
  <strong>The W/K we report is heat <em>attributed to the heat pump</em></strong> — so true building heat loss is slightly higher because solar gain through windows, body heat from occupants, cooking, and electrical appliances all add heat we don't measure. For UK housing typically 50-150 W of unmeasured "internal gains" per occupied home; expect the true U to be 10-20% above our number.
 </p>
 <p style='color:var(--text-2);font-size:.86rem;margin:0 0 .4rem'>
  <strong>Wind / driving rain skew it too.</strong> Stormy days lose more heat than the simple ΔT model predicts. We smooth across many samples to dilute this, but a single very windy week will pull the average up.
 </p>
 <p style='color:var(--text-2);font-size:.86rem;margin:0 0 .4rem'>
  <strong>τ improves with idle periods.</strong> Houses that heat 24/7 give us no cool-down events to fit. If you have an overnight setback or shoulder-season idle hours, τ converges in a few days.
 </p>
 <p style='color:var(--text-2);font-size:.86rem;margin:0'>
  The model is "1R1C" — single resistor + single capacitance lumping the whole building into one thermal mass. UFH installs with a heavy concrete slab actually have two masses (quick air, slow slab); we report an average. See the <a href='/heatsync/reference/heat-loss/' target='_blank' style='color:var(--accent)'>docs</a> for the full story.
 </p>
</div>

</div>
<script src='/insights.js'></script>
</body></html>)H";

static const char INSIGHTS_PAGE_JS[] PROGMEM = R"JS(
const $=id=>document.getElementById(id);

function buildingStockHint(u){
 if (u == null || isNaN(u)) return '';
 if (u < 80)   return 'Passivhaus territory — exceptional';
 if (u < 150)  return 'Very well insulated (modern build / deep retrofit)';
 if (u < 250)  return 'Average modern UK home';
 if (u < 400)  return 'Typical pre-2000 UK semi / detached';
 if (u < 600)  return 'Older / leaky — insulation work likely worth it';
 return 'Substantial heat loss — large retrofit upside';
}
function preheatHint(tau){
 if (tau == null || isNaN(tau)) return '';
 if (tau < 10)  return 'Low thermal mass — pre-heating is futile, heat dumps fast';
 if (tau < 25)  return 'Moderate — modest pre-heat possible, ~30% load shift achievable';
 if (tau < 50)  return 'High mass — substantial pre-heat works, big tariff wins available';
 return 'Very high mass (slab dominated) — could heat once per off-peak window and coast';
}
function fmtNum(v, d){ return (v == null || isNaN(v)) ? '—' : (+v).toFixed(d); }
function confChip(c){
 if (c == null || isNaN(c)) return `<span class='chip muted'>no data</span>`;
 if (c < 0.2) return `<span class='chip muted'>thin</span>`;
 if (c < 0.5) return `<span class='chip warn'>building</span>`;
 if (c < 0.8) return `<span class='chip'>good</span>`;
 return `<span class='chip ok'>strong</span>`;
}

async function refreshHeadline(){
 try {
  const j = await (await fetch('/api/heat-loss/state')).json();
  if (!j.ready) {
   $('headline').innerHTML = `<div class='card'>
    <div class='card-title'><span>Still collecting</span></div>
    <p style='color:var(--text-2);font-size:.92rem;margin:0 0 .4rem'>The analyser needs at least 30 valid samples (compressor on, no DHW/defrost, settled room and outdoor temps) to produce a first estimate, and 3 cool-down events for τ.</p>
    <p style='color:var(--text-3);font-size:.82rem;margin:0'>Come back in a day or two — the page will fill itself in.</p>
   </div>`;
   $('scatterCard').hidden = true;
   $('eventsCard').hidden = true;
   return;
  }
  const days = j.firstSampleEpoch
    ? Math.max(1, Math.floor((Date.now()/1000 - j.firstSampleEpoch) / 86400))
    : 0;
  const stockHint   = buildingStockHint(j.U);
  const preheatTxt  = preheatHint(j.tau);
  $('headline').innerHTML = `
   <div class='card' style='padding:1.1rem 1.2rem'>
    <div style='display:grid;grid-template-columns:repeat(auto-fit, minmax(180px, 1fr));gap:1.1rem;margin-bottom:.6rem'>
     <div>
      <div class='section-eyebrow'>Heat loss</div>
      <div style='font-size:2rem;font-weight:600;line-height:1.05;margin-top:.15rem'>${fmtNum(j.U, 0)}<span style='font-size:1rem;color:var(--text-2);font-weight:400;margin-left:.2rem'>W/K</span></div>
      <div style='margin-top:.25rem'>${confChip(j.confidence_U)}</div>
     </div>
     <div>
      <div class='section-eyebrow'>Time constant</div>
      <div style='font-size:2rem;font-weight:600;line-height:1.05;margin-top:.15rem'>${fmtNum(j.tau, 1)}<span style='font-size:1rem;color:var(--text-2);font-weight:400;margin-left:.2rem'>h</span></div>
      <div style='margin-top:.25rem'>${confChip(j.confidence_tau)}</div>
     </div>
     <div>
      <div class='section-eyebrow'>Thermal mass</div>
      <div style='font-size:2rem;font-weight:600;line-height:1.05;margin-top:.15rem'>${fmtNum(j.C, 1)}<span style='font-size:1rem;color:var(--text-2);font-weight:400;margin-left:.2rem'>MJ/K</span></div>
      <div style='margin-top:.25rem;font-size:.78rem;color:var(--text-3)'>= U × τ</div>
     </div>
    </div>
    ${stockHint  ? `<p style='color:var(--text-2);font-size:.88rem;margin:.4rem 0 .15rem'><strong>Building benchmark.</strong> ${stockHint}.</p>` : ''}
    ${preheatTxt ? `<p style='color:var(--text-2);font-size:.88rem;margin:.15rem 0 0'><strong>Pre-heat potential.</strong> ${preheatTxt}.</p>` : ''}
    <p style='color:var(--text-3);font-size:.78rem;margin:.6rem 0 0'>Based on ${j.totalSamples.toLocaleString()} steady-state samples over ${days} day${days===1?'':'s'} · ${j.eventCount} cool-down event${j.eventCount===1?'':'s'} fitted.</p>
   </div>`;
 } catch(e){
  $('headline').innerHTML = `<div class='card callout bad'>Couldn't load: ${e.message}</div>`;
 }
}

async function refreshScatter(){
 try {
  const j = await (await fetch('/api/heat-loss/bins')).json();
  if (!j.bins || j.bins.length === 0) return;
  const pts = j.bins
    .map((b, i) => ({ dT: i + 0.5, avgW: b.count > 0 ? b.sumW / b.count : null, n: b.count }))
    .filter(p => p.avgW != null);
  if (pts.length < 2) { $('scatterCard').hidden = true; return; }
  $('scatterCard').hidden = false;
  $('scatterCount').textContent = pts.reduce((s,p)=>s+p.n,0).toLocaleString() + ' samples in ' + pts.length + ' bins';
  const maxDT = Math.max(...pts.map(p => p.dT)) + 1;
  const maxW  = Math.max(...pts.map(p => p.avgW)) * 1.1;
  const W=520, H=200, padL=42, padR=10, padT=10, padB=24;
  const xPx = v => padL + (v / maxDT) * (W - padL - padR);
  const yPx = v => H - padB - (v / maxW) * (H - padT - padB);
  const dots = pts.map(p => {
   const r = Math.min(8, Math.max(2.5, Math.sqrt(p.n) * 0.6));
   return `<circle cx='${xPx(p.dT).toFixed(1)}' cy='${yPx(p.avgW).toFixed(1)}' r='${r.toFixed(1)}' fill='var(--accent)' opacity='.7'/>`;
  }).join('');
  // Fitted line y = U·x through origin (only if U > 0).
  const u = j.U;
  const line = (u && u > 0)
    ? `<line x1='${xPx(0)}' y1='${yPx(0).toFixed(1)}' x2='${xPx(maxDT).toFixed(1)}' y2='${yPx(u * maxDT).toFixed(1)}' stroke='var(--hot)' stroke-width='1.8' stroke-dasharray='4 3'/>`
    : '';
  const xTicks = [0, maxDT/2, maxDT].map(v => `<text x='${xPx(v).toFixed(0)}' y='${H-padB+14}' text-anchor='middle' font-size='10' fill='var(--text-3)'>${v.toFixed(0)} K</text>`).join('');
  const yTicks = [0, maxW/2, maxW].map(v => `<text x='${padL-6}' y='${(yPx(v)+3).toFixed(0)}' text-anchor='end' font-size='10' fill='var(--text-3)'>${(v/1000).toFixed(1)} kW</text>`).join('');
  $('scatter').innerHTML = `<svg viewBox='0 0 ${W} ${H}' style='width:100%;height:auto;display:block' aria-label='Heat-loss scatter'>
   <rect x='${padL}' y='${padT}' width='${W-padL-padR}' height='${H-padT-padB}' fill='none' stroke='var(--border)' stroke-width='1'/>
   ${line}${dots}${xTicks}${yTicks}
   <text x='${(W/2).toFixed(0)}' y='${H-3}' text-anchor='middle' font-size='10' fill='var(--text-3)'>indoor − outdoor (K)</text>
   <text x='${padL-30}' y='${(H/2).toFixed(0)}' transform='rotate(-90 ${padL-30},${(H/2).toFixed(0)})' text-anchor='middle' font-size='10' fill='var(--text-3)'>thermal output</text>
  </svg>`;
 } catch(e){}
}

async function refreshEvents(){
 try {
  const j = await (await fetch('/api/heat-loss/events')).json();
  const evs = (j.events || []).filter(e => e.startEpoch > 0);
  if (!evs.length) { $('eventsCard').hidden = true; return; }
  $('eventsCard').hidden = false;
  // Most-recent first.
  evs.sort((a,b) => b.startEpoch - a.startEpoch);
  $('eventsCount').textContent = `${evs.length} recent · ${evs.filter(e=>e.fittedTauHours).length} with fit`;
  $('events').innerHTML = evs.slice(0, 10).map(e => {
   const when = new Date(e.startEpoch * 1000).toLocaleString();
   const dur  = Math.round(e.durationSec / 60);
   const drop = (e.startIndoor - e.endIndoor).toFixed(1);
   const fitTxt = e.fittedTauHours
     ? `<span class='chip ok'>τ = ${e.fittedTauHours.toFixed(1)} h</span>`
     : `<span class='chip muted'>no fit</span>`;
   return `<div class='diag-row'>
    <span class='k'>
     <strong>${when}</strong>
     <span style='display:block;color:var(--text-3);font-size:.78rem;margin-top:.15rem'>${dur} min · indoor ${e.startIndoor.toFixed(1)} → ${e.endIndoor.toFixed(1)} °C (−${drop}) · outside ${e.avgOutdoor.toFixed(1)} °C</span>
    </span>
    <span class='v'>${fitTxt}</span>
   </div>`;
  }).join('');
 } catch(e){}
}

refreshHeadline();
refreshScatter();
refreshEvents();
setInterval(refreshHeadline, 60000);
setInterval(refreshScatter, 5 * 60000);
setInterval(refreshEvents, 5 * 60000);
)JS";

void registerRoutes(WebServer &server) {
    server.on("/insights", HTTP_GET, [](){
        if (!requireAuth()) return;
        sendHtml(INSIGHTS_HTML_GZ, INSIGHTS_HTML_GZ_LEN);
    });
    server.on("/insights.js", HTTP_GET, [](){
        serveGzippedJs(INSIGHTS_PAGE_JS_GZ, INSIGHTS_PAGE_JS_GZ_LEN);
    });
}

}   // namespace routes::insights
