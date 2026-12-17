// /config/firmware — extracted from web_server.cpp as part of Phase C.1 (2026-05-29).

#include "src/web/routes/update.h"
#include "src/web/web_helpers.h"
#include "src/web/ui_styles.h"
#include "src/build/web_assets_gz.h"

namespace routes::update {

static const char UPDATE_HTML[] PROGMEM =
    UI_HEAD("Firmware — HeatSync")
    R"H(<body><div class='app'>
)H"
    UI_BRAND_NAV
    R"H(
<p style='margin:.4rem 0 1rem'><a href='/config' style='color:var(--text-2);text-decoration:none;font-size:.88rem'>← Settings</a></p>

<h1 class='hero'>Firmware</h1>
<p class='hero-sub'>Self-updating, with automatic rollback if a new release fails to boot. Releases are signed and pulled straight from GitHub Pages — no proxy, no opaque vendor cloud.</p>

<div id='updateStatus' class='card'>
 <div class='card-title'>
  <span>Current firmware</span>
  <span class='chip ok' id='statusChip' hidden>up to date</span>
 </div>
 <div style='display:flex;align-items:center;justify-content:space-between;gap:1rem;flex-wrap:wrap'>
  <div style='flex:1;min-width:12rem'>
   <div style='font-size:1.4rem;font-weight:600;letter-spacing:-.01em' id='currentVer'>—</div>
   <p style='color:var(--text-3);font-size:.82rem;margin:.25rem 0 0' id='lastCheckedLine'>Loading…</p>
  </div>
  <div style='display:flex;align-items:center;gap:.5rem'>
   <span id='checkStatus' role='status' aria-live='polite' style='font-size:.78rem;color:var(--text-3)'></span>
   <button type='button' class='btn' id='checkNowBtn' style='background:transparent;border:1px solid var(--border);color:var(--text-2);padding:.4rem .85rem;font-size:.85rem;white-space:nowrap'>Check now</button>
  </div>
 </div>
</div>

<div id='availablePanel' class='card' hidden style='border-color:var(--accent);background:linear-gradient(180deg,rgba(34,211,238,0.06),transparent)'>
 <div class='card-title'><span><svg class='ico' style='color:var(--accent)'><use href='/icons.svg#sparkles'/></svg> Update available</span><span class='chip ok' id='availableVer'>—</span></div>
 <div style='display:grid;grid-template-columns:1fr 1fr;gap:.6rem;font-size:.86rem;margin:.4rem 0 .6rem'>
  <div>
   <div class='section-eyebrow'>Released</div>
   <div id='availableReleased'>—</div>
  </div>
  <div>
   <div class='section-eyebrow'>Size</div>
   <div id='availableSize'>—</div>
  </div>
 </div>
 <div id='availableHighlights' hidden style='margin:0 0 .7rem;padding:.55rem .8rem;background:rgba(34,211,238,0.06);border-left:2px solid var(--accent);border-radius:4px'>
  <div style='color:var(--text-3);font-size:.72rem;text-transform:uppercase;letter-spacing:.05em;margin-bottom:.3rem'>What's new</div>
  <ul id='availableHighlightsList' style='margin:0;padding:0 0 0 1.05rem;color:var(--text);font-size:.86rem;line-height:1.45'></ul>
 </div>
 <p style='color:var(--text-2);font-size:.88rem;margin:0 0 .6rem'>The device downloads the binary directly from GitHub (no proxy), verifies its SHA-256, and flashes the inactive OTA partition. If anything fails during the first 30 s post-reboot, the previous version is automatically restored.</p>
 <div style='display:flex;align-items:center;gap:.5rem;flex-wrap:wrap'>
  <a id='releaseNotesLink' href='#' target='_blank' class='btn' style='background:transparent;border:1px solid var(--border);color:var(--text-2);padding:.5rem .9rem;font-size:.85rem;text-decoration:none'>Full release notes →</a>
  <span style='flex:1'></span>
  <button type='button' class='btn primary' id='installLatestBtn' style='padding:.55rem 1.1rem;font-size:.9rem'>Install latest</button>
 </div>
 <div id='installProgress' hidden style='margin-top:.7rem;font-size:.85rem;color:var(--text-2)'>
  <strong id='installProgressTitle'>Installing…</strong>
  <div style='background:var(--surface-2);border-radius:4px;overflow:hidden;height:6px;margin-top:.35rem'>
   <div id='installProgressBar' style='background:var(--accent);height:100%;width:0%;transition:width .3s'></div>
  </div>
  <p style='color:var(--text-3);font-size:.78rem;margin:.35rem 0 0'>The device will reboot once the flash completes. This page will be unreachable for ~10-15 s during the reboot. <strong>Don't power-cycle during the install</strong> — rollback can't help if the device loses power mid-flash.</p>
 </div>
