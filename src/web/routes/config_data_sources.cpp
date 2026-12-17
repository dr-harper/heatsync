// /config/data-sources — extracted from web_server.cpp as part of Phase C.1 (2026-05-29).

#include "src/web/routes/config_data_sources.h"
#include "src/web/web_helpers.h"
#include "src/web/ui_styles.h"
#include "src/build/web_assets_gz.h"

namespace routes::config_data_sources {

// ─── /config/data-sources ─────────────────────────────────────────────
// External cloud feeds the device pulls from for its scheduling
// decisions — Weather (Open-Meteo), Carbon intensity
// (carbonintensity.org.uk), and (Phase 1, coming) Octopus tariff
// auto-detection. Distinct from /config/home-assistant which is about
// *outbound* integration to the local smart-home hub; this page is
// about *inbound* data the device consumes itself.
static const char CONFIG_DATA_SOURCES_HTML[] PROGMEM =
    UI_HEAD("Data sources — HeatSync")
    R"H(<body><div class='app'>
)H"
    UI_BRAND_NAV
    R"H(
<p style='margin:.4rem 0 1rem'><a href='/config' style='color:var(--text-2);text-decoration:none;font-size:.88rem'>← Settings</a></p>

<h1 class='hero'>Data sources</h1>
<p class='hero-sub'>External feeds the device pulls from to decide when, and whether, to run.</p>

<div class='card' id='weatherCard'>
 <div class='card-title'><span><svg class='ico'><use href='/icons.svg#sparkles'/></svg> Weather</span><span class='chip muted' id='weatherStatus' style='font-size:.7rem'>not set</span></div>
 <p style='color:var(--text-2);font-size:.9rem;margin:0 0 .7rem'>
  Outdoor forecast from Open-Meteo (free, no API key). Drives the
  "what's coming" panel on the home page and the Efficiency / Combo
  hot-water modes that pick the warmest hour to heat.
 </p>
 <div style='display:grid;grid-template-columns:1fr 1fr;gap:.6rem'>
  <label style='display:flex;flex-direction:column;gap:.25rem;font-size:.85rem;color:var(--text-2)'>
   Latitude
   <input type='number' inputmode='decimal' id='weatherLat' step='0.0001' min='-90' max='90' placeholder='e.g. 51.5074'>
  </label>
  <label style='display:flex;flex-direction:column;gap:.25rem;font-size:.85rem;color:var(--text-2)'>
   Longitude
   <input type='number' inputmode='decimal' id='weatherLon' step='0.0001' min='-180' max='180' placeholder='e.g. -0.1278'>
  </label>
 </div>
 <div style='display:flex;flex-wrap:wrap;gap:.5rem;margin-top:.6rem;align-items:center'>
  <button type='button' class='btn' id='weatherUseGps' style='background:transparent;border:1px solid var(--border);color:var(--text-2);padding:.4rem .75rem;font-size:.82rem'><svg class='ico'><use href='/icons.svg#home'/></svg> Use my location</button>
  <span style='color:var(--text-3);font-size:.78rem'>or</span>
  <input type='text' id='weatherPlaceQ' placeholder='postcode / city' style='flex:1;min-width:9rem;margin:0;font-size:.85rem'>
  <button type='button' class='btn' id='weatherLookup' style='background:transparent;border:1px solid var(--border);color:var(--text-2);padding:.4rem .75rem;font-size:.82rem'>Look up</button>
 </div>
 <div style='display:flex;justify-content:flex-end;gap:.5rem;margin-top:.7rem;align-items:center'>
  <span id='weatherSaveStatus' role='status' aria-live='polite' style='font-size:.82rem;color:var(--text-3);flex:1'></span>
  <button type='button' class='btn primary sm' id='weatherSave'>Save location</button>
 </div>
</div>

