// /config/energy — extracted from web_server.cpp as part of Phase C.1 (2026-05-29).

#include "src/web/routes/config_energy.h"
#include "src/web/web_helpers.h"
#include "src/web/ui_styles.h"
#include "src/build/web_assets_gz.h"

namespace routes::config_energy {

// ─── /config/energy ───────────────────────────────────────────────────
// Tariff windows + rates + DHW schedule. Each card has its own Save:
// tariffs POST to /api/config, DHW schedule to /api/config. Weather
// and Carbon-intensity moved to /config/data-sources in the v0.8.x
// IA refactor — they're external feeds, not local-energy config.
static const char CONFIG_ENERGY_HTML[] PROGMEM =
    UI_HEAD("Energy — HeatSync")
    R"H(<body><div class='app'>
)H"
    UI_BRAND_NAV
    R"H(
<p style='margin:.4rem 0 1rem'><a href='/config' style='color:var(--text-2);text-decoration:none;font-size:.88rem'>← Settings</a></p>

<h1 class='hero'>Energy</h1>
<p class='hero-sub'>Tariff windows + the hot-water schedule. Weather and Carbon feeds live under <a href='/config/data-sources' style='color:var(--accent)'>Data sources</a>.</p>

<form id='f'>
 <div class='card' id='tariffsCard'>
  <div class='card-title'><span><svg class='ico'><use href='/icons.svg#zap'/></svg> Tariffs</span><span class='chip muted' style='font-size:.7rem'>off-peak window</span></div>
  <p style='color:var(--text-2);font-size:.9rem;margin:0 0 .7rem'>
   The off-peak windows defined here are the <strong>single source of truth</strong> across the
   system — DHW schedule, heating night uplift, load-comp boost and the cost display all
   read from them. Up to 3 windows (e.g. Octopus Cosy: 04–07, 13–16, 22–24).
   A window where start = end is disabled.
  </p>
  <div id='tariffWindowsEditor'></div>
  <div style='display:grid;grid-template-columns:1fr 1fr;gap:.6rem;margin-top:.75rem'>
   <label style='display:flex;flex-direction:column;gap:.25rem;font-size:.85rem;color:var(--text-2)'>
    Peak rate (p/kWh)
    <input type='number' inputmode='decimal' id='tariffPeakPence' name='tariffPeakPence' min='0' max='200' step='0.1'>
   </label>
   <label style='display:flex;flex-direction:column;gap:.25rem;font-size:.85rem;color:var(--text-2)'>
    Off-peak rate (p/kWh)
    <input type='number' inputmode='decimal' id='tariffOffPeakPence' name='tariffOffPeakPence' min='0' max='200' step='0.1'>
   </label>
  </div>
  <div class='btn-row' style='margin-top:.9rem'>
   <button class='btn primary' type='submit'>Save tariffs</button>
  </div>
  <div class='callout' id='msg' hidden></div>
 </div>
</form>

<form id='fdhw'>
<style>
 /* Active-mode banner — prominent up top when the schedule is on. */
 .dhw-banner{padding:.8rem 1rem;border-radius:10px;margin:0 0 .85rem;
   background:rgba(34,211,238,.10);border:1px solid rgba(34,211,238,.30);
   color:var(--text);font-size:.92rem;line-height:1.45}
 .dhw-banner.idle{background:rgba(255,255,255,.03);border-color:var(--border);
   color:var(--text-2)}
 .dhw-banner .lead{font-weight:600;display:block;margin-bottom:.15rem}
 /* Mode-row highlight — the selected radio's label gets a tinted bg. */
 .dhw-mode{display:flex;align-items:center;gap:.6rem;font-size:.9rem;
   color:var(--text-2);cursor:pointer;padding:.55rem .7rem;border-radius:8px;
   border:1px solid var(--border);background:transparent;
   transition:background .12s,border-color .12s,color .12s}
 .dhw-mode:has(input:checked){background:rgba(34,211,238,.10);
   border-color:rgba(34,211,238,.35);color:var(--text)}
 .dhw-mode strong{font-weight:600}
 .dhw-mode input[type=radio]{accent-color:var(--accent);
   width:1.05rem;height:1.05rem;flex-shrink:0;margin:0}
 .dhw-unsaved{color:var(--warn);font-size:.78rem;margin-left:.4rem}
