// Demo-mode shim served at /demo.js. Activated when the page URL contains
// `?demo=1` — intercepts all fetch() calls, returns synthetic data so the
// UI renders without a live device behind it. Adds a sticky banner so the
// user knows they're in demo mode.
//
// Zero effect on real-device operation: when ?demo=1 isn't present, this
// script returns immediately at line 1.

#include "src/web/ui_styles.h"

const char UI_DEMO_JS[] PROGMEM = R"JS(
// ─── Page-shared helpers ──────────────────────────────────────────────────
// Tariff windows live on every page that talks about off-peak hours
// (home page hint, /heating, /hot-water, /schedule, /config). One copy
// here means a refactor like the multi-window switch can't leave one
// page broken — we previously had three copies and missed updating one,
// which silently blanked the /hot-water page. Each caller passes its
// own configCache; helpers stay pure.
window.tariffWindowsOf = (cfg) => {
 if (!cfg || !Array.isArray(cfg.tariffWindows)) return [];
 return cfg.tariffWindows.filter(w => w && w.startHour !== w.endHour);
};
window.tariffWindowsTextOf = (cfg) => {
 const ws = window.tariffWindowsOf(cfg);
 if (!ws.length) return 'no off-peak windows';
 const hh = h => String(h).padStart(2,'0')+':00';
 return ws.map(w => `${hh(w.startHour)}–${hh(w.endHour)}`).join(', ');
};
window.activeTariffWindowOf = (cfg, h) => {
 if (h == null) h = new Date().getHours();
 for (const w of window.tariffWindowsOf(cfg)){
  if (w.startHour <= w.endHour) {
   if (h >= w.startHour && h < w.endHour) return w;
  } else {
   if (h >= w.startHour || h < w.endHour) return w;
  }
 }
 return null;
};

