// /faults — extracted from web_server.cpp as part of Phase C.1 (2026-05-29).

#include "src/web/routes/faults.h"
#include "src/web/web_helpers.h"
#include "src/web/ui_styles.h"
#include "src/build/web_assets_gz.h"

namespace routes::faults {

// ─── /faults — plain-English Samsung error code lookup ─────────────────────
// Two halves to the page:
//   1. CURRENT — what /api/live reports on the indoor unit's errorCode
//      right now. If non-zero, the catalog entry expands inline with the
//      full explainer + suggested action.
//   2. HISTORY — last N "fault · …" entries from the event log so you
//      can see when faults appeared/cleared even if they're transient.
//   3. CATALOG — searchable list of every code in the table, expandable
//      rows like /fsv. Helps when the bus drops out and you want to
//      check a code from your phone away from the unit.
//
// The catalog is conservative — drawn from Samsung F-series EHS service
// manuals + community references. Some codes vary slightly between
// model ranges; explainers err on the safe side ("contact installer").
static const char FAULTS_HTML[] PROGMEM =
    UI_HEAD("Faults — HeatSync")
    R"H(<body><div class='app wide'>
)H"
    UI_BRAND_NAV
    UI_SUBTABS
    R"H(

<h1 class='hero'>Faults</h1>
<p class='hero-sub'>Samsung error codes in plain English. The unit shows codes like <code>E458</code> with no context — this page tells you what they mean and what to try.</p>

<div id='currentFault'></div>

<div class='card'>
 <div class='card-title'><span>History</span><span class='chip muted' id='faultHistCount'>—</span></div>
 <div id='faultHistory'></div>
</div>

<div class='card'>
 <div class='card-title'><span>Error code reference</span></div>
 <input type='search' id='faultSearch' placeholder='Search codes or words (e.g. "458" or "fan")' style='margin:.4rem 0 .9rem;padding:.5rem .7rem;font-size:.9rem;width:100%;box-sizing:border-box;background:var(--surface);border:1px solid var(--border);color:var(--text);border-radius:6px'>
 <div id='faultCatalog'></div>
</div>

</div>
<script src='/faults.js'></script>
</body></html>)H";

static const char FAULTS_PAGE_JS[] PROGMEM = R"JS(
const $=id=>document.getElementById(id);