</style>
<div class='card' id='dhwCard'>
 <div class='card-title'><span><svg class='ico'><use href='/icons.svg#zap'/></svg> Hot water schedule</span></div>
 <div class='dhw-banner idle' id='dhwBanner'>
  <span class='lead'>Schedule off</span>
  <span>Hot water follows the heat pump's built-in defaults — no smart scheduling. Enable below to pick a mode.</span>
 </div>
 <p style='color:var(--text-2);font-size:.88rem;margin:0 0 .7rem'>
  Two-tier hot water: during the preferred window the tank charges to the Full target; outside it, only heats to Mid if it drops below the Hard limit.
 </p>
 <div style='display:flex;align-items:center;justify-content:space-between;gap:1rem;margin-bottom:.8rem'>
  <span style='font-size:.95rem;font-weight:500;display:inline-flex;align-items:center;gap:.55rem'>
   <svg class='ico' style='color:var(--text-2)'><use href='/icons.svg#calendar'/></svg>
   Schedule enabled
  </span>
  <label class='toggle'><input type='checkbox' id='dhwSchedEnabled' name='dhwSchedEnabled' value='1'><span class='sw'></span></label>
 </div>
 <label style='font-size:.82rem;color:var(--text-2)'>Heat when…</label>
 <div style='display:flex;flex-direction:column;gap:.4rem;margin:.3rem 0 .8rem'>
  <label class='dhw-mode'>
   <input type='radio' name='dhwSchedMode' value='0'>
   <span><strong>Electricity is cheapest</strong> — fires inside off-peak tariff windows</span>
  </label>
  <label class='dhw-mode'>
   <input type='radio' name='dhwSchedMode' value='1'>
   <span><strong>Grid is greenest</strong> — fires inside the daily lowest-carbon 3 h window</span>
  </label>
  <label class='dhw-mode'>
   <input type='radio' name='dhwSchedMode' value='2'>
   <span><strong>Outdoor air is warmest</strong> — picks the hottest hour for best COP</span>
  </label>
  <label class='dhw-mode'>
   <input type='radio' name='dhwSchedMode' value='3'>
   <span><strong>Cheapest <em>and</em> warmest</strong> — warmest off-peak hour</span>
  </label>
  <label class='dhw-mode'>
   <input type='radio' name='dhwSchedMode' value='4'>
   <span><strong>Cheapest half-hour (Agile)</strong> — cheapest slots from live Octopus prices</span>
  </label>
 </div>
 <div style='display:grid;grid-template-columns:1fr 1fr 1fr;gap:.55rem'>
  <label style='display:flex;flex-direction:column;gap:.2rem;font-size:.78rem;color:var(--text-2)'>
   Full target (°C)
   <input type='number' inputmode='decimal' id='dhwSchedFullTarget' name='dhwSchedFullTarget' min='30' max='65' step='1'>
  </label>
  <label style='display:flex;flex-direction:column;gap:.2rem;font-size:.78rem;color:var(--text-2)'>
   Mid target (°C)
   <input type='number' inputmode='decimal' id='dhwSchedMidTarget' name='dhwSchedMidTarget' min='30' max='65' step='1'>
  </label>
  <label style='display:flex;flex-direction:column;gap:.2rem;font-size:.78rem;color:var(--text-2)'>
   Hard limit (°C)
   <input type='number' inputmode='decimal' id='dhwSchedHardLimit' name='dhwSchedHardLimit' min='25' max='55' step='1'>
  </label>
 </div>
 <label style='display:flex;flex-direction:column;gap:.2rem;font-size:.82rem;color:var(--text-2);margin-top:.7rem'>
  Tank volume (litres)
  <input type='number' inputmode='decimal' id='dhwTankVolumeL' name='dhwTankVolumeL' min='0' max='500' step='10' placeholder='auto-learn'>
 </label>
 <p style='color:var(--text-3);font-size:.76rem;margin:.3rem 0 0'>
  Leave blank (or 0) to let HeatSync learn it from observed heat-up
  cycles. Used by Efficiency mode to size the heating window.
 </p>
 <p style='color:var(--text-3);font-size:.82rem;margin:.7rem 0 0' id='dhwWindowInfo'></p>
 <div style='display:flex;justify-content:flex-end;gap:.5rem;margin-top:.7rem;align-items:center'>
  <span id='dhwSaveStatus' role='status' aria-live='polite' style='font-size:.82rem;color:var(--text-3);flex:1'></span>
  <button type='submit' class='btn primary sm'>Save schedule</button>
 </div>
</div>
</form>

</div>
<script src='/config-energy.js'></script></body></html>)H";

