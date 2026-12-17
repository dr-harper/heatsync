// /config/troubleshooting — extracted from web_server.cpp as part of Phase C.1 (2026-05-29).

#include "src/web/routes/system_check.h"
#include "src/web/web_helpers.h"
#include "src/web/ui_styles.h"
#include "src/build/web_assets_gz.h"

namespace routes::system_check {

// ─── /config/troubleshooting ───────────────────────────────────────────
// Help-first landing for "something isn't working". Three cards:
//
//  1. Quick links — Live diagnostics / Bus sniffer / Faults catalogue.
//     Most issues are answered by one of these existing pages; the
//     troubleshooting page is just a more discoverable jumping-off.
//
//  2. System check — generates a redacted markdown report bundling
//     firmware, heat-pump identity, bus decode coverage, and config
//     state. Powers the maintainer-side support workflow + the future
//     crowdsourced compatibility table. The generator runs in stages
//     with progressive feedback (~1.5 s total) so the user sees what
//     was identified before the full report renders.
//
//  3. The report itself, with Copy + Open-issue buttons.
static const char SYSTEM_CHECK_HTML[] PROGMEM =
    UI_HEAD("Troubleshooting — HeatSync")
    R"H(<body><div class='app'>
)H"
    UI_BRAND_NAV
    R"H(
<p style='margin:.4rem 0 1rem'><a href='/config' style='color:var(--text-2);text-decoration:none;font-size:.88rem'>← Settings</a></p>

<h1 class='hero'>Troubleshooting</h1>
<p class='hero-sub'>When something isn't working — or you just want to share what your unit is doing with the maintainer — start here.</p>

<div class='card'>
 <div class='card-title'><span>Quick links</span></div>
 <p style='font-size:.86rem;color:var(--text-2);margin:.1rem 0 .8rem'>Most issues are answered by one of these pages. Try them first.</p>
 <div style='display:flex;flex-direction:column;gap:.45rem'>
  <a class='set-row' href='/diagnostics' data-nav='/diagnostics' style='border:1px solid var(--border);border-radius:8px;padding:.7rem .8rem;text-decoration:none;color:var(--text);display:flex;align-items:center;gap:.7rem'>
   <svg class='ico'><use href='/icons.svg#zap'/></svg>
   <span style='flex:1'><strong>Live diagnostics</strong> · every decoded sensor, grouped by subsystem</span>
   <span class='chev' style='color:var(--text-3)'>›</span>
  </a>
  <a class='set-row' href='/sniffer' data-nav='/sniffer' style='border:1px solid var(--border);border-radius:8px;padding:.7rem .8rem;text-decoration:none;color:var(--text);display:flex;align-items:center;gap:.7rem'>
   <svg class='ico'><use href='/icons.svg#radio'/></svg>
   <span style='flex:1'><strong>Bus sniffer</strong> · every (source, msgNo) tuple seen on the wire</span>
   <span class='chev' style='color:var(--text-3)'>›</span>
  </a>
  <a class='set-row' href='/faults' data-nav='/faults' style='border:1px solid var(--border);border-radius:8px;padding:.7rem .8rem;text-decoration:none;color:var(--text);display:flex;align-items:center;gap:.7rem'>
   <svg class='ico'><use href='/icons.svg#alert'/></svg>
   <span style='flex:1'><strong>Faults catalogue</strong> · Samsung error codes in plain English</span>
   <span class='chev' style='color:var(--text-3)'>›</span>
  </a>
 </div>
</div>

<div class='card' id='scIntro'>
 <div class='card-title'><span><svg class='ico'><use href='/icons.svg#clipboard'/></svg> System check report</span></div>
 <p style='font-size:.9rem;color:var(--text-2);margin:0 0 .7rem'>
  Bundle the device's identity, bus traffic, and redacted config into a
  shareable report — paste it into a GitHub issue when reporting
  compatibility or asking for help. Privacy-sensitive fields (Octopus
  API key, MQTT credentials, last 3 octets of router BSSID, your home
  postcode beyond the outward part, weather lat/lon finer than 10 km)
  are stripped before generation. See <a href='https://heatsync.dev/privacy/' target='_blank' style='color:var(--accent)'>Privacy & data</a> for the full redaction rules.
 </p>
 <button class='btn primary' id='scGenBtn' style='padding:.55rem 1.2rem'>Generate report</button>
 <span id='scStatus' role='status' aria-live='polite' style='margin-left:.7rem;font-size:.85rem;color:var(--text-3)'></span>
 <ul id='scStages' hidden style='list-style:none;padding:0;margin:.9rem 0 0;font-size:.85rem;line-height:1.7;color:var(--text-2)'>
  <li data-stage='hp'>   <span class='scIcon'>○</span> Identifying heat pump…</li>
  <li data-stage='bus'>  <span class='scIcon'>○</span> Counting bus registers…</li>
  <li data-stage='sys'>  <span class='scIcon'>○</span> Reading system health…</li>
  <li data-stage='cfg'>  <span class='scIcon'>○</span> Reading config (with redaction)…</li>
  <li data-stage='md'>   <span class='scIcon'>○</span> Building markdown report…</li>
 </ul>