// Severity classes drive both the chip colour and the sort order in the
// reference list. installer = something we strongly recommend not poking
// at yourself (refrigerant circuit, electrical mains). critical = stops
// operation, needs attention now. warn = transient or recoverable.
// info = informational, often clears on its own.
const FAULTS = {
 'E101': {sev:'critical', name:'Indoor ↔ Outdoor communication error',
   meaning:'The indoor unit lost two-way comms with the outdoor unit. Usually a wiring issue on the F1/F2 bus, sometimes a bad PCB.',
   action:'Power both units off at the spur for 60 s. Check the F1/F2 wiring at both ends — strip lengths, polarity is forgiving but tight clamps matter. If it recurs daily, suspect a corroded terminal.'},
 'E102': {sev:'critical', name:'Indoor ↔ Indoor communication error',
   meaning:'Two indoor units (in a multi-zone setup) can\'t see each other.',
   action:'Check that the F3/F4 (or equivalent) inter-indoor bus is wired. Single-indoor installs shouldn\'t see this — if you do, address conflict is the prime suspect.'},
 'E108': {sev:'warn',     name:'Address duplication',
   meaning:'Two devices on the bus claim the same address. Common after swapping a unit without resetting addresses.',
   action:'Power-cycle the most recently added unit while the others are running; it should re-arbitrate.'},
 'E121': {sev:'warn',     name:'Indoor room sensor open / short',
   meaning:'The wired remote\'s temperature sensor is reading out of range.',
   action:'Disconnect and reseat the remote\'s cable. If it stays, the sensor in the remote is failing — Samsung sell replacement remotes.'},
 'E122': {sev:'warn',     name:'Indoor pipe sensor open / short',
   meaning:'The indoor unit\'s pipe-temperature thermistor is faulted.',
   action:'Installer job — the thermistor is inside the indoor unit. Until it\'s fixed, the heat pump can\'t correctly limit flow temp.'},
 'E162': {sev:'critical', name:'EEPROM error (indoor)',
   meaning:'The indoor PCB\'s configuration memory failed a checksum. Could be transient (power glitch) or a hardware failure.',
   action:'Hard power-cycle (off at the breaker for 60 s). If it returns, the PCB needs replacing.'},
 'E163': {sev:'installer',name:'Mixed model mismatch',
   meaning:'Indoor and outdoor are not a compatible pair, or model setting is wrong.',
   action:'Installer must check the model-set DIP switch / FSV1011 against the actual hardware pair.'},
 'E198': {sev:'warn',     name:'Float switch / drain pump error',
   meaning:'Condensate pan is full or the float switch failed.',
   action:'Check the condensate drain isn\'t blocked. If the pan\'s dry but the error persists, the float switch is sticking.'},
 'E202': {sev:'critical', name:'Outdoor ↔ Indoor communication error',
   meaning:'Same as E101 but reported from the outdoor side. Often a longer-term symptom of marginal wiring.',
   action:'Same fix as E101. Persistent E202 with brief recoveries usually means a partially-broken conductor — re-terminate both ends.'},
 'E221': {sev:'warn',     name:'Outdoor air-temperature sensor error',
   meaning:'The outdoor ambient sensor is reading open or short.',
   action:'Installer job. While faulted, the curve runs on its last known outdoor temp, so flow targets may drift.'},
 'E231': {sev:'warn',     name:'Outdoor condenser sensor error',
   meaning:'Outdoor coil temp sensor failed.',
   action:'Installer job. Affects defrost timing and could cause unnecessary defrost cycles.'},
 'E251': {sev:'warn',     name:'Discharge temperature sensor error',
   meaning:'The compressor discharge thermistor is faulted.',
   action:'Installer job. The unit will derate aggressively without this protection, so expect reduced output.'},
 'E416': {sev:'info',     name:'Compressor frequency limited (high discharge temp)',
   meaning:'Self-protection: discharge ran too hot, compressor backed off. Usually transient on a hot day or after a long cycle.',
   action:'Often clears within minutes. If it sticks, refrigerant charge or airflow could be off — flag at next service.'},
 'E440': {sev:'info',     name:'Heating prevented — ambient too high',
   meaning:'Samsung blocks heating when it\'s warm out (typically >24 °C). Not a fault.',
   action:'Nothing — adjust FSV4013 (Heating Off Temperature) if you want to push the cutoff higher.'},
 'E441': {sev:'info',     name:'Cooling prevented — ambient too low',
   meaning:'Mirror of E440 for cooling.',
   action:'Nothing — only relevant if you use the unit in cooling mode.'},
 'E458': {sev:'critical', name:'Outdoor fan motor error',
   meaning:'The BLDC outdoor fan didn\'t respond to a command — stuck, iced up, or the motor\'s failed.',
   action:'In cold weather, this is usually ice — wait through the next defrost cycle. If it persists after an hour above freezing, the fan motor or its drive board needs attention.'},
 'E461': {sev:'critical', name:'Compressor startup failure',
   meaning:'Compressor tried to start but didn\'t come up to speed. Could be locked rotor or inverter issue.',
   action:'Try one power-cycle. If it returns, installer/Samsung service — compressor electrical or mechanical fault.'},
 'E462': {sev:'critical', name:'Compressor overcurrent shutdown',
   meaning:'Inverter pulled the plug to protect itself.',
   action:'Often follows a refrigerant overcharge or restricted condenser airflow. Check outdoor unit isn\'t blocked by leaves / snow. Persistent → installer.'},
 'E463': {sev:'critical', name:'Discharge temperature protection',
   meaning:'Discharge gas exceeded the safe limit (usually 110-130 °C). System paused itself.',
   action:'Will clear when the compressor cools. Recurring → suggests low refrigerant or restricted flow; installer service.'},
 'E464': {sev:'critical', name:'IPM overcurrent',
   meaning:'The compressor\'s intelligent power module saw an overcurrent transient.',
   action:'Single occurrence — likely a brownout or transient. Repeated → installer.'},
 'E466': {sev:'critical', name:'DC link voltage error',
   meaning:'The capacitor bank voltage is outside spec. Could be incoming mains issue or a failing capacitor.',
   action:'Check the supply isn\'t brownout-prone (clamp meter on the spur). Persistent → installer; the cap is a wear item.'},
 'E467': {sev:'critical', name:'Compressor rotation lock',
   meaning:'Compressor stalled mid-rotation. Often transient on a cold start; persistent suggests mechanical wear.',
   action:'One power-cycle is fine. Frequent E467 = installer time.'},
 'E469': {sev:'critical', name:'DC link voltage sensor error',
   meaning:'The sensor measuring the cap bank voltage failed.',
   action:'Installer — outdoor PCB issue.'},
 'E471': {sev:'critical', name:'Outdoor EEPROM error',
   meaning:'Outdoor configuration memory checksum failed.',
   action:'Power-cycle. Recurring → outdoor PCB.'},
 'E474': {sev:'warn',     name:'IPM temperature sensor error',
   meaning:'The thermistor on the inverter heatsink failed.',
   action:'Installer job. Compressor will throttle conservatively until fixed.'},
 'E500': {sev:'warn',     name:'Tank temperature sensor error',
   meaning:'The DHW cylinder thermistor isn\'t reading. DHW heating is paused.',
   action:'Check the thermistor connector on the cylinder. Easy fix if it\'s come loose; otherwise the sensor itself.'},
 'E554': {sev:'installer',name:'Refrigerant leak detected',
   meaning:'Pattern of pressure / temperature readings suggests gas has escaped.',
   action:'Installer — refrigerant work is F-Gas regulated. Don\'t restart repeatedly.'},
 'E556': {sev:'installer',name:'Indoor / outdoor capacity mismatch',
   meaning:'The indoor unit\'s capacity setting doesn\'t match the outdoor.',
   action:'Installer must set FSV4061 / capacity DIP correctly.'},
 'E590': {sev:'critical', name:'EEPROM checksum failure',
   meaning:'Saved settings memory corrupted.',
   action:'Power-cycle. Persistent → PCB replacement.'},
 'E601': {sev:'installer',name:'High-pressure switch tripped',
   meaning:'Refrigerant high-side pressure exceeded the safety limit.',
   action:'Possible causes: overcharge, restricted condenser airflow, scaled heat exchanger. Installer service.'},
 'E641': {sev:'installer',name:'Low-pressure protection',
   meaning:'Refrigerant low-side pressure too low — often the first sign of a slow leak.',
   action:'Installer — schedule a service. Don\'t cycle the unit repeatedly; you can damage the compressor running it lean.'},
 'E642': {sev:'installer',name:'Refrigerant cycle blocked',
   meaning:'Flow restriction somewhere in the system — could be a stuck EEV, blocked filter drier, or scaled exchanger.',
   action:'Installer.'},
 'E654': {sev:'critical', name:'4-way valve error',
   meaning:'The reversing valve (heating/cooling switch) didn\'t actuate as commanded.',
   action:'Usually a stuck solenoid or wiring. Installer.'},
 'E901': {sev:'critical', name:'Outdoor PCB relay error',
   meaning:'A relay on the outdoor PCB welded or failed to switch.',
   action:'Installer — outdoor PCB.'},
 'E904': {sev:'critical', name:'Outdoor BLDC fan motor error',
   meaning:'Newer-firmware version of E458 — same root cause.',
   action:'Same as E458: check for ice / blockage, then if persistent, fan motor service.'},
 'E906': {sev:'warn',     name:'EEV (electronic expansion valve) error',
   meaning:'Outdoor refrigerant metering valve isn\'t responding to commands.',
   action:'Installer — could be stuck open/closed or a wiring fault to the EEV coil.'},
};