static const char CONFIG_ENERGY_PAGE_JS[] PROGMEM = R"JS(
const $=id=>document.getElementById(id);
(async()=>{
 const j=await (await fetch('/api/config')).json();
 tariffPeakPence.value=j.tariffPeakPence;
 tariffOffPeakPence.value=j.tariffOffPeakPence;
 renderTariffEditor(j.tariffWindows || []);
 // DHW card
 dhwSchedEnabled.checked = !!j.dhwSchedEnabled;
 document.querySelector(`input[name='dhwSchedMode'][value='${j.dhwSchedMode || 0}']`).checked = true;
 dhwSchedFullTarget.value = j.dhwSchedFullTarget;
 dhwSchedMidTarget.value  = j.dhwSchedMidTarget;
 dhwSchedHardLimit.value  = j.dhwSchedHardLimit;
 if (j.dhwTankVolumeL > 0) dhwTankVolumeL.value = j.dhwTankVolumeL;
})();

// Multi-window editor — three rows of (start, end). A row where
// start == end is disabled.
function renderTariffEditor(initial){
 const wins = [0, 1, 2].map(i => initial[i] || {startHour: 0, endHour: 0});
 const ed = document.getElementById('tariffWindowsEditor');
 const rowHtml = (i, w) => `<div class='tariff-row' data-tw-row='${i}'>
   <span class='tariff-row-label'>Window ${i+1}</span>
   <label>Start
    <input type='number' inputmode='decimal' min='0' max='23' step='1' data-tw='${i}s' value='${w.startHour}'>
   </label>
   <label>End
    <input type='number' inputmode='decimal' min='0' max='23' step='1' data-tw='${i}e' value='${w.endHour}'>
   </label>
   <button type='button' class='tariff-clear' data-tw-clear='${i}' title='Clear window'>
    <svg class='ico'><use href='/icons.svg#x'/></svg>
   </button>
  </div>`;
 ed.innerHTML = wins.map((w, i) => rowHtml(i, w)).join('');
}
document.addEventListener('click', (ev) => {
 const btn = ev.target.closest('[data-tw-clear]');
 if (!btn) return;
 const i = btn.dataset.twClear;
 ev.preventDefault();
 const s = document.querySelector(`[data-tw='${i}s']`);
 const e = document.querySelector(`[data-tw='${i}e']`);
 if (s && e) { s.value = 0; e.value = 0; }
});

$('f').addEventListener('submit', async e=>{
 e.preventDefault();
 const fd=new FormData();
 fd.append('tariffPeakPence', tariffPeakPence.value);
 fd.append('tariffOffPeakPence', tariffOffPeakPence.value);
 for (let i = 0; i < 3; i++){
  const s = document.querySelector(`[data-tw='${i}s']`);
  const e = document.querySelector(`[data-tw='${i}e']`);
  if (s) fd.append(`tw${i}Start`, s.value || '0');
  if (e) fd.append(`tw${i}End`,   e.value || '0');
 }
 const r=await fetch('/api/config',{method:'POST',body:fd});
 const j=await r.json();
 const m=$('msg'); m.hidden=false;
 m.className='callout '+(j.ok?'ok':'bad');
 m.textContent=j.ok?'Saved.':'Failed: '+(j.error||'unknown');
 setTimeout(()=>{ m.hidden=true; }, 4000);
});

// ─── DHW schedule ────────────────────────────────────────────────────────
async function refreshDhwStatus(){
 try{
  const j = await (await fetch('/api/dhw-schedule/status')).json();
  const banner = $('dhwBanner');
  const info = $('dhwWindowInfo');
  const fmtTime = ep => { const d=new Date(ep*1000);
   return d.toLocaleTimeString([], {hour:'2-digit', minute:'2-digit'}); };
  if (!j.enabled) {
   banner.className = 'dhw-banner idle';
   banner.innerHTML = `<span class='lead'>Schedule off</span>
     <span>Hot water follows the heat pump's built-in defaults — no smart scheduling. Enable below to pick a mode.</span>`;
   info.textContent = '';
   return;
  }
  // Enabled — paint the active banner per mode.
  banner.className = 'dhw-banner';
  if (j.mode === 2 || j.mode === 3) {
   const label = j.mode === 3 ? 'Combo mode active' : 'Efficiency mode active';
   const note  = j.mode === 3 ? ' · warmest off-peak hour' : '';
   if (j.effWindow) {
    const start = fmtTime(j.effWindow.startEpoch);
    const end   = fmtTime(j.effWindow.endEpoch);
    banner.innerHTML = `<span class='lead'>${label}</span>
      <span>Heating window today: <strong>${start}–${end}</strong>${note} · forecast peak <strong>${j.effWindow.forecastPeakC.toFixed(1)} °C</strong> · reheat ~${j.reheatMin} min (${j.tankVolumeSource})</span>`;
    info.textContent = '';
   } else {
    banner.innerHTML = `<span class='lead'>${label}</span>
      <span>Waiting for ${j.mode === 3 ? 'weather + off-peak windows' : 'weather forecast'}…</span>`;
    info.textContent = '';
   }
  } else if (j.mode === 4) {
   if (j.effWindow) {
    const start = fmtTime(j.effWindow.startEpoch);
    const end   = fmtTime(j.effWindow.endEpoch);
    banner.innerHTML = `<span class='lead'>Agile mode active</span>
      <span>Cheapest block: <strong>${start}–${end}</strong> · avg <strong>${j.effWindow.forecastPeakC.toFixed(2)}p/kWh</strong> · reheat ~${j.reheatMin} min (${j.tankVolumeSource})</span>`;
    info.textContent = '';
   } else {
    banner.innerHTML = `<span class='lead'>Agile mode active</span>
      <span>Waiting for half-hourly price cache…</span>`;
    info.textContent = '';
   }
  } else if (j.mode === 1) {
   banner.innerHTML = `<span class='lead'>Carbon mode active</span>
     <span>Heating during the daily greenest 3 h grid window.</span>`;
   info.textContent = '';
  } else {
   banner.innerHTML = `<span class='lead'>£ Tariff mode active</span>
     <span>Heating during off-peak windows (configure on Tariffs card above).</span>`;
   info.textContent = '';
  }
 } catch(e){}
}
refreshDhwStatus(); setInterval(refreshDhwStatus, 30000);