</div>

<div class='card' id='scResult' hidden>
 <div class='card-title'>
  <span><svg class='ico'><use href='/icons.svg#clipboard'/></svg> Your system-check report</span>
  <span id='scSummary' class='chip muted' style='font-size:.7rem;font-weight:400'></span>
 </div>
 <div style='display:flex;gap:.5rem;flex-wrap:wrap;margin-bottom:.7rem'>
  <button class='btn primary' id='scCopyBtn'>Copy to clipboard</button>
  <a class='btn' id='scIssueLink' href='#' target='_blank' rel='noopener' style='background:transparent;border:1px solid var(--border);color:var(--text)'>Open new issue ↗</a>
  <span id='scCopyStatus' role='status' aria-live='polite' style='font-size:.82rem;color:var(--ok);align-self:center'></span>
 </div>
 <p style='font-size:.78rem;color:var(--text-3);margin:0 0 .55rem'>
  Click <strong>Copy</strong> then <strong>Open new issue</strong>: the issue body is intentionally not URL-prefilled (GitHub limits the URL length to ~8 KB and the report is bigger). Paste the report into the issue body once GitHub opens.
 </p>
 <pre id='scMarkdown' style='background:var(--surface);border:1px solid var(--border);border-radius:8px;padding:.7rem .85rem;overflow:auto;max-height:60vh;font-family:var(--mono);font-size:.74rem;line-height:1.5;white-space:pre-wrap;color:var(--text-2);margin:0'></pre>
</div>

</div>
<script src='/system-check.js'></script></body></html>)H";

static const char SYSTEM_CHECK_PAGE_JS[] PROGMEM = R"JS(
const $=id=>document.getElementById(id);
const ISSUE_URL = 'https://github.com/dr-harper/heatsync/issues/new?title=' +
  encodeURIComponent('System check report — ');
$('scIssueLink').href = ISSUE_URL;

// Progressive feedback. Each stage:
//   1. Fires its fetch (most ~50-200 ms on a settled bus)
//   2. Updates its row to "✓ <one-line summary of what was identified>"
// Visible progress is more reassuring than a 1.5 s spinner, and the
// summaries answer "did you actually see X on my unit?" before the
// user reads the full report. The five stages run sequentially so the
// device's web server doesn't get four concurrent fetches.
async function setStage(key, state, summary) {
 const li = document.querySelector(`#scStages li[data-stage='${key}']`);
 if (!li) return;
 const icon = li.querySelector('.scIcon');
 if (state === 'done')      icon.textContent = '✓';
 else if (state === 'fail') icon.textContent = '✗';
 else                       icon.textContent = '…';
 if (icon) icon.style.color =
   state === 'done' ? 'var(--ok)' : state === 'fail' ? 'var(--bad)' : 'var(--accent)';
 if (summary) {
  // Replace the "stage label…" text with "stage label — <summary>"
  const text = li.lastChild;
  if (text && text.nodeType === Node.TEXT_NODE) {
   const lbl = text.textContent.replace(/[—…].*/, '').trim();
   text.textContent = ' ' + lbl + ' — ' + summary;
  }
 }
}