<div class='card' id='octopusCard'>
 <div class='card-title'><span><svg class='ico'><use href='/icons.svg#zap'/></svg> Octopus tariff auto-detect</span><span class='chip muted' id='octChip' style='font-size:.7rem'>not set</span></div>
 <p style='color:var(--text-2);font-size:.9rem;margin:0 0 .7rem'>
  Look up your tariff (Go, Cosy, Flux, Intelligent) from your
  Octopus account and auto-populate the off-peak windows on the
  Energy page. Read-only API access — no write permissions used.
 </p>
 <div style='display:grid;grid-template-columns:1fr;gap:.55rem'>
  <label style='display:flex;flex-direction:column;gap:.2rem;font-size:.85rem;color:var(--text-2)'>
   API key
   <input type='password' id='octApiKey' placeholder='sk_live_…' autocomplete='off' style='font-family:var(--mono);font-size:.85rem'>
  </label>
  <label style='display:flex;flex-direction:column;gap:.2rem;font-size:.85rem;color:var(--text-2)'>
   Account number
   <input type='text' id='octAccount' placeholder='A-12345678' style='font-family:var(--mono);font-size:.85rem;text-transform:uppercase'>
  </label>
 </div>
 <p style='color:var(--text-3);font-size:.76rem;margin:.5rem 0 0'>
  Generate a key at <a href='https://octopus.energy/dashboard/new/accounts/personal-details/api-access' target='_blank' style='color:var(--accent)'>octopus.energy/dashboard → API access</a>. The key gives read-only access; we never call write endpoints.
 </p>
 <div id='octResult' style='display:none;margin-top:.7rem;padding:.7rem .9rem;background:rgba(34,211,238,.06);border:1px solid rgba(34,211,238,.25);border-radius:8px;font-size:.86rem'></div>
 <div style='display:flex;justify-content:flex-end;gap:.5rem;margin-top:.7rem;align-items:center'>
  <span id='octStatus' role='status' aria-live='polite' style='font-size:.82rem;color:var(--text-3);flex:1'></span>
  <button type='button' class='btn sm' id='octApplyBtn' hidden style='background:transparent;border:1px solid var(--accent);color:var(--accent)'>Apply windows</button>
  <button type='button' class='btn primary sm' id='octLookupBtn'>Look up</button>
 </div>
</div>

<div class='card' id='carbonCard'>
 <div class='card-title'><span><svg class='ico'><use href='/icons.svg#zap'/></svg> Carbon intensity (UK)</span><span class='chip muted' id='carbonChip' style='font-size:.7rem'>off</span></div>
 <p style='color:var(--text-2);font-size:.9rem;margin:0 0 .7rem'>
  Pulls the National Grid's regional carbon-intensity forecast
  (gCO₂/kWh) for your area from <a href='https://carbonintensity.org.uk' target='_blank' style='color:var(--accent)'>carbonintensity.org.uk</a>. Free, no API key.
  When on, the home dashboard shows current intensity and the
  next-24h forecast, and the Carbon hot-water mode can shift
  discretionary heating toward the greenest hours.
 </p>
 <div style='display:flex;align-items:center;justify-content:space-between;gap:1rem;margin-bottom:.6rem'>
  <span style='font-size:.95rem;font-weight:500;display:inline-flex;align-items:center;gap:.55rem'>
   <svg class='ico' style='color:var(--text-2)'><use href='/icons.svg#leaf'/></svg>
   Enable carbon-intensity tracking
  </span>
  <label class='toggle'><input type='checkbox' id='carbonEnabled'><span class='sw'></span></label>
 </div>
 <div style='display:flex;flex-wrap:wrap;gap:.5rem;align-items:center'>
  <label style='font-size:.82rem;color:var(--text-2);flex:1;min-width:9rem'>
   Postcode (outward)
   <input type='text' id='carbonPostcode' placeholder='e.g. SO51' maxlength='6' style='margin-top:.2rem;font-size:.85rem;text-transform:uppercase'>
  </label>
  <button type='button' class='btn' id='carbonResolveBtn' style='background:transparent;border:1px solid var(--border);color:var(--text-2);padding:.4rem .75rem;font-size:.82rem'>Use my weather location</button>
 </div>
 <p style='color:var(--text-3);font-size:.78rem;margin:.4rem 0 .7rem'>
  The postcode determines which of the National Grid's 14 GB regions
  we query. "Use my weather location" reverse-lookups the lat/lon
  above via <a href='https://postcodes.io' target='_blank' style='color:var(--accent)'>postcodes.io</a>.
  Outward code only (first half of the postcode).
 </p>
 <div style='display:flex;justify-content:flex-end;gap:.5rem;align-items:center'>
  <span id='carbonSaveStatus' role='status' aria-live='polite' style='font-size:.82rem;color:var(--text-3);flex:1'></span>
  <button type='button' class='btn primary sm' id='carbonSave'>Save</button>
 </div>