(function(){
 // Always: highlight the current page's nav link + wire up the overflow menu.
 const setupNav = () => {
  try {
   // Two URL shapes to handle:
   //   • device:    /config/device       (clean URLs)
   //   • docs demo: /heatsync/demo/config-device.html
   // We canonicalise both to the device shape so a single match below
   // works for everyone. The previous one-liner used a greedy regex
   // that stripped all path segments on the device too — turning
   // /config/device into /device and making the prefix-match logic
   // light up Home on every page.
   const norm = p => {
    if (/\/demo\//.test(p)) {
     // Docs demo — strip the /…/demo/ prefix and turn the filename
     // back into a path. PAGES table writes hyphenated filenames
     // (config-device.html), so the inverse is to remap '-' to '/'.
     p = p.replace(/^.*\/demo\//, '/').replace(/\.html$/, '');
     if (p === '/index' || p === '/') return '/';
     return p.replace(/-/g, '/');
    }
    p = p.replace(/\/+$/, '') || '/';
    return p === '/index' ? '/' : p;
   };
   const cur = norm(location.pathname);
   document.querySelectorAll('a[data-nav]').forEach(a => {
    const nav = norm(a.dataset.nav);
    // Semantic + visual highlighting go together. .active drives the
    // visual state; aria-current='page' tells screen readers this link
    // corresponds to the current URL. Both cleared first so a client-
    // side route change (if ever added) can flip them cleanly.
    a.classList.remove('active');
    a.removeAttribute('aria-current');
    if (nav === cur) { a.classList.add('active'); a.setAttribute('aria-current','page'); return; }
    // Prefix-match so Settings stays lit on /config/{device,energy,…}.
    // Exclude root so Home doesn't match every URL.
    if (nav !== '/' && cur.startsWith(nav + '/')) { a.classList.add('active'); a.setAttribute('aria-current','page'); }
   });
   // Overflow ⋯ menu was deleted in v0.8.0 — everything it used to
   // host now lives under /config or in the Engineer subtabs.
  } catch(e){}
 };
 if (document.body) setupNav();
 else document.addEventListener('DOMContentLoaded', setupNav);

 // Demo-mode setup below — early-return when not in ?demo=1.
 const P = new URLSearchParams(location.search);
 if (!P.get('demo')) return;

 const t0 = Date.now();
 const jitter = (v, amp) => v + (Math.random() - 0.5) * 2 * amp;
 const tick = () => Math.floor((Date.now() - t0) / 1000);

 // Live-feeling synthetic state.
 const fake = {
  '/api/status': () => ({
   version: '0.1.0',
   uptime: '0d 0h ' + Math.max(1, tick()) + 'm',
   safeMode: { active: false, bootCounter: 0 },
   freeHeap: 220 * 1024,
   ssid: 'YourHome WiFi',
   ip: 'demo.local',
   deviceName: 'HeatSync',
   bus: {
    packetsOk: 12000 + Math.floor(tick() * 47),
    packetsDiscarded: 3,
    packetsPerSec: Math.max(0, jitter(46.4, 1.5)),
    bytesRx: 247000 + tick() * 940,
    lastPacketAgeSec: 0,
    addressCount: 2,
   },
   mqtt: {
    state: 'connected',
    clientId: 'heatsync_demo',
    lastError: 'none',
    host: '192.168.1.10',
   },
   writes: { enabled: true, txCount: 14 + Math.floor(tick() / 30), txBlocked: 0 },
   inject: { state: 'active', lastC: jitter(21.4, 0.1).toFixed(1),
             count: 4 + Math.floor(tick() / 30), target: '20.00.00' },
  }),
  '/api/bus': () => ({ addresses: ['10.00.00', '20.00.00'] }),
  '/api/ble/sensors': () => ({
   sensors: [
    { mac:'a4:c1:38:7d:34:5b', name:'Living room', kind:'BTHome_v2',
      temperatureC: jitter(21.4, 0.1), humidity: 45, battery: 87,
      rssi: Math.round(jitter(-58, 2)), ageMs: 1000 + (Date.now() % 4000), paired: true },
    { mac:'a4:c1:38:7d:34:5c', name:'', kind:'Xiaomi_ATC',
      temperatureC: jitter(19.0, 0.1), humidity: 48, battery: 92,
      rssi: Math.round(jitter(-65, 2)), ageMs: 3000 + (Date.now() % 5000), paired: false },
    { mac:'c1:bc:99:a2:fe:01', name:'', kind:'Govee_H5075',
      temperatureC: jitter(19.8, 0.1), humidity: 52, battery: 64,
      rssi: Math.round(jitter(-72, 3)), ageMs: 2000 + (Date.now() % 6000), paired: false },
   ],
   freshest: { found: true, temperatureC: jitter(21.4, 0.1), ageMs: 4000,
               mac:'a4:c1:38:7d:34:5b', name:'Living room' },
  }),
  '/api/config': () => ({
   deviceName: 'HeatSync', zoneLabel: 'Living room',
   mqttHost: 'demo-broker.local', mqttPort: 1883, mqttUser: '',
   mqttTopicPrefix: 'samsung', haDiscoveryPrefix: 'homeassistant',
   haEnabled: true, writesEnabled: true, roomTempInject: true,
   glycolPercent: 0,
   dhwSchedEnabled: true, dhwSchedMode: 2,
   dhwSchedFullTarget: 55, dhwSchedMidTarget: 45, dhwSchedHardLimit: 40,
   dhwTankVolumeL: 0,
   dhwSchedEnabled: false, dhwSchedFullTarget: 55, dhwSchedMidTarget: 45,
   dhwSchedHardLimit: 40,
   // Demo a multi-window tariff (Octopus Cosy-style: 04–07, 13–16, 22–24).
   tariffWindows: [
    {startHour: 4,  endHour: 7},
    {startHour: 13, endHour: 16},
    {startHour: 22, endHour: 24 % 24},   // 24 wraps to 0 — Cosy ends at midnight
   ],
   loadCompEnabled: false, loadCompKp: 2.0, loadCompKd: 1.0,
   loadCompTariffBoost: false, loadCompTariffAmount: 5.0,
   tariffPeakPence: 30.0, tariffOffPeakPence: 8.0,
   heatNightEnabled: false, heatNightOffset: 1.0,
   vsEnabled: true, vsSource: 0, vsMaxOffsetC: 5.0, vsMqttTopic: 'zigbee2mqtt/lounge_sensor',
   awayActive: false, awaySetbackC: 3.0,
   boostHeatingActive: false, boostHeatingUntilEpoch: 0,
   boostDhwActive: false, boostDhwUntilEpoch: 0,
  }),
  '/api/wizard/ha-check': () => ({ status: 'online', ageMs: 12000 }),
  '/api/energy/daily': () => {
   // 29 full days behind us + today's running total. Bake-in some
   // shape so the chart reads as windy weather — colder days towards
   // the middle, milder ends.
   const now = new Date();
   const today = new Date(now.getFullYear(), now.getMonth(), now.getDate());
   const days = [];
   for (let i = 29; i >= 1; i--){
    const d = new Date(today); d.setDate(d.getDate() - i);
    const yday = Math.floor((d - new Date(d.getFullYear(), 0, 0)) / 86400000) - 1;
    // Synthetic outdoor temp: starts at 5°, dips to 1°, recovers to 7°.
    const phase = Math.cos((i / 29) * Math.PI * 2) * 3;
    const outdoor = 5 - phase + (Math.random() - 0.5) * 1.5;
    // Colder day → more kWh. ~3x COP overall.
    const kwhElec  = Math.max(6, 14 - outdoor + (Math.random() - 0.5) * 1.5);
    const kwhTh    = kwhElec * (3.0 + (Math.random() - 0.5) * 0.4);
    const cycles   = 6 + Math.round(Math.random() * 8);
    days.push({ yday, year: d.getFullYear(), kwhElec, kwhThermal: kwhTh,
                cycles, outdoorAvg: +outdoor.toFixed(1) });
   }
   const minsSinceMidnight = now.getHours() * 60 + now.getMinutes();
   const todayElec = 0.008 * minsSinceMidnight + jitter(0.5, 0.2);
   return { days, todayElec, todayThermal: todayElec * 3.4 };
  },
  '/api/energy/monthly': () => {
   // Synthetic month-to-date + last-month totals. Matches the shape
   // of routes/energy_monthly.cpp so the dashboard tile renders the
   // same way in the demo as it does against a real device.
   const now = new Date();
   const daysElapsed = now.getDate();
   const daysTotal   = new Date(now.getFullYear(), now.getMonth() + 1, 0).getDate();
   const kwhElec   = 4 * daysElapsed + jitter(2, 3);       // ~120 kWh/mo
   const rate      = 28.0;
   const pence     = kwhElec * rate;
   const projected = daysElapsed > 0 ? pence * daysTotal / daysElapsed : 0;
   const lastKwh   = 138 + jitter(0, 20);
   return {
    current:   { month: now.getMonth() + 1, year: now.getFullYear(),
                 daysElapsed, daysTotal, kwhElec, pence,
                 projectedPence: projected },
    lastMonth: { month: ((now.getMonth() + 11) % 12) + 1,
                 year: now.getMonth() === 0 ? now.getFullYear() - 1 : now.getFullYear(),
                 kwhElec: lastKwh, pence: lastKwh * rate },
    ratePencePerKwh: rate,
    note: 'demo — blended peak/off-peak avg'
   };
  },
  '/api/schedule/heating': () => ({
   enabled: true,
   defaultC: 17.0,
   blocks: [
    { daysMask: 0x1F, startHour: 6,  startMin: 0, endHour: 9,  endMin: 0,  targetC: 21.0, enabled: true },
    { daysMask: 0x1F, startHour: 17, startMin: 0, endHour: 22, endMin: 0,  targetC: 21.0, enabled: true },
    { daysMask: 0x60, startHour: 8,  startMin: 0, endHour: 22, endMin: 0,  targetC: 20.0, enabled: true },
    { daysMask: 0x7F, startHour: 22, startMin: 0, endHour: 6,  endMin: 0,  targetC: 17.5, enabled: true },
    // remaining slots empty
    ...Array.from({length: 8}, () => ({daysMask:0,startHour:0,startMin:0,endHour:0,endMin:0,targetC:17,enabled:false})),
   ],
  }),
  '/api/events/persisted': () => ({
   events: [
    { tsMs: 5_400_000, epoch: Math.floor(Date.now()/1000) - 5400, level: 1,
      msg: 'load comp · skipped tick (no room temp)' },
    { tsMs: 18_000_000, epoch: Math.floor(Date.now()/1000) - 18000, level: 2,
      msg: 'bus · packet checksum mismatch (3× in 60s)' },
    { tsMs: 43_200_000, epoch: Math.floor(Date.now()/1000) - 43200, level: 1,
      msg: 'mqtt · disconnected, retrying in 30s' },
   ],
  }),
  '/api/system-check': () => ({
   ok: true,
   summary: '12.0 kW · 1x compressor · 247 msgNos · fw 0.8.21-demo',
   markdown:
    '# HeatSync system check\n\n' +
    '| | |\n|---|---|\n' +
    '| Firmware | `0.8.21-demo` |\n' +
    '| Hardware | ESP32-S3 (8 MB) |\n' +
    '| Uptime | 3d 12h 18m |\n' +
    '| Boot reason | POWERON |\n\n' +
    '## Heat pump\n\n' +
    '| | |\n|---|---|\n' +
    '| Capacity | 12.0 kW |\n' +
    '| Project code | 2024 |\n' +
    '| Compressors | 1 |\n' +
    '| Bus addresses | 10.00.00 (Outdoor) · 20.00.00 (Indoor) |\n' +
    '| Capability | Heat + cool |\n' +
    '| Active fault | None |\n\n' +
    '## Bus health\n\n' +
    '- Packets OK: 1,247,392\n' +
    '- Packets discarded: 12\n' +
    '- Decode rate: 46.4 pkt/s\n' +
    '- Unique msgNo tuples seen: 247 / 256\n\n' +
    '## System\n\n' +
    '- Heap free: 124 KB (min seen: 86 KB)\n' +
    '- Largest contiguous: 87 KB\n' +
    '- Chip temp: 42.5 °C\n' +
    '- WiFi: SSID `Vodafone-XXXX`, BSSID `AA:BB:CC:XX:XX:XX`, -38 dBm\n' +
    '- MQTT: configured\n' +
    '- Bus writes: enabled\n\n' +
    '## Configuration (redacted)\n\n' +
    '- DHW schedule: Combo (3), enabled. Full 55°C / Mid 45°C / Hard 40°C\n' +
    '- Tariff windows: 00–05\n' +
    '- Glycol: 0%\n' +
    '- Octopus: configured (key redacted, account A-XXXXXXXX)\n' +
    '- Carbon: `SO51` (outward postcode only)\n' +
    '- Weather: lat 51.0, lon -1.5 (rounded to 0.1° / ~10 km)\n' +
    '- HA discovery: enabled\n\n' +
    '## Bus traffic — every observed register\n\n' +
    '```\n' +
    '10.00.00\t0x8280\t11 changes\n' +
    '20.00.00\t0x420C\t21 changes\n' +
    '10.00.00\t0x8204\t3 changes\n' +
    '20.00.00\t0x4236\t29 changes\n' +
    '... 243 more rows ...\n' +
    '```\n\n' +
    '---\n\n' +
    '_Generated by HeatSync `0.8.21-demo` /api/system-check._\n',
  }),
  '/api/octopus/agile/status': () => {
   // 48 slots = next 24 h of Agile half-hourly prices. Synthetic
   // shape: cheap overnight wind peak, dirty morning + evening peaks,
   // midday solar dip, sprinkled negative slot near 03:00 for fun.
   const now = new Date();
   const firstEpoch = Math.floor(
    new Date(now.getFullYear(), now.getMonth(), now.getDate(),
             now.getHours(), now.getMinutes() < 30 ? 0 : 30).getTime() / 1000);
   const slots = [];
   for (let i = 0; i < 48; i++){
    const epoch = firstEpoch + i * 1800;
    const h = (new Date(epoch * 1000)).getHours() + (new Date(epoch * 1000)).getMinutes() / 60;
    const morningPeak = 18 * Math.exp(-Math.pow((h - 7.5) / 2.5, 2));
    const eveningPeak = 28 * Math.exp(-Math.pow((h - 18) / 2.3, 2));
    const overnight   = -8 * Math.exp(-Math.pow((h - 3) / 1.8, 2));
    const base = 12 + jitter(0, 1.2);
    slots.push({epoch, pence: Math.round((base + morningPeak + eveningPeak + overnight) * 100) / 100});
   }
   return {
    valid: true, slotCount: 48,
    lastFetchEpoch: Math.floor(Date.now() / 1000) - 300,
    lastError: '', slots,
   };
  },
  '/api/octopus/status': () => ({
   // Demo state: a configured Octopus Cosy account with a recent lookup.
   hasKey: true,
   keyMasked: 'sk_live_***...x2j9',
   account: 'A-12345678',
   lastValid: true,
   tariffName: 'Octopus Cosy',
   productSlug: 'COSY-22-12-08',
   peakPence: 28.99,
   offPeakPence: 7.42,
   windows: [
    {startHour: 4,  endHour: 7},
    {startHour: 13, endHour: 16},
    {startHour: 22, endHour: 0},
   ],
  }),
  '/api/cost/status': () => {
   // Synthetic day: heating mostly on peak (cold day, mostly daytime),
   // DHW almost entirely off-peak (cheap-rate tariff window), defrost
   // a couple of short bursts split across both, standby trickle on
   // both. Reconciles 8 cells → 4 legacy mode sums → 2 tariff totals.
   const hp = 6.5 + tick()/4800;     // heating peak
   const ho = 0.9;                   // heating off-peak
   const dp = 0.1;                   // dhw peak
   const do_ = 3.1 + tick()/9600;    // dhw off-peak
   const fp = 0.25, fo = 0.15;       // defrost
   const sp = 0.9, so_ = 0.5;        // standby
   const peak = hp + dp + fp + sp;
   const off  = ho + do_ + fo + so_;
   const pkRate = 30, opRate = 8;
   const todayPence = peak * pkRate + off * opRate;
   return {
    todayPence: +todayPence.toFixed(1),
    peakKwh: +peak.toFixed(3),
    offPeakKwh: +off.toFixed(3),
    peakRate: pkRate, offPeakRate: opRate,
    // Legacy mode sums (still consumed by older clients).
    heatingKwh: +(hp + ho).toFixed(3),
    dhwKwh:     +(dp + do_).toFixed(3),
    defrostKwh: +(fp + fo).toFixed(3),
    standbyKwh: +(sp + so_).toFixed(3),
    // Per-mode-per-tariff (v0.8.3+).
    heatingPeakKwh: hp,    heatingOffPeakKwh: ho,
    dhwPeakKwh:     dp,    dhwOffPeakKwh:     do_,
    defrostPeakKwh: fp,    defrostOffPeakKwh: fo,
    standbyPeakKwh: sp,    standbyOffPeakKwh: so_,
   };
  },
  '/api/weather': () => {
   // 48 hourly outdoor-temperature values, current at index 0. Smooth
   // daily cycle: cool overnight (~5 °C), warm afternoon (~12 °C),
   // gentle wobble for realism.
   const now = new Date();
   const firstHourEpoch = Math.floor(
    new Date(now.getFullYear(), now.getMonth(), now.getDate(), now.getHours()).getTime() / 1000
   );
   const hourly = [];
   for (let i = 0; i < 48; i++) {
    const d = new Date((firstHourEpoch + i * 3600) * 1000);
    const h = d.getHours();
    // Sinusoid: min ~04:00, max ~14:00. Mean 8.5 °C, amplitude 3.5 °C.
    const t = 8.5 + 3.5 * Math.sin(((h - 4) / 24) * 2 * Math.PI);
    hourly.push(+(t + jitter(0, 0.3)).toFixed(1));
   }
   return {
    valid: true,
    place: 'Romsey, UK',
    lat: 51.00, lon: -1.50,
    firstHourEpoch,
    hourly,
   };
  },
  '/api/weather/geocode': () => ({
   ok: true,
   lat: 51.00, lon: -1.50,
   place: 'Romsey, UK',
  }),
  '/api/heat-loss/state': () => ({
   ready: true,
   U: 238,                      // W/K — typical 1980s UK semi
   confidence_U: 0.85,          // 0..1 — high
   tau: 12.4,                   // h — heavy-mass building
   confidence_tau: 0.55,        // 0..1 — building
   C: 10.6,                     // MJ/K — U × τ × 3600 / 1e6
   totalSamples: 9420 + Math.floor(tick() / 10),
   eventCount: 17,
   firstSampleEpoch: Math.floor(Date.now() / 1000) - 11 * 86400,
  }),
  '/api/heat-loss/bins': () => {
   // 20 bins, dT = 0.5, 1.5, ... K. avgW ≈ U × dT with noise + cluster
   // density falling off at the extremes (typical winter mostly lives
   // in dT = 5–12 K range).
   const U = 238;
   const bins = [];
   for (let i = 0; i < 20; i++) {
    const dT = i + 0.5;
    // Heavier counts in the middle of the range.
    const weight = Math.exp(-Math.pow((dT - 8) / 4.5, 2));
    const count = Math.round(50 * weight) + (dT > 1 && dT < 16 ? 5 : 0);
    if (count === 0) { bins.push({ count: 0, sumW: 0 }); continue; }
    const avgW = U * dT + jitter(0, 80);
    bins.push({ count, sumW: Math.round(avgW * count) });
   }
   return { U, bins };
  },
  '/api/heat-loss/events': () => {
   const now = Math.floor(Date.now() / 1000);
   const events = [];
   for (let i = 0; i < 8; i++) {
    const start = now - (i + 1) * 86400 + jitter(0, 7200);
    const dur = Math.round(jitter(7200, 1200));         // ~2 h cool-downs
    const startIndoor = +(20.5 + jitter(0, 0.3)).toFixed(1);
    const endIndoor   = +(startIndoor - jitter(1.4, 0.3)).toFixed(1);
    const avgOutdoor  = +(jitter(4.5, 1.5)).toFixed(1);
    const tau         = +jitter(12, 1.2).toFixed(1);
    events.push({
     startEpoch: Math.round(start),
     durationSec: dur,
     startIndoor, endIndoor, avgOutdoor,
     fittedTauHours: i % 3 === 2 ? undefined : tau,     // a couple have no fit
    });
   }
   return { events };
  },
  '/api/virtual-setpoint/status': () => ({
   enabled: true, status: 'offset sampled',
   desiredC: 21.0, offsetC: 2.5, unitTargetC: 23.5,
   referenceC: 20.6, referenceAgeS: 42, referenceFrom: 'ble',
   controllerC: 23.1, compressorIdleS: 840,
  }),
  '/api/load-comp/status': () => ({
   enabled: false,
   status: 'disabled — using fixed curve',
   offset: 0.0,
  }),
  '/api/fsv/status': () => ({ active: false, index: 0, total: 0 }),
  '/api/coredump/info': () => ({ hasDump: false, size: 0, fwVersion: '0.6.2' }),
  '/api/display/config': () => ({ showGlance: true, showDhw: true,
    showEnergy: true, showSystem: true, headlineGlance: 0, headlineDhw: 0,
    headlineEnergy: 0, headlineSystem: 0, brightness: 140 }),
  '/api/system': () => ({
   fw: '0.6.2',
   chipModel: 'ESP32-S3',
   chipRev: 1,
   chipCores: 2,
   sdkVersion: 'v4.4.7-dirty',
   mac: '24:6F:28:DE:M0:01',
   resetReason: 'POWERON',
   heap: {
    free: 220 * 1024,
    minFree: 184 * 1024,
    largestBlock: 90 * 1024,
   },
  }),
  '/api/events': () => {
   const now = Date.now();
   return {
    now,
    events: [
     { t: now - 30 * 1000,        lvl: 0, m: 'Carbon forecast refreshed (South England, 48 slots)' },
     { t: now - 4 * 60 * 1000,    lvl: 0, m: 'Weather refreshed (Romsey, UK)' },
     { t: now - 18 * 60 * 1000,   lvl: 0, m: 'MQTT keep-alive' },
     { t: now - 47 * 60 * 1000,   lvl: 1, m: 'Bus packet rate dipped to 38/s for 4 s' },
     { t: now - 2 * 3600 * 1000,  lvl: 0, m: 'Heat-loss event captured (τ = 12.4 h)' },
     { t: now - 5 * 3600 * 1000,  lvl: 0, m: 'DHW reached target (52 °C)' },
     { t: now - 14 * 3600 * 1000, lvl: 0, m: 'Off-peak window started (04:00)' },
    ],
   };
  },
  '/api/update/status': () => ({
   newAvailable: true,
   current: '0.8.4',
   latest:  '0.8.5',
   released: new Date(Date.now() - 18 * 3600 * 1000).toISOString(),
   notesUrl: 'https://heatsync.dev/reference/changelog/',
   notes:
     'In-app release notes — Update card now lists what\'s new inline\n' +
     'Less hopping to the docs site to see what an update contains',
   installing: false,
   installPct: 0,
  }),
  '/api/auth/token': () => ({ hasToken: true, prefix: 'aB12' }),
  '/api/wifi/scan': () => ({
   savedSsid: 'Badgers', currentBssid: '94:F7:BE:33:5D:12', preferredBssid: '',
   results: [
    {ssid:'Badgers', bssid:'94:F7:BE:11:11:11', rssi:-45, channel:6,  current:false},
    {ssid:'Badgers', bssid:'94:F7:BE:33:5D:12', rssi:-86, channel:13, current:true},
    {ssid:'Neighbour-2G', bssid:'AA:BB:CC:DD:EE:FF', rssi:-71, channel:11, current:false}
   ]
  }),
  '/api/dhw-model': () => ({
   state: 'idle', confidence: 'medium',
   volumeL: 285, standingLossWperK: 2.1,
   cycleCount: 4, coolEventCount: 2,
   lastCycleVolumeL: 290, lastCycleDurationMin: 38.5, lastCycleDeltaT: 12.2
  }),
  '/api/dhw-schedule/status': () => ({
   enabled: true, mode: 2, hour: new Date().getHours(), offPeak: false,
   status: 'efficiency · waiting for warmest hour',
   reheatMin: 60, tankVolumeSource: 'default-60min',
   effWindow: {
    startEpoch: Math.floor(Date.now()/1000) + 3*3600,
    endEpoch:   Math.floor(Date.now()/1000) + 4*3600,
    forecastPeakC: 28.5
   }
  }),
  '/api/baseline': () => ({
   state: 'idle', remainingSec: 0, elapsedSec: 0, samples: 0,
   stored: { valid: true, tempC: 82.4, stddev: 0.4,
             capturedEpoch: Math.floor(Date.now()/1000) - 3*86400,
             uptimeAtCapture: 3600 }
  }),
  '/api/diagnose': () => ({
   fw: '0.6.2',
   uptime: '0d 0h ' + Math.max(1, tick()) + 'm',
   bus: { packetsOk: 12000 + Math.floor(tick() * 47), packetsPerSec: 46.4 },
   mqtt: { state: 'connected', clientId: 'heatsync_demo' },
   heap: { free: 220 * 1024, minFree: 184 * 1024 },
   lastReset: 'POWERON',
   note: 'Demo diagnose snapshot — synthetic data, no real device.',
  }),
  '/api/carbon/status': () => {
   // 48 half-hour slots = next 24 h of UK grid intensity (gCO2/kWh).
   // Shape it to look like a real day: cheap+clean overnight wind/nuclear,
   // dirty gas-peaker morning peak, midday solar dip, dirty evening peak,
   // then back down overnight.
   const total = 48;
   const now = new Date();
   // Align first slot to the most recent half-hour boundary.
   const firstSlotEpoch = Math.floor(
    new Date(now.getFullYear(), now.getMonth(), now.getDate(),
             now.getHours(), now.getMinutes() < 30 ? 0 : 30).getTime() / 1000
   );
   const forecast = [];
   for (let i = 0; i < total; i++) {
    const slotDate = new Date((firstSlotEpoch + i * 1800) * 1000);
    const h = slotDate.getHours() + slotDate.getMinutes() / 60;
    const morningPeak = 220 * Math.exp(-Math.pow((h - 7.5) / 2.0, 2));
    const eveningPeak = 240 * Math.exp(-Math.pow((h - 18.5) / 2.3, 2));
    const solarDip    = -60 * Math.exp(-Math.pow((h - 13) / 2.0, 2));
    const base = 140;
    const wobble = jitter(0, 6);
    forecast.push(Math.max(60, Math.round(base + morningPeak + eveningPeak + solarDip + wobble)));
   }
   return {
    enabled: true,
    valid: true,
    region: 'South England',
    postcode: 'SO51',
    currentG: forecast[0],
    firstSlotEpoch,
    forecast,
   };
  },
  '/api/live': () => ({
   devices: [
    {
     address: '20.00.00', name: 'Indoor', type: 'indoor', ageMs: 1200,
     power: true, mode: 'heat', fan: 'auto',
     roomTemp: jitter(21.4, 0.1), targetTemp: 21.0, outdoorTemp: jitter(7.3, 0.1),
     evaIn: jitter(35.1, 0.2), evaOut: jitter(12.8, 0.3),
     flowTarget: 38.5, flowActual: jitter(38.2, 0.2), waterInlet: jitter(34.6, 0.2),
     tankTemp: jitter(51.2, 0.05), dhwTarget: 52.0,
     dhwPower: true, dhwMode: 'Eco',
     // Anti-legionella schedule (FSV3041–3045). Demo defaults: enabled,
     // every Saturday at 04:00, hold 65 °C for 60 min.
     disinfectionEnabled: true,
     disinfectionDay: 6,            // Saturday
     disinfectionHour: 4,
     disinfectionTargetC: 65.0,
     disinfectionDurationMin: 60,
     powerW: jitter(1247, 30), energyKwh: 18.4 + tick()/3600,
     energyGeneratedKwh: 66.3 + (tick()/3600)*3.6,
     currentA: jitter(5.42, 0.05), voltageV: jitter(230.1, 0.5),
     oduMode: 2, heatCool: 2, errorCode: 0,
     // Deep diagnostics
     pumpOn: true, pumpPwm: 65, flowRate: jitter(18.4, 0.2), flowSensorV: 2.31,
     valve3Way: 0, defrostState: 0,
     humidity: 45, eevIndoor: 240,
     // Quiet-mode cluster — three raw registers (for the diagnostics
     // page) + the canonical quietActive bool the dashboard pill reads.
     // Demo state: quiet OFF, all three registers reporting consistent.
     quietMode: false, quietModeAlt: false, quietLevel: 0,
     quietActive: false,
    },
    {
     address: '10.00.00', name: 'Outdoor', type: 'outdoor', ageMs: 800,
     outdoorTemp: jitter(7.3, 0.1),
     productCapaKw: 12, compCount: 1, projectCode: 2024,
     powerW: jitter(1247, 30), energyKwh: 18.4 + tick()/3600,
     currentA: jitter(5.42, 0.05), voltageV: jitter(230.1, 0.5),
     oduMode: 2, heatCool: 2,
     // Compressor + outdoor diagnostics
     compFreq: jitter(47, 0.5), compFreqTarget: 50, compFreqOrder: 50,
     compOn: true, fanRpm: jitter(620, 10),
     eevMain: 320,
     dischargeTemp: jitter(76, 0.3), suctionTemp: jitter(8, 0.2),
     highSatTemp: 42, lowSatTemp: 2,
    },
   ],
  }),
  '/api/sniffer/recent': () => {
   const now = Date.now();
   // Make one register "recently changed" for demo flavour
   const changedRecently = (now / 1000 | 0) % 30 < 5;
   return {
    totalSamples: 24871 + tick() * 47,
    entries: [
     { source:'20.00.00', msgNo:0x4204, value:jitter(21.4,0.1), prevValue:21.3,
       samples:1247+tick()*8, changes:42, sinceChangeMs:1200,
       lastChangedMsAbs: now-1200, wellKnown:true },
     { source:'20.00.00', msgNo:0x4247, value:38.5, prevValue:38.0,
       samples:212+tick()*2, changes:6, sinceChangeMs:48000,
       lastChangedMsAbs: now-48000, wellKnown:true },
     { source:'10.00.00', msgNo:0x8204, value:jitter(7.3,0.05), prevValue:7.2,
       samples:1188+tick()*7, changes:18, sinceChangeMs:3200,
       lastChangedMsAbs: now-3200, wellKnown:true },
     { source:'20.00.00', msgNo:0x4238, value:jitter(36.8,0.1), prevValue:36.7,
       samples:740+tick()*5, changes:24, sinceChangeMs:2100,
       lastChangedMsAbs: now-2100, wellKnown:false },
     { source:'20.00.00', msgNo:0x4237, value:jitter(51.2,0.05), prevValue:51.1,
       samples:680+tick()*4, changes:9, sinceChangeMs:24000,
       lastChangedMsAbs: now-24000, wellKnown:false },
     { source:'20.00.00', msgNo:0x4248, value:38.5, prevValue:38.5,
       samples:840, changes:0, sinceChangeMs:600000,
       lastChangedMsAbs: now-600000, wellKnown:false },
     { source:'20.00.00', msgNo:0x42AB, value: changedRecently ? 2.0 : 0.0, prevValue: changedRecently ? 0.0 : 0.0,
       samples:32, changes: changedRecently ? 1 : 0,
       sinceChangeMs: changedRecently ? 800 : 600000,
       lastChangedMsAbs: now - (changedRecently ? 800 : 600000), wellKnown:false },
     // Demo F3/F4 row — the wired remote broadcasting room temperature
     // on its own bus. The real device's F3/F4 sniffer feeds these the
     // same way; the bus tag drives the new filter dropdown.
     { bus:'f3', source:'50.00.20', msgNo:0x4203, value:jitter(20.8,0.05), prevValue:20.7,
       samples:412+tick()*3, changes:38, sinceChangeMs:14500,
       lastChangedMsAbs: now-14500, wellKnown:false },
    ].map(e => ({ bus: e.bus || 'f1', ...e })),
   };
  },
 };

 const ok = (data) => ({
  ok: true, status: 200,
  json: () => Promise.resolve(data),
  text: () => Promise.resolve(JSON.stringify(data)),
 });

 const realFetch = window.fetch ? window.fetch.bind(window) : null;
 window.fetch = (url, opts) => {
  try {
   const u = typeof url === 'string' ? url : (url && url.url) || '';
   const path = u.split('?')[0];
   if (opts && opts.method && opts.method.toUpperCase() === 'POST') {
    if (path === '/api/wizard/mqtt-test') return Promise.resolve(ok({ ok: true }));
    if (path.startsWith('/api/')) return Promise.resolve(ok({ ok: true, saved: 1 }));
   }
   const gen = fake[path];
   if (gen) return Promise.resolve(ok(gen()));
   if (realFetch) return realFetch(url, opts);
   return Promise.reject(new Error('fetch unavailable'));
  } catch (e) {
   console.error('[demo] fetch shim error:', e);
   return Promise.reject(e);
  }
 };

 // Preserve ?demo=1 across in-app navigation. Some browsers (notably
 // Safari) block overriding Location.prototype.href — that's fine, the
 // demo just won't propagate through nav, everything else still works.
 try {
  const realDescriptor = Object.getOwnPropertyDescriptor(Location.prototype, 'href');
  if (realDescriptor && realDescriptor.set && realDescriptor.configurable) {
   Object.defineProperty(Location.prototype, 'href', {
    configurable: true,
    get: realDescriptor.get,
    set: function(v) {
     try {
      const u = new URL(v, location.origin);
      if (!u.searchParams.has('demo')) u.searchParams.set('demo','1');
      realDescriptor.set.call(this, u.toString());
     } catch (e) { realDescriptor.set.call(this, v); }
    },
   });
  }
 } catch (e) {
  console.warn('[demo] location.href override unavailable —', e.message);
 }

 // Banner so the user knows it's not real. Sticky at the top — the app
 // bar (also sticky) is pushed down by the banner's height so the two
 // don't overlap.
 // Suppressed when the URL carries `?nochrome=1` (e.g. when generating
 // marketing screenshots via scripts/screenshots.sh — we want clean
 // shots that look like the real device, not the docs-demo).
 if (P.get('nochrome')) return;
 const inject = () => {
  if (document.getElementById('demo-banner')) return;
  const b = document.createElement('div');
  b.id = 'demo-banner';
  b.style.cssText = 'background:rgba(34,211,238,.14);color:#22d3ee;text-align:center;'
   + 'padding:.18rem .75rem;font:500 .68rem/1.25 Geist,system-ui,sans-serif;'
   + 'letter-spacing:.02em;border-bottom:1px solid rgba(34,211,238,.3);'
   + 'position:sticky;top:0;z-index:60;backdrop-filter:saturate(140%) blur(4px)';
  const exit = location.pathname || '/';
  b.innerHTML = '<svg class="ico" style="margin-right:.4rem;vertical-align:-.18em"><use href="/icons.svg#sparkles"/></svg>Demo mode — synthetic data, nothing live behind it. '
   + '<a href="' + exit + '" style="color:#22d3ee;text-decoration:underline;text-underline-offset:3px">Exit</a>';
  document.body.insertBefore(b, document.body.firstChild);
  // Push the app bar down so it sticks below the demo banner.
  const bar = document.querySelector('.app-bar');
  if (bar) bar.style.top = b.offsetHeight + 'px';
 };
 if (document.body) inject();
 else document.addEventListener('DOMContentLoaded', inject);
})();
)JS";