const SEV_LABEL = {info:'info', warn:'warn', critical:'critical', installer:'installer'};
const SEV_RANK  = {critical:0, installer:1, warn:2, info:3};

function severityChip(sev){
 const cls = sev === 'critical' ? 'bad' : sev === 'installer' ? 'warn' : sev === 'warn' ? 'warn' : 'muted';
 return `<span class='chip ${cls}' style='font-size:.7rem;text-transform:uppercase;letter-spacing:.06em'>${SEV_LABEL[sev]||sev}</span>`;
}

function codeKey(code){ return 'E' + String(code).padStart(3,'0'); }

// Renders the inline detail block for a single code.
function faultDetail(code){
 const f = FAULTS[code];
 if (!f) {
  return `<p style='color:var(--text-2);font-size:.9rem;margin:.3rem 0'>
   We don't have a plain-English explanation for <code>${code}</code> yet.
   Search Samsung's service manual for your specific model — the catalog
   here covers the common F-series codes only.
  </p>`;
 }
 return `<p style='font-size:.92rem;margin:.4rem 0 .3rem'><strong>${f.name}</strong></p>
  <p style='color:var(--text-2);font-size:.88rem;margin:.2rem 0'><strong>What it means.</strong> ${f.meaning}</p>
  <p style='color:var(--text-2);font-size:.88rem;margin:.2rem 0'><strong>What to try.</strong> ${f.action}</p>`;
}