</div>

<div class='card'>
 <div class='card-title'><span>Auto-update preferences</span></div>
 <p style='color:var(--text-2);font-size:.88rem;margin:0 0 .7rem'>
  Discovery and install behaviour for new releases. Manual installs
  (the panel above when an update is offered, or the upload form
  below) always work regardless of these settings.
 </p>
 <div style='display:flex;align-items:center;justify-content:space-between;gap:1rem;margin-bottom:.55rem'>
  <div>
   <div style='font-size:.95rem;font-weight:500;display:inline-flex;align-items:center;gap:.55rem'>
    <svg class='ico' style='color:var(--text-2)'><use href='/icons.svg#package'/></svg>
    Auto-check for updates
   </div>
   <div style='color:var(--text-3);font-size:.78rem;margin-top:.15rem'>Polls the release manifest every 6 hours. Cheap; no install action.</div>
  </div>
  <label class='toggle'><input type='checkbox' id='updAutoCheck'><span class='sw'></span></label>
 </div>
 <div style='display:flex;align-items:center;justify-content:space-between;gap:1rem;margin-bottom:.55rem'>
  <div>
   <div style='font-size:.95rem;font-weight:500;display:inline-flex;align-items:center;gap:.55rem'>
    <svg class='ico' style='color:var(--text-2)'><use href='/icons.svg#package'/></svg>
    Auto-install in quiet window
   </div>
   <div style='color:var(--text-3);font-size:.78rem;margin-top:.15rem'>When a new release exists AND local time is in the window below, the device installs and reboots on its own.</div>
  </div>
  <label class='toggle'><input type='checkbox' id='updAutoInstall'><span class='sw'></span></label>
 </div>
 <div style='display:grid;grid-template-columns:1fr 1fr;gap:.55rem;margin-bottom:.55rem'>
  <label style='display:flex;flex-direction:column;gap:.2rem;font-size:.82rem;color:var(--text-2)'>
   Window start (h)
   <input type='number' inputmode='decimal' id='updWindowStart' min='0' max='23' step='1'>
  </label>
  <label style='display:flex;flex-direction:column;gap:.2rem;font-size:.82rem;color:var(--text-2)'>
   Window end (h)
   <input type='number' inputmode='decimal' id='updWindowEnd' min='0' max='23' step='1'>
  </label>
 </div>
 <p style='color:var(--text-3);font-size:.78rem;margin:0 0 .7rem'>
  Hour range applies in the device's local time. Start &lt; end is a same-day
  window (e.g. 02:00-05:00). Start &gt; end wraps midnight (e.g. 22:00-05:00
  covers either side of midnight).
 </p>
 <div style='display:flex;justify-content:flex-end;gap:.5rem;align-items:center'>
  <span id='settingsMsg' style='font-size:.82rem;color:var(--text-3);flex:1'></span>
  <button type='button' class='btn primary sm' id='updSaveBtn'>Save settings</button>
 </div>
</div>