// Auto-refresh the banner whenever the user toggles the form, so
// they see the "would be" state before clicking Save.
['dhwSchedEnabled','dhwSchedMode'].forEach(name=>{
 document.querySelectorAll(`[name='${name}']`).forEach(el=>{
  el.addEventListener('change', ()=>{
   // Optimistic UI — show what they're about to save. The real
   // refreshDhwStatus 2s after save will pull the truth.
   const banner = $('dhwBanner');
   const en = dhwSchedEnabled.checked;
   const modeEl = document.querySelector("input[name='dhwSchedMode']:checked");
   const mode = modeEl ? parseInt(modeEl.value) : 0;
   if (!en) {
    banner.className = 'dhw-banner idle';
    banner.innerHTML = `<span class='lead'>Schedule off <span class='dhw-unsaved'>(unsaved)</span></span>
      <span>Click Save to apply.</span>`;
   } else {
    const label = mode===4?'Agile mode':mode===3?'Combo mode':mode===2?'Efficiency mode':mode===1?'Carbon mode':'£ Tariff mode';
    banner.className = 'dhw-banner';
    banner.innerHTML = `<span class='lead'>${label} <span class='dhw-unsaved'>(unsaved)</span></span>
      <span>Click Save to apply.</span>`;
   }
  });
 });
});

$('fdhw').addEventListener('submit', async e=>{
 e.preventDefault();
 const fd = new FormData();
 fd.append('dhwSchedEnabled',    dhwSchedEnabled.checked ? '1' : '0');
 const modeEl = document.querySelector("input[name='dhwSchedMode']:checked");
 fd.append('dhwSchedMode',       modeEl ? modeEl.value : '0');
 fd.append('dhwSchedFullTarget', dhwSchedFullTarget.value);
 fd.append('dhwSchedMidTarget',  dhwSchedMidTarget.value);
 fd.append('dhwSchedHardLimit',  dhwSchedHardLimit.value);
 fd.append('dhwTankVolumeL',     dhwTankVolumeL.value || '0');
 const msg = $('dhwSaveStatus');
 msg.textContent = 'Saving…';
 try{
  const r = await fetch('/api/config', { method:'POST', body: fd });
  const j = await r.json();
  if (!j.ok) throw new Error(j.error || 'save failed');
  msg.textContent = 'Saved.';
  setTimeout(refreshDhwStatus, 2000);
  setTimeout(()=>{ msg.textContent=''; }, 4000);
 } catch(e){
  msg.textContent = 'Failed: ' + e.message;
 }
});
)JS";

void registerRoutes(WebServer &server) {
    server.on("/config/energy", HTTP_GET, [](){
        if (!requireAuth()) return;
        sendHtml(CONFIG_ENERGY_HTML_GZ, CONFIG_ENERGY_HTML_GZ_LEN);
    });
    server.on("/config-energy.js", HTTP_GET, [](){
        serveGzippedJs(CONFIG_ENERGY_PAGE_JS_GZ, CONFIG_ENERGY_PAGE_JS_GZ_LEN);
    });
}

}   // namespace routes::config_energy