</div>

</div>
<script src='/config-data-sources.js'></script></body></html>)H";

static const char CONFIG_DATA_SOURCES_PAGE_JS[] PROGMEM = R"JS(
const $=id=>document.getElementById(id);

// ─── Weather ─────────────────────────────────────────────────────────────
async function loadWeatherSettings(){
 try {
  const j = await (await fetch('/api/weather')).json();
  if (j.lat != null && j.lat >= -90 && j.lat <= 90) $('weatherLat').value = j.lat;
  if (j.lon != null && j.lon >= -180 && j.lon <= 180) $('weatherLon').value = j.lon;
  const chip = $('weatherStatus');
  if (j.valid) {
   chip.textContent = j.place ? j.place : `${(+j.lat).toFixed(2)}, ${(+j.lon).toFixed(2)}`;
   chip.className = 'chip ok';
  } else if (j.lat >= -90 && j.lat <= 90) {
   chip.textContent = 'fetching…'; chip.className = 'chip muted';
  } else {
   chip.textContent = 'not set';   chip.className = 'chip muted';
  }
 } catch(e){}
}
loadWeatherSettings();

$('weatherUseGps').addEventListener('click', () => {
 if (!navigator.geolocation) {
  $('weatherSaveStatus').textContent = 'Geolocation not available — try the postcode lookup below';
  return;
 }
 $('weatherSaveStatus').textContent = 'Asking your browser for permission…';
 navigator.geolocation.getCurrentPosition(
  (pos) => {
   $('weatherLat').value = pos.coords.latitude.toFixed(4);
   $('weatherLon').value = pos.coords.longitude.toFixed(4);
   $('weatherSaveStatus').textContent = `Got it: ${pos.coords.latitude.toFixed(2)}, ${pos.coords.longitude.toFixed(2)}. Click Save.`;
  },
  (err) => {
   const why = err.code === 1
    ? 'Browser blocked location (HTTP context — phones need HTTPS). Try the postcode lookup below.'
    : err.code === 3
    ? 'Timed out waiting for GPS. Try again, or use the postcode lookup.'
    : 'Couldn\'t read location. Try the postcode lookup below.';
   $('weatherSaveStatus').textContent = why;
  },
  { timeout: 15000, maximumAge: 600000 });
});

$('weatherLookup').addEventListener('click', async () => {
 const q = $('weatherPlaceQ').value.trim();
 if (!q) { $('weatherSaveStatus').textContent = 'Type a postcode or city first'; return; }
 $('weatherSaveStatus').textContent = `Looking up "${q}"…`;
 try {
  const r = await fetch('/api/weather/geocode?q=' + encodeURIComponent(q));
  const j = await r.json();
  if (!j.ok) throw new Error(j.error || 'lookup failed');
  $('weatherLat').value = j.lat;
  $('weatherLon').value = j.lon;
  $('weatherPlaceQ').value = j.place;
  $('weatherSaveStatus').textContent = `Found ${j.place} (${(+j.lat).toFixed(2)}, ${(+j.lon).toFixed(2)}). Click Save.`;
 } catch(e){
  $('weatherSaveStatus').textContent = 'No match for "' + q + '"';
 }
});