<details class='card'>
 <summary style='cursor:pointer;font-size:.95rem;font-weight:500;color:var(--text-2);list-style:none;display:flex;align-items:center;gap:.5rem'>
  <svg class='ico'><use href='/icons.svg#settings'/></svg>
  Manual upload (emergency / recovery)
  <span style='margin-left:auto;color:var(--text-3);font-size:.78rem'>tap to expand</span>
 </summary>
 <hr style='border:0;border-top:1px solid var(--border);margin:.85rem 0 1rem'>
 <p style='color:var(--text-2);font-size:.88rem;margin:0 0 .7rem'>
  For builds that aren't on GitHub Releases (development snapshots, hotfixes, bisecting a regression). Upload a <code>.bin</code> compiled locally with <code>./build.sh build</code>. Skips the SHA verification — use carefully.
 </p>
 <form method='post' enctype='multipart/form-data'>
  <input type='file' name='firmware' accept='.bin' required>
  <div class='btn-row' style='margin-top:.8rem'>
   <button class='btn' type='submit' style='background:transparent;border:1px solid var(--border);color:var(--text-2);padding:.5rem 1rem'>Upload &amp; flash</button>
  </div>
 </form>
 <p style='color:var(--text-3);font-size:.78rem;margin:.6rem 0 0'>
  Don't power off during upload — takes ~15 s. If the new firmware doesn't boot, hold the ATOM button for 10 seconds to factory reset.
 </p>
</details>

<script src='/update.js'></script>

</div></body></html>)H";

static const char UPDATE_PAGE_JS[] PROGMEM = R"JS(
const $=id=>document.getElementById(id);

function fmtBytes(b){
 if (!b) return '—';
 if (b < 1024) return b + ' B';
 if (b < 1024*1024) return (b/1024).toFixed(1) + ' KB';
 return (b/(1024*1024)).toFixed(2) + ' MB';
}
function relativeAge(epochSec){
 if (!epochSec) return 'never';
 const d = Math.max(0, Math.floor((Date.now()/1000) - epochSec));
 if (d < 60)        return `${d} s ago`;
 if (d < 3600)      return `${Math.floor(d/60)} min ago`;
 if (d < 86400)     return `${Math.floor(d/3600)} h ago`;
 return `${Math.floor(d/86400)} d ago`;
}

// Strip git-describe suffix from un-tagged builds so the page shows
// the SemVer base, not "v0.8.1-3-gabc123-dirty".
const semverBase = v => (v || '').replace(/-\d+-g[0-9a-f]+(-dirty)?$/, '');

async function refresh(){
 try {
  const j = await (await fetch('/api/update/status')).json();
  $('currentVer').textContent = 'v' + (semverBase(j.current) || '?');
  const lastTxt = j.lastError
    ? `Last check: ${relativeAge(j.lastCheckedEpoch)} · error: ${j.lastError}`
    : j.lastCheckedEpoch
      ? `Last checked ${relativeAge(j.lastCheckedEpoch)}`
      : 'No check completed yet.';
  $('lastCheckedLine').textContent = lastTxt;

  // Positive feedback: show "up to date" chip on the status card
  // when the device is current. Hidden whenever an update is offered
  // (the Update Available panel speaks for itself).
  $('statusChip').hidden = !j.checked || j.newAvailable;

  const panel = $('availablePanel');
  if (j.newAvailable) {
   panel.hidden = false;
   $('availableVer').textContent = 'v' + semverBase(j.latest);
   $('availableReleased').textContent = j.released
    ? new Date(j.released).toLocaleDateString(undefined, {day:'numeric', month:'long', year:'numeric'})
    : '—';
   $('availableSize').textContent = fmtBytes(j.size);
   $('releaseNotesLink').href = j.notesUrl || 'https://heatsync.dev/reference/changelog/';
   // Inline highlights from the manifest.
   const hl = $('availableHighlights');
   const hlList = $('availableHighlightsList');
   const lines = (j.notes || '').split('\n').map(s => s.trim()).filter(Boolean);
   if (lines.length) {
    hlList.innerHTML = lines.map(l => `<li>${l.replace(/[<&]/g, c => c === '<' ? '&lt;' : '&amp;')}</li>`).join('');
    hl.hidden = false;
   } else {
    hl.hidden = true;
   }
   if (j.installing) {
    $('installProgress').hidden = false;
    $('installProgressTitle').textContent = `Installing ${j.installPct}%`;
    $('installProgressBar').style.width = j.installPct + '%';
    $('installLatestBtn').disabled = true;
    $('installLatestBtn').textContent = 'Installing…';
   } else {
    $('installProgress').hidden = true;
    $('installLatestBtn').disabled = false;
    $('installLatestBtn').textContent = 'Install latest';
   }
  } else {
   panel.hidden = true;
  }
 } catch(e){
  $('lastCheckedLine').textContent = 'Couldn\'t load status: ' + e.message;
 }
}
async function loadSettings(){
 try {
  const j = await (await fetch('/api/update/status')).json();
  $('updAutoCheck').checked   = !!j.autoCheck;
  $('updAutoInstall').checked = !!j.autoInstall;
  $('updWindowStart').value   = j.windowStart;
  $('updWindowEnd').value     = j.windowEnd;
 } catch(e){}
}
loadSettings();