// Refresh the "current" card from /api/live.
async function refreshCurrent(){
 try {
  const j = await (await fetch('/api/live')).json();
  const indoor = j.devices.find(d => d.type === 'indoor');
  const ec = indoor ? indoor.errorCode : null;
  if (!ec || ec === 0) {
   $('currentFault').innerHTML = `<div class='card'>
    <div class='card-title'><span><svg class='ico' style='color:var(--ok)'><use href='/icons.svg#check'/></svg> No fault active</span></div>
    <p style='color:var(--text-2);font-size:.9rem;margin:0'>The indoor unit reports no error code right now. If you saw one in the past, scroll down to the History section.</p>
   </div>`;
   return;
  }
  const code = codeKey(ec);
  const f = FAULTS[code];
  $('currentFault').innerHTML = `<div class='card callout bad' style='padding:1rem 1.1rem'>
   <div class='card-title' style='margin-top:0'>
    <span><svg class='ico' style='color:var(--bad)'><use href='/icons.svg#alert'/></svg> Fault active · <code>${code}</code></span>
    ${f ? severityChip(f.sev) : '<span class="chip muted">unknown</span>'}
   </div>
   ${faultDetail(code)}
   <p style='font-size:.78rem;color:var(--text-3);margin:.6rem 0 0'>Reported by <code>${indoor.address}</code>. This will clear automatically when the underlying condition resolves.</p>
  </div>`;
 } catch(e){
  $('currentFault').innerHTML = `<div class='card callout bad'>Couldn't read current state: ${e.message}</div>`;
 }
}

// Pull fault transitions out of the event log. We logged
// "fault · <addr> code=N" + "fault · <addr> cleared" in HaBridge.
async function refreshHistory(){
 try {
  const r = await fetch('/api/events/persisted');
  const j = await r.json();
  const events = Array.isArray(j) ? j : (j.events || []);
  const rows = events.filter(e => (e.msg||'').startsWith('fault ·')).slice().reverse();
  $('faultHistCount').textContent = rows.length ? (rows.length + ' events') : 'no fault events';
  if (!rows.length) {
   $('faultHistory').innerHTML = `<p style='color:var(--text-3);font-size:.9rem;margin:.3rem 0 0'>No fault events recorded in this device's log. A fresh boot or an event-log wipe also looks like this.</p>`;
   return;
  }
  $('faultHistory').innerHTML = rows.map(e => {
   const m = (e.msg||'').match(/fault · (\S+) (?:code=(\d+)|cleared)/);
   if (!m) return '';
   const addr = m[1];
   const isCleared = !m[2];
   const codeNum = m[2] ? parseInt(m[2], 10) : null;
   const code = codeNum ? codeKey(codeNum) : null;
   const when = e.epoch ? new Date(e.epoch * 1000).toLocaleString() : `+${Math.round(e.tsMs/1000)} s`;
   if (isCleared) {
    return `<div class='diag-row'>
     <span class='k'><svg class='ico' style='color:var(--ok)'><use href='/icons.svg#check'/></svg> <strong>Cleared</strong> on <code>${addr}</code></span>
     <span class='v' style='color:var(--text-3);font-size:.82rem'>${when}</span>
    </div>`;
   }
   const f = code ? FAULTS[code] : null;
   return `<div class='diag-row'>
    <span class='k'>
     <strong><code>${code}</code></strong> · ${f ? f.name : 'unknown code'} on <code>${addr}</code>
     <span style='display:block;color:var(--text-3);font-size:.78rem;margin-top:.15rem'>${when}</span>
    </span>
    <span class='v'>${f ? severityChip(f.sev) : ''}</span>
   </div>`;
  }).join('');
 } catch(e){
  $('faultHistory').innerHTML = `<p style='color:var(--bad);font-size:.85rem;margin:0'>Couldn't load history: ${e.message}</p>`;
 }
}