$('weatherSave').addEventListener('click', async () => {
 const lat = parseFloat($('weatherLat').value);
 const lon = parseFloat($('weatherLon').value);
 if (isNaN(lat) || lat < -90 || lat > 90 || isNaN(lon) || lon < -180 || lon > 180) {
  $('weatherSaveStatus').textContent = 'Enter valid lat (−90 to 90) and lon (−180 to 180)';
  return;
 }
 const fd = new FormData();
 fd.append('lat', lat); fd.append('lon', lon);
 const place = $('weatherPlaceQ').value.trim();
 if (place) fd.append('place', place);
 $('weatherSaveStatus').textContent = 'Saving…';
 try {
  const r = await fetch('/api/weather/config', { method:'POST', body: fd });
  const j = await r.json();
  if (!j.ok) throw new Error(j.error || 'save failed');
  $('weatherSaveStatus').textContent = 'Saved — forecast fetching in the background.';
  setTimeout(loadWeatherSettings, 4000);
 } catch(e){
  $('weatherSaveStatus').textContent = 'Failed: ' + e.message;
 }
});

// ─── Octopus tariff auto-detect ──────────────────────────────────────────
function fmtWin(w){
 const e = w.endHour === 0 ? 24 : w.endHour;
 const pad = n => String(n).padStart(2,'0');
 return `${pad(w.startHour)}:00–${pad(e)}:00`;
}

async function loadOctopusStatus(){
 try {
  const j = await (await fetch('/api/octopus/status')).json();
  $('octAccount').value = j.account || '';
  // Mask the existing key as a placeholder so the user knows it's set
  // without us actually sending it back to the page.
  if (j.hasKey && j.keyMasked) $('octApiKey').placeholder = j.keyMasked;
  const chip = $('octChip');
  if (j.lastValid) {
   chip.textContent = j.tariffName; chip.className = 'chip ok';
   renderOctResult(j);
  } else if (j.hasKey) {
   chip.textContent = 'configured'; chip.className = 'chip muted';
  } else {
   chip.textContent = 'not set'; chip.className = 'chip muted';
  }
 } catch(e){}
}

function renderOctResult(r){
 const box = $('octResult');
 const wins = (r.windows || []).map(fmtWin).join(' · ');
 const rates = (r.peakPence > 0)
  ? `Peak <strong>${r.peakPence.toFixed(2)}p</strong> / Off-peak <strong>${r.offPeakPence.toFixed(2)}p</strong>`
  : 'rates unavailable';
 box.innerHTML = `<strong>${r.tariffName}</strong> · ${rates}<br>
   <span style='color:var(--text-2)'>Proposed off-peak: ${wins || '(none)'}</span>`;
 box.style.display = 'block';
 $('octApplyBtn').hidden = false;
}

$('octLookupBtn').addEventListener('click', async () => {
 const key  = $('octApiKey').value.trim();
 const acct = $('octAccount').value.trim();
 if ((!key && !$('octApiKey').placeholder.startsWith('sk_')) || !acct) {
  $('octStatus').textContent = 'Enter API key + account number';
  return;
 }
 $('octStatus').textContent = 'Calling Octopus…';
 $('octResult').style.display = 'none';
 $('octApplyBtn').hidden = true;
 const fd = new FormData();
 // Only send the key if the user actually typed one — otherwise the
 // server falls back to the persisted value (so we never round-trip
 // the real key to the client just to send it back).
 if (key) fd.append('apiKey', key);
 fd.append('account', acct);
 try {
  const r = await fetch('/api/octopus/lookup', { method:'POST', body: fd });
  const j = await r.json();
  if (!j.ok) {
   $('octStatus').textContent = '';
   $('octResult').style.display = 'block';
   $('octResult').style.background = 'rgba(248,113,113,.06)';
   $('octResult').style.borderColor = 'rgba(248,113,113,.30)';
   $('octResult').innerHTML = `<strong>Lookup failed</strong><br><span style='color:var(--text-2)'>${j.error || 'unknown error'}</span>`;
   return;
  }
  $('octStatus').textContent = '';
  $('octResult').style.background = 'rgba(34,211,238,.06)';
  $('octResult').style.borderColor = 'rgba(34,211,238,.25)';
  renderOctResult(j);
  $('octApiKey').value = '';   // forget the typed key once persisted
  loadOctopusStatus();
 } catch(e){
  $('octStatus').textContent = 'Lookup failed: ' + e.message;
 }
});