$('scGenBtn').addEventListener('click', async () => {
 $('scGenBtn').disabled = true;
 $('scStatus').textContent = '';
 $('scStages').hidden = false;
 $('scResult').hidden = true;
 // Reset stage rows
 document.querySelectorAll('#scStages li').forEach(li => {
  li.querySelector('.scIcon').textContent = '○';
  li.querySelector('.scIcon').style.color = 'var(--text-3)';
 });

 try {
  // Stage 1 — heat pump identity from /api/live
  setStage('hp', 'active');
  const live = await (await fetch('/api/live')).json();
  const devs = live.devices || [];
  const indoor  = devs.find(d => d.type === 'indoor')  || {};
  const outdoor = devs.find(d => d.type === 'outdoor') || {};
  const cap   = outdoor.productCapaKw != null ? outdoor.productCapaKw.toFixed(1) + ' kW'
              : indoor.productCapaKw  != null ? indoor.productCapaKw.toFixed(1)  + ' kW'
              : 'unknown capacity';
  const comps = outdoor.compCount > 0 ? outdoor.compCount + 'x compressor'
              : indoor.compCount > 0  ? indoor.compCount  + 'x compressor' : '? compressors';
  const addr  = devs.length + ' bus address' + (devs.length === 1 ? '' : 'es');
  setStage('hp', 'done', cap + ' · ' + comps + ' · ' + addr);

  // Stage 2 — bus register count
  setStage('bus', 'active');
  const snif = await (await fetch('/api/sniffer/recent')).json();
  const entries = (snif.entries || snif || []);
  const tuples = Array.isArray(entries) ? entries.length : 0;
  setStage('bus', 'done', tuples + ' unique (source, msgNo) tuples seen');

  // Stage 3 — system health
  setStage('sys', 'active');
  const sys = await (await fetch('/api/system')).json();
  const heapKb = Math.round((sys.heapFree || 0) / 1024);
  const rssi   = sys.wifiRssi != null ? sys.wifiRssi + ' dBm' : '?';
  setStage('sys', 'done', heapKb + ' KB heap free · WiFi ' + rssi);

  // Stage 4 — config (just count what's set, never display values)
  setStage('cfg', 'active');
  const cfg = await (await fetch('/api/config')).json();
  const cfgBits = [];
  if (cfg.haEnabled) cfgBits.push('HA');
  if (cfg.mqttHost)  cfgBits.push('MQTT');
  if (cfg.dhwSchedEnabled) {
   const lbl = ['Tariff','Carbon','Efficiency','Combo','Agile'][cfg.dhwSchedMode||0] || '?';
   cfgBits.push('DHW ' + lbl);
  }
  setStage('cfg', 'done', cfgBits.length ? cfgBits.join(' · ') : '(no integrations configured)');

  // Stage 5 — full report
  setStage('md', 'active');
  const r = await fetch('/api/system-check');
  const j = await r.json();
  if (!j.ok) throw new Error(j.error || 'failed');
  setStage('md', 'done', Math.round((j.markdown || '').length / 1024 * 10) / 10 + ' KB markdown ready');

  $('scResult').hidden = false;
  $('scSummary').textContent = j.summary || '';
  $('scMarkdown').textContent = j.markdown || '';
  $('scIssueLink').href = ISSUE_URL + encodeURIComponent(j.summary || '');
  $('scResult').scrollIntoView({behavior:'smooth', block:'start'});
 } catch(e){
  $('scStatus').textContent = 'Failed: ' + e.message;
 } finally {
  $('scGenBtn').disabled = false;
 }
});

// Robust copy helper. Three paths in order:
//   1. navigator.clipboard.writeText  — modern, but ONLY exposed on
//      HTTPS or localhost. The device serves plain HTTP, so this is
//      `undefined` for most visitors. We must check existence, not
//      just try/catch (accessing .writeText on undefined throws
//      synchronously before any promise is created).
//   2. hidden textarea + document.execCommand('copy') — deprecated
//      but works on plain HTTP in 2026 browsers (Chrome, Safari iOS,
//      Firefox).
//   3. Manual selection — if both above fail, select the source
//      element so the user can ⌘C / Ctrl+C themselves.
async function copyText(text, statusEl, selectFallbackEl){
 if (navigator.clipboard && navigator.clipboard.writeText) {
  try {
   await navigator.clipboard.writeText(text);
   statusEl.textContent = '✓ copied to clipboard';
   setTimeout(() => statusEl.textContent = '', 5000);
   return true;
  } catch(e){ /* fall through */ }
 }
 const ta = document.createElement('textarea');
 ta.value = text;
 ta.style.cssText = 'position:fixed;top:-9999px;opacity:0';
 document.body.appendChild(ta);
 ta.select();
 ta.setSelectionRange(0, text.length);
 let ok = false;
 try { ok = document.execCommand('copy'); } catch(e){}
 document.body.removeChild(ta);
 if (ok) {
  statusEl.textContent = '✓ copied to clipboard';
  setTimeout(() => statusEl.textContent = '', 5000);
  return true;
 }
 if (selectFallbackEl) {
  const range = document.createRange();
  range.selectNodeContents(selectFallbackEl);
  const sel = window.getSelection();
  sel.removeAllRanges();
  sel.addRange(range);
 }
 statusEl.textContent = 'Selected — press ⌘C / Ctrl+C to copy';
 return false;
}

$('scCopyBtn').addEventListener('click', () => {
 copyText($('scMarkdown').textContent, $('scCopyStatus'), $('scMarkdown'));
});
)JS";

void registerRoutes(WebServer &server) {
    server.on("/config/troubleshooting", HTTP_GET, [](){
        if (!requireAuth()) return;
        sendHtml(SYSTEM_CHECK_HTML_GZ, SYSTEM_CHECK_HTML_GZ_LEN);
    });
    server.on("/system-check.js", HTTP_GET, [](){
        serveGzippedJs(SYSTEM_CHECK_PAGE_JS_GZ, SYSTEM_CHECK_PAGE_JS_GZ_LEN);
    });
}

}   // namespace routes::system_check