// Static catalog list. Searchable. Sorted by severity then code.
function renderCatalog(query){
 const q = (query||'').trim().toLowerCase();
 const codes = Object.keys(FAULTS).sort((a,b) => {
  const sa = SEV_RANK[FAULTS[a].sev], sb = SEV_RANK[FAULTS[b].sev];
  if (sa !== sb) return sa - sb;
  return a.localeCompare(b);
 });
 const filtered = codes.filter(c => {
  if (!q) return true;
  if (c.toLowerCase().includes(q)) return true;
  if (q.match(/^\d+$/) && c.includes(q)) return true;
  const f = FAULTS[c];
  return (f.name + ' ' + f.meaning + ' ' + f.action).toLowerCase().includes(q);
 });
 if (!filtered.length) {
  $('faultCatalog').innerHTML = `<p style='color:var(--text-3);font-size:.9rem;margin:.3rem 0 0'>Nothing matches "${query}".</p>`;
  return;
 }
 // Group by severity so the user sees structure ("oh, all these
 // CRITICAL items at the top aren't *active* — they're just the
 // sorted list"). Suppress headers when a search query is active —
 // the result count is small enough to read flat.
 const sevHeader = {
  critical:  'Critical · service or safety',
  installer: 'Installer-level · config / commissioning',
  warn:      'Warning · sensor faults, ignored states',
  info:      'Info · expected during normal operation',
 };
 const expanded = new Set();
 let lastSev = null;
 const html = filtered.map(c => {
  const f = FAULTS[c];
  let header = '';
  if (!q && f.sev !== lastSev) {
   lastSev = f.sev;
   header = `<div class='sev-header' style='color:var(--text-3);font-size:.72rem;text-transform:uppercase;letter-spacing:.08em;margin:1.1rem 0 .4rem;padding-bottom:.25rem;border-bottom:1px solid var(--border)'>${sevHeader[f.sev]||f.sev}</div>`;
  }
  return header + `<div class='diag-row fsv-has-detail' data-code='${c}'>
    <span class='k'>
     <strong><code>${c}</code></strong>
     <span style='color:var(--text-3);font-size:.82rem;margin-left:.4rem'>${f.name}</span>
    </span>
    <span class='v'>${severityChip(f.sev)}</span>
   </div>`;
 }).join('');
 $('faultCatalog').innerHTML = html;

 // Delegate click for expand/collapse. Re-rendered each search, so
 // re-bind every time.
 document.querySelectorAll('#faultCatalog .fsv-has-detail').forEach(el => {
  el.addEventListener('click', () => {
   const next = el.nextElementSibling;
   if (next && next.classList.contains('fsv-detail')) { next.remove(); return; }
   const div = document.createElement('div');
   div.className = 'fsv-detail';
   div.innerHTML = faultDetail(el.dataset.code);
   el.after(div);
  });
 });
}

// Remember the last search query across page reloads. The faults
// catalog is dense and the user often refines a search over several
// visits — resetting to blank every time was a paper cut.
const FAULT_SEARCH_KEY = 'hs.faultSearch';
$('faultSearch').addEventListener('input', e => {
 const q = e.target.value;
 if (q) localStorage.setItem(FAULT_SEARCH_KEY, q);
 else localStorage.removeItem(FAULT_SEARCH_KEY);
 renderCatalog(q);
});

refreshCurrent();
refreshHistory();
const savedQuery = localStorage.getItem(FAULT_SEARCH_KEY) || '';
if (savedQuery) $('faultSearch').value = savedQuery;
renderCatalog(savedQuery);
setInterval(refreshCurrent, 5000);
setInterval(refreshHistory, 30000);
)JS";

void registerRoutes(WebServer &server) {
    server.on("/faults", HTTP_GET, [](){
        if (!requireAuth()) return;
        sendHtml(FAULTS_HTML_GZ, FAULTS_HTML_GZ_LEN);
    });
    server.on("/faults.js", HTTP_GET, [](){
        serveGzippedJs(FAULTS_PAGE_JS_GZ, FAULTS_PAGE_JS_GZ_LEN);
    });
}

}   // namespace routes::faults