$('octApplyBtn').addEventListener('click', async () => {
 $('octStatus').textContent = 'Applying…';
 try {
  const r = await fetch('/api/octopus/apply', { method:'POST' });
  const j = await r.json();
  if (!j.ok) throw new Error(j.error || 'apply failed');
  $('octStatus').textContent = 'Applied — see the Tariffs card on the Energy page.';
  $('octApplyBtn').hidden = true;
 } catch(e){
  $('octStatus').textContent = 'Failed: ' + e.message;
 }
});

loadOctopusStatus();

// ─── Carbon intensity ────────────────────────────────────────────────────
async function loadCarbonSettings(){
 try {
  const j = await (await fetch('/api/carbon/status')).json();
  $('carbonEnabled').checked = !!j.enabled;
  $('carbonPostcode').value  = j.postcode || '';
  const chip = $('carbonChip');
  if (!j.enabled) {
   chip.textContent = 'off'; chip.className = 'chip muted';
  } else if (!j.valid) {
   chip.textContent = j.lastError ? 'error' : 'fetching…';
   chip.className = 'chip muted';
  } else {
   chip.textContent = j.region + ' · ' + j.currentG + ' gCO₂/kWh';
   chip.className = 'chip ok';
  }
 } catch(e){}
}
loadCarbonSettings();

$('carbonResolveBtn').addEventListener('click', async () => {
 const msg = $('carbonSaveStatus');
 msg.textContent = 'Looking up your postcode…';
 try {
  const r = await fetch('/api/carbon/config?resolve=1', { method:'POST' });
  const j = await r.json();
  if (!j.ok) throw new Error(j.error || 'resolve failed');
  $('carbonPostcode').value = j.postcode;
  msg.textContent = `Got ${j.postcode}. Click Save when ready.`;
 } catch(e){
  msg.textContent = 'Lookup failed: ' + e.message;
 }
});

$('carbonSave').addEventListener('click', async () => {
 const msg = $('carbonSaveStatus');
 const fd = new FormData();
 fd.append('enabled',  $('carbonEnabled').checked ? '1' : '0');
 fd.append('postcode', $('carbonPostcode').value.trim().toUpperCase().replace(/\s+/g, ''));
 msg.textContent = 'Saving…';
 try {
  const r = await fetch('/api/carbon/config', { method:'POST', body: fd });
  const j = await r.json();
  if (!j.ok) throw new Error(j.error || 'save failed');
  msg.textContent = 'Saved — first fetch will appear within a minute.';
  setTimeout(loadCarbonSettings, 4000);
 } catch(e){
  msg.textContent = 'Failed: ' + e.message;
 }
});
)JS";

void registerRoutes(WebServer &server) {
    server.on("/config/data-sources", HTTP_GET, [](){
        if (!requireAuth()) return;
        sendHtml(CONFIG_DATA_SOURCES_HTML_GZ, CONFIG_DATA_SOURCES_HTML_GZ_LEN);
    });
    server.on("/config-data-sources.js", HTTP_GET, [](){
        serveGzippedJs(CONFIG_DATA_SOURCES_PAGE_JS_GZ, CONFIG_DATA_SOURCES_PAGE_JS_GZ_LEN);
    });
}

}   // namespace routes::config_data_sources