$('updSaveBtn').addEventListener('click', async () => {
 const msg = $('settingsMsg');
 const fd = new FormData();
 fd.append('autoCheck',   $('updAutoCheck').checked ? '1' : '0');
 fd.append('autoInstall', $('updAutoInstall').checked ? '1' : '0');
 fd.append('windowStart', $('updWindowStart').value);
 fd.append('windowEnd',   $('updWindowEnd').value);
 msg.textContent = 'Saving…';
 try {
  const r = await fetch('/api/update/config', { method:'POST', body: fd });
  const j = await r.json();
  if (!j.ok) throw new Error(j.error || 'save failed');
  msg.textContent = 'Saved.';
  setTimeout(() => msg.textContent = '', 2000);
 } catch(e){
  msg.textContent = 'Failed: ' + e.message;
 }
});

refresh();
setInterval(refresh, 5000);

$('checkNowBtn').addEventListener('click', async () => {
 const msg = $('checkStatus');
 msg.textContent = 'Asking the device to check…';
 try {
  await fetch('/api/update/check', {method:'POST'});
  setTimeout(async () => {
   await refresh();
   msg.textContent = 'Done.';
   setTimeout(() => msg.textContent = '', 2500);
  }, 4500);
 } catch(e){
  msg.textContent = 'Failed: ' + e.message;
 }
});

$('installLatestBtn').addEventListener('click', async () => {
 if (!confirm('Install the new firmware now? The device will be unreachable for ~10-15 s while it reboots. Don\'t power-cycle during the flash.')) return;
 const btn = $('installLatestBtn');
 btn.disabled = true;
 btn.textContent = 'Starting…';
 try {
  const r = await fetch('/api/update/install', {method:'POST'});
  const j = await r.json();
  if (!j.ok) throw new Error(j.error || 'install failed');
  // Hand off to the full-page progress overlay. It owns polling +
  // reboot detection + final version verification from here on.
  const status = await (await fetch('/api/update/status')).json();
  enterInstallProgress(status.latest, status.current);
 } catch(e){
  toast('Install failed: ' + e.message, {type:'error'});
  btn.disabled = false;
  btn.textContent = 'Install latest';
 }
});

// ─── Install-progress state machine ─────────────────────────────────────
// Replaces the whole page body with a dedicated progress card and polls
// /api/update/status aggressively. Tolerates the offline window during
// reboot. Verifies the device comes back on the target version (catches
// silent rollbacks) before declaring success.
//
// Also picks up automatically on page load if the device is already
// mid-install (user refreshed during a flash, or opened the page right
// after auto-install kicked off in the quiet window).
const INSTALL_STATES = {
 STARTING:    { label: 'Starting…',                colour: 'var(--accent)' },
 DOWNLOADING: { label: 'Downloading from GitHub',  colour: 'var(--accent)' },
 FLASHING:    { label: 'Writing the OTA partition',colour: 'var(--accent)' },
 REBOOTING:   { label: 'Rebooting',                colour: 'var(--warn)'   },
 VERIFYING:   { label: 'Verifying',                colour: 'var(--warn)'   },
 SUCCESS:     { label: 'Done',                     colour: 'var(--ok)'     },
 ROLLBACK:    { label: 'Install failed — rolled back', colour: 'var(--bad)' },
 TIMEOUT:     { label: 'Took too long',            colour: 'var(--bad)'   },
};
function renderInstallProgressShell(targetVer, fromVer){
 // Replace the whole .app body content. Restore link lets the user
 // navigate back manually if they want to abandon watching.
 const app = document.querySelector('.app');
 if (!app) return;
 app.innerHTML = `
  <header class='app-bar'><div class='app-bar-row'>
   <a class='app-brand' href='/'><span class='brand-text'><span class='brand-name'>HeatSync</span></span></a>
  </div></header>
  <h1 class='hero'>Installing v${targetVer}</h1>
  <p class='hero-sub'>Updating from v${fromVer || '?'}. This page will refresh itself when the new version is verified.</p>
  <div class='card' style='padding:1.2rem'>
   <div style='display:flex;align-items:center;gap:.7rem;margin-bottom:.7rem'>
    <span id='ipDot' class='dot' style='width:.6rem;height:.6rem;border-radius:50%;background:var(--accent);flex-shrink:0'></span>
    <strong id='ipState' style='font-size:1.05rem'>Starting…</strong>
   </div>
   <div style='background:var(--surface-2);border-radius:6px;overflow:hidden;height:8px;margin-bottom:.55rem'>
    <div id='ipBar' style='background:var(--accent);height:100%;width:0%;transition:width .4s'></div>
   </div>
   <div id='ipDetail' style='color:var(--text-2);font-size:.86rem'>—</div>
   <p style='color:var(--text-3);font-size:.78rem;margin:.9rem 0 0'>
    <strong>Don't power-cycle the device during this flash.</strong>
    If the new firmware fails to boot, the bootloader will revert
    automatically on its own.
   </p>
   <div id='ipDone' hidden style='margin-top:.9rem'>
    <a href='/update' class='btn primary' style='padding:.5rem 1.1rem;font-size:.9rem'>Back to updates</a>
    <a id='ipNotes' href='#' target='_blank' class='btn' style='background:transparent;border:1px solid var(--border);color:var(--text-2);padding:.5rem .9rem;font-size:.88rem;text-decoration:none;margin-left:.5rem'>Read release notes →</a>
   </div>
  </div>`;
}
function showInstallState(state, detail, pct){
 const s = INSTALL_STATES[state];
 if (!s) return;
 const dot = $('ipDot'), label = $('ipState'), bar = $('ipBar'), det = $('ipDetail');
 if (dot)   dot.style.background   = s.colour;
 if (label) label.textContent      = s.label;
 if (bar && pct != null) {
  bar.style.background = s.colour;
  bar.style.width      = pct + '%';
 }
 if (det && detail) det.textContent = detail;
}
async function fetchStatusWithTimeout(ms){
 const ctrl = new AbortController();
 const id = setTimeout(() => ctrl.abort(), ms);
 try {
  const r = await fetch('/api/update/status', { signal: ctrl.signal, cache: 'no-store' });
  clearTimeout(id);
  if (!r.ok) return null;
  return await r.json();
 } catch(e) { clearTimeout(id); return null; }
}
async function enterInstallProgress(targetVer, fromVer){
 renderInstallProgressShell(targetVer, fromVer);
 const startMs = Date.now();
 let everSawInstalling = false;
 while (true) {
  const elapsed = (Date.now() - startMs) / 1000;
  if (elapsed > 600) {
   showInstallState('TIMEOUT', 'No response after 10 minutes. Try opening /update and checking the version manually.', 100);
   $('ipDone').hidden = false;
   break;
  }
  const j = await fetchStatusWithTimeout(4000);
  if (!j) {
   // Device unreachable. Always treat this as "rebooting" once
   // we've seen any sign of activity; otherwise wait for the
   // first tick to fire.
   showInstallState('REBOOTING',
     'Device is offline (this is normal — the new firmware is booting).',
     everSawInstalling ? 100 : 0);
   await new Promise(r => setTimeout(r, 1500));
   continue;
  }
  if (j.installing) {
   everSawInstalling = true;
   if (j.installPct < 100) {
    showInstallState('DOWNLOADING',
      `Streamed ${j.installPct}% of ~${(j.size/1024/1024).toFixed(1)} MB from GitHub.`,
      Math.max(5, j.installPct));
   } else {
    showInstallState('FLASHING',
      'Download complete. Writing to flash; the device will reboot in a few seconds.',
      100);
   }
  } else if (j.current === targetVer) {
   showInstallState('SUCCESS',
     `Device is running v${targetVer}. Took ${elapsed.toFixed(0)} s end-to-end.`,
     100);
   const notes = $('ipNotes');
   if (notes && j.notesUrl) notes.href = j.notesUrl;
   $('ipDone').hidden = false;
   break;
  } else if (everSawInstalling && elapsed > 25) {
   // Came back online on a different version than expected. Bootloader
   // rollback fired, or the user's manifest changed mid-install.
   showInstallState('ROLLBACK',
     `Expected v${targetVer} but the device booted v${j.current}. If the install failed, the bootloader has restored the previous firmware. Check /update for details.`,
     100);
   $('ipDone').hidden = false;
   break;
  } else if (j.lastError) {
   showInstallState('ROLLBACK',
     `Install error: ${j.lastError}`,
     100);
   $('ipDone').hidden = false;
   break;
  } else {
   showInstallState('STARTING',
     'Waiting for the device to begin the download…');
  }
  await new Promise(r => setTimeout(r, 1500));
 }
}

// Auto-enter the progress overlay on page load if an install is
// already running. Covers two cases: (a) user refreshed during a
// flash they started themselves, (b) user opened /update right after
// an auto-install kicked off in the quiet window. Also honours
// `?install=auto` — set when the user comes here from the dashboard
// banner's Install button. In that case we skip the confirm dialog
// (they already chose) and trigger the install immediately. If an
// install is already running we just enter the overlay; ?install=auto
// is a no-op in that case (prevents a double-install request).
(async () => {
 try {
  const j = await (await fetch('/api/update/status')).json();
  if (j.installing) { enterInstallProgress(j.latest, j.current); return; }
  const autoInstall = new URLSearchParams(location.search).get('install') === 'auto';
  if (autoInstall && j.newAvailable) {
   // Clean up the URL so a refresh doesn't re-trigger install.
   history.replaceState({}, '', location.pathname);
   const r = await fetch('/api/update/install', { method:'POST' });
   const ij = await r.json();
   if (!ij.ok) throw new Error(ij.error || 'install failed');
   const status = await (await fetch('/api/update/status')).json();
   enterInstallProgress(status.latest, status.current);
  }
 } catch(e){
  toast('Auto-install failed: ' + e.message, {type:'error'});
 }
})();
)JS";

void registerRoutes(WebServer &server) {
    server.on("/config/firmware", HTTP_GET, [](){
        if (!requireAuth()) return;
        sendHtml(UPDATE_HTML_GZ, UPDATE_HTML_GZ_LEN);
    });
    server.on("/update.js", HTTP_GET, [](){
        serveGzippedJs(UPDATE_PAGE_JS_GZ, UPDATE_PAGE_JS_GZ_LEN);
    });
}

}   // namespace routes::update
