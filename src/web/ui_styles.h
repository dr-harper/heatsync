#ifndef UI_STYLES_H
#define UI_STYLES_H

#include <Arduino.h>
#include "src/build/version.h"    // FW_VERSION for /style.css?v= cache-buster

// Shared design system. CSS lives in `ui_styles.cpp` (UI_BASE_CSS), served
// once by each web server as `/style.css`. Pages link to it from the
// HEAD macro below — no inline <style> blocks.
//
// Tone: modern, slick 2020s. Geist sans/mono, dark warm-neutral palette,
// single warm coral accent (#f97e5c), rounded soft cards, friendly copy.
// Designed to feel at home on a homeowner's phone, not just an installer's
// laptop.

extern const char UI_BASE_CSS[] PROGMEM;
extern const size_t UI_BASE_CSS_LEN;

// Lucide SVG sprite served at /icons.svg. Pages reference symbols by id
// via `<svg class='ico'><use href='/icons.svg#name'/></svg>`. See
// ui_styles.cpp for the full symbol list (power, flame, droplet,
// droplets, calendar, package, settings, sparkles, lock, x, check,
// alert, thermometer, clipboard, arrow-right).
extern const char ICON_SPRITE_SVG[] PROGMEM;
extern const size_t ICON_SPRITE_SVG_LEN;

// Helper: emits one icon-reference SVG. Use in C++ raw strings so all
// markup stays consistent. `name` should be a string literal (a symbol id).
#define ICON(name) "<svg class='ico'><use href='/icons.svg#" name "'/></svg>"

// Demo-mode shim. Served as /demo.js, included by every page. Self-aborts
// unless `?demo=1` is in the URL — then it stubs out fetch() with synthetic
// data so the UI renders without a live heat pump.
extern const char UI_DEMO_JS[] PROGMEM;

// Shared front-end helpers. Served as /heatsync.js, included by every
// page via UI_HEAD. Hoists the SmartThings-style ±-and-range-slider
// widget + its event handlers out of the 3 detail pages where they
// were copy-pasted. Each page's inline script still owns its
// page-specific writeTargetWithHold + hold globals.
extern const char UI_HELPERS_JS[] PROGMEM;

// Geist for UI, Fraunces (variable serif) reserved for big numeric moments
// — currently the hero target temperature and the today-panel headline.
// Adds ~25 KB of font binary fetched client-side; zero ESP flash cost.
//
// Async-loaded via the preload+media=print trick so the browser fetches
// the stylesheet WITHOUT render-blocking; when it lands, the onload
// swaps media back to "all" and the fonts paint. Combined with
// display=swap (already set on the query string), the user sees an
// immediate system-font paint and the Geist/Fraunces glyphs replace
// as they arrive. Meaningfully shortens time-to-first-paint on the
// captive portal + login + wizard where onboarding needs to feel fast.
#define UI_FONT_LINKS \
    "<link rel='preconnect' href='https://fonts.googleapis.com'>" \
    "<link rel='preconnect' href='https://fonts.gstatic.com' crossorigin>" \
    "<link rel='preload' as='style' " \
    "href='https://fonts.googleapis.com/css2?family=Fraunces:opsz,wght@9..144,400;9..144,500;9..144,600&family=Geist+Mono:wght@400;500&family=Geist:wght@300;400;500;600&display=swap' " \
    "onload=\"this.rel='stylesheet'\">" \
    "<noscript><link rel='stylesheet' " \
    "href='https://fonts.googleapis.com/css2?family=Fraunces:opsz,wght@9..144,400;9..144,500;9..144,600&family=Geist+Mono:wght@400;500&family=Geist:wght@300;400;500;600&display=swap'></noscript>"

// Refresh-clobber guard. Returns true when the user is touching any
// input — a slider mid-drag, a focused number/text/select/textarea,
// or anything they've toggled within the last 8 s (an unfocused
// checkbox/radio whose click hasn't been saved yet).
//
// The `__lastFormEdit` timestamp is essential: clicking a checkbox
// via its label does NOT durably transfer focus to the input, so by
// the time the 2-s refresh tick fires document.activeElement is no
// longer the input. Without the timestamp window, refresh() would
// re-render the schedule card and silently revert the user's tick
// before they could click Save. (Reproduced 2026-05-29.)
//
// Generalises the original `legionellaEditing` / `curveEditing` flags
// to cover every override input on the dashboard + detail pages.
#define UI_EDIT_GUARD \
    "<script>" \
    "let __sliderActive=false;" \
    "let __lastFormEdit=0;" \
    "document.addEventListener('pointerdown',e=>{if(e.target.closest('input[type=range]'))__sliderActive=true;},true);" \
    "const __sUp=()=>{__sliderActive=false;};" \
    "document.addEventListener('pointerup',__sUp,true);" \
    "document.addEventListener('pointercancel',__sUp,true);" \
    "document.addEventListener('change',e=>{" \
    "const t=e.target;if(!t||!t.matches)return;" \
    "if(t.matches('input[type=checkbox],input[type=radio],input[type=number],input[type=text],select,textarea'))" \
    "__lastFormEdit=Date.now();" \
    "},true);" \
    "function isUserEditing(){" \
    "if(__sliderActive)return true;" \
    "if(Date.now()-__lastFormEdit<8000)return true;" \
    "const a=document.activeElement;if(!a)return false;" \
    "const g=a.tagName;" \
    "if(g==='INPUT'||g==='SELECT'||g==='TEXTAREA'){" \
    "if(a.type==='button'||a.type==='submit'||a.type==='reset')return false;" \
    "return true;}" \
    "return false;" \
    "}" \
    "</script>"

// Toast helper. Replaces alert() across the UI so error/info/success
// states feel built rather than thrown at the user. Auto-dismiss
// (4 s default, 6 s for errors) plus tap-to-dismiss. The host element
// is created on first call; toasts stack bottom-up. CSS lives in
// UI_BASE_CSS (see #hs-toasts / .hs-toast).
//
// Usage from inline scripts: toast('Saved'); toast('Boost failed',
// {type:'error'}); toast('Off-peak active', {type:'info'}).
#define UI_TOAST \
    "<script>" \
    "window.toast=function(msg,opts){" \
    "opts=opts||{};" \
    "var type=opts.type||'info';" \
    "var dur=opts.duration!=null?opts.duration:(type==='error'?6000:4000);" \
    "var host=document.getElementById('hs-toasts');" \
    /* Container-level live region so mutation-observer-based screen */ \
    /* readers pick up new toasts as they're inserted. aria-atomic=false */ \
    /* means each new toast announces on its own rather than re-reading */ \
    /* the entire container. Individual toasts still carry their own */ \
    /* role='alert' | role='status' for immediate announcement. */ \
    "if(!host){host=document.createElement('div');host.id='hs-toasts';" \
    "host.setAttribute('aria-live','polite');host.setAttribute('aria-atomic','false');" \
    "document.body.appendChild(host);}" \
    "var t=document.createElement('div');" \
    "t.className='hs-toast '+type;" \
    "t.setAttribute('role',type==='error'?'alert':'status');" \
    /* If an undo action is provided, render msg text + an inline */ \
    /* Undo button. Clicking the button fires opts.undo.onClick */ \
    /* and dismisses the toast; hovering the toast pauses the */ \
    /* auto-dismiss timer so the user has time to act. */ \
    "if(opts.undo&&opts.undo.onClick){" \
    "var msgSpan=document.createElement('span');msgSpan.textContent=msg;msgSpan.style.flex='1';" \
    "var undoBtn=document.createElement('button');undoBtn.type='button';" \
    "undoBtn.textContent=opts.undo.label||'Undo';" \
    "undoBtn.style.cssText='background:none;border:none;color:var(--accent);font-weight:600;cursor:pointer;padding:0 .3rem;font-size:inherit';" \
    "t.style.display='flex';t.style.alignItems='center';t.style.gap='.6rem';" \
    "t.appendChild(msgSpan);t.appendChild(undoBtn);" \
    "undoBtn.addEventListener('click',function(ev){ev.stopPropagation();opts.undo.onClick();go();});" \
    "}else{t.textContent=msg;}" \
    "host.appendChild(t);" \
    "var timer;" \
    "var go=function(){if(t.classList.contains('leaving'))return;" \
    "if(timer){clearTimeout(timer);timer=null;}" \
    "t.classList.add('leaving');setTimeout(function(){t.remove();},250);};" \
    "var arm=function(){timer=setTimeout(go,dur);};" \
    "t.addEventListener('click',go);" \
    /* Pause auto-dismiss while the user is hovering (mouse) or */ \
    /* touching (touch) — meaningful for undo toasts where the */ \
    /* user might be reading before deciding. */ \
    "t.addEventListener('mouseenter',function(){if(timer){clearTimeout(timer);timer=null;}});" \
    "t.addEventListener('mouseleave',arm);" \
    "arm();" \
    "return go;" \
    "};" \
    "</script>"

// Interactive-line-chart wiring. Document-level delegation, so any
// <svg class='chart' data-chart-points='[[x,"label"],...]'> on the
// page becomes tap-and-drag interactive — finds the nearest point
// to the cursor's x, highlights its dot, drops a vertical guide,
// and shows a tooltip pill (styled in UI_BASE_CSS) above the chart.
// Replaces the old <rect><title> hover hitboxes that never fired on
// touch devices. Idempotent: no per-chart wiring needed beyond the
// data attribute.
#define UI_CHART_INTERACT \
    "<script>" \
    "(function(){" \
    "var tip;" \
    "function getTip(){" \
    "if(!tip){tip=document.createElement('div');tip.id='hs-chart-tip';document.body.appendChild(tip);}" \
    "return tip;" \
    "}" \
    "function hide(){" \
    "document.querySelectorAll('svg.chart.active').forEach(function(s){" \
    "s.classList.remove('active');" \
    "s.querySelectorAll('.chart-dot.active').forEach(function(d){d.classList.remove('active');});" \
    "});" \
    "if(tip)tip.classList.remove('visible');" \
    "}" \
    "function show(svg,clientX){" \
    "var pts;try{pts=JSON.parse(svg.dataset.chartPoints||'[]');}catch(e){return;}" \
    "if(!pts.length)return;" \
    "var rect=svg.getBoundingClientRect();" \
    "var vb=svg.viewBox.baseVal;" \
    "var svgX=((clientX-rect.left)/rect.width)*vb.width;" \
    "var best=0,bestD=Infinity;" \
    "for(var i=0;i<pts.length;i++){var d=Math.abs(pts[i][0]-svgX);if(d<bestD){bestD=d;best=i;}}" \
    "var px=pts[best][0],label=pts[best][1];" \
    "svg.classList.add('active');" \
    "svg.querySelectorAll('.chart-dot').forEach(function(d,i){d.classList.toggle('active',i===best);});" \
    "var g=svg.querySelector('.chart-guide');" \
    "if(g){g.setAttribute('x1',px);g.setAttribute('x2',px);}" \
    "var screenX=rect.left+(px/vb.width)*rect.width;" \
    "var t=getTip();" \
    "t.textContent=label;" \
    "t.style.left='-9999px';t.style.top='0';t.classList.add('visible');" \
    "var tipW=t.offsetWidth||120;" \
    "var clampedX=Math.max(tipW/2+8,Math.min(window.innerWidth-tipW/2-8,screenX));" \
    "t.style.left=clampedX+'px';" \
    "t.style.top=rect.top+'px';" \
    "}" \
    "function onMove(ev){" \
    "var svg=ev.target.closest&&ev.target.closest('svg.chart');" \
    "if(svg)show(svg,ev.clientX);" \
    "}" \
    "function onDown(ev){" \
    "var svg=ev.target.closest&&ev.target.closest('svg.chart');" \
    "if(svg)show(svg,ev.clientX);else hide();" \
    "}" \
    "function onOut(ev){" \
    "if(ev.pointerType==='touch')return;" \
    "var svg=ev.target.closest&&ev.target.closest('svg.chart');" \
    "if(!svg)return;" \
    "var rel=ev.relatedTarget;" \
    "if(!rel||!rel.closest||!rel.closest('svg.chart'))hide();" \
    "}" \
    "document.addEventListener('pointerdown',onDown,true);" \
    "document.addEventListener('pointermove',onMove);" \
    "document.addEventListener('pointerout',onOut,true);" \
    "window.addEventListener('scroll',hide,{passive:true});" \
    "})();" \
    "</script>"

// Idle-time prefetch of the primary nav destinations. Each prefetched
// page is cached briefly by the browser (firmware sets Cache-Control:
// max-age=30 on HTML), so the next nav lands instantly. Skipped on
// the docs /demo/ since those pages live under a different prefix and
// the demo is one-page-at-a-time anyway.
//
// 2026-06-16: previously fired via requestIdleCallback, but Puppeteer
// timing showed those three HTML fetches landing during the critical
// render path (735-768 ms each, competing with /dashboard.js and
// /api/live for ESP32 server CPU). Two fixes here:
//   1. Trigger on `load` (everything painted) + 1.5 s grace, NOT on
//      requestIdleCallback which Chromium fires too eagerly on small
//      device-served pages
//   2. Stagger the prefetches with 600 ms gaps so the server only
//      handles one extra HTML render at a time, never all 5 at once
// Net effect: critical paint runs unobstructed; nav-target prefetches
// trickle in over the next ~3 seconds while the user is reading the
// dashboard.
#define UI_PREFETCH \
    "<script>" \
    "(function(){" \
    "if(/\\/demo\\//.test(location.pathname))return;" \
    "function add(u){var l=document.createElement('link');l.rel='prefetch';l.href=u;l.as='document';document.head.appendChild(l);}" \
    "function run(){var urls=['/heating','/hot-water','/insights','/diagnostics','/config'];urls.forEach(function(u,i){setTimeout(function(){add(u);},i*600);});}" \
    "if(document.readyState==='complete'){setTimeout(run,1500);}else{window.addEventListener('load',function(){setTimeout(run,1500);},{once:true});}" \
    "})();" \
    "</script>"

// Connection-loss banner. Wraps window.fetch so every /api/* call
// updates a 'lastOk' timestamp; a 1 Hz tick checks the age and
// reveals a slim red banner below the app bar when stale > 10 s.
// Hides automatically on the next successful tick. Replaces the
// silent-failure behaviour where the dashboard would just freeze
// when the device became unreachable (WiFi blip, OTA reboot).
#define UI_CONNECTION \
    "<script>" \
    "(function(){" \
    /* lastOk: ts of most recent successful /api/* response. */ \
    /* lastFailedAt: ts of most recent failed attempt (transport */ \
    /* or non-2xx). Banner shows only when lastFailedAt > lastOk — */ \
    /* i.e. the LAST attempt failed. v0.8.13's logic showed the */ \
    /* banner after 10 s of no /api/* calls, which falsely fired on */ \
    /* pages like /config/general that don't poll. */ \
    "var lastOk=0,lastFailedAt=0;" \
    "function fmtAge(ms){" \
    "if(ms<60000)return Math.round(ms/1000)+' s ago';" \
    "if(ms<3600000)return Math.round(ms/60000)+' min ago';" \
    "return Math.round(ms/3600000)+' h ago';" \
    "}" \
    "function ensureBanner(){" \
    "var b=document.getElementById('hs-conn-banner');" \
    "if(b)return b;" \
    "b=document.createElement('div');" \
    "b.id='hs-conn-banner';" \
    "b.setAttribute('role','status');" \
    "b.setAttribute('aria-live','polite');" \
    "b.innerHTML='<span class=\"dot\"></span><span class=\"msg\">Reconnecting…</span>';" \
    "var app=document.querySelector('.app');" \
    "var bar=app&&app.querySelector('.app-bar');" \
    "if(bar&&bar.parentNode)bar.parentNode.insertBefore(b,bar.nextSibling);" \
    "else document.body.insertBefore(b,document.body.firstChild);" \
    "return b;" \
    "}" \
    /* Escalation: after 60 s of continuous failure the banner text */ \
    /* changes from 'Reconnecting…' to 'Device offline for N min' and */ \
    /* switches to .warn colours (amber → red) so the user notices. */ \
    /* Distinguishes 'You're offline' (browser navigator.onLine=false */ \
    /* i.e. the phone lost signal / airplane mode) from 'Device */ \
    /* offline' (fetches to the device fail — the phone is still */ \
    /* connected, just not to us). */ \
    "function tick(){" \
    "var b=document.getElementById('hs-conn-banner');" \
    "if(lastFailedAt&&lastFailedAt>lastOk){" \
    "var bb=ensureBanner();" \
    "var offlineSince=lastOk?(Date.now()-lastOk):0;" \
    "var browserOffline=!navigator.onLine;" \
    "var msg;" \
    "if(browserOffline){msg='You\\'re offline — check WiFi / mobile data';}" \
    "else if(offlineSince>=60000){msg='Device offline — last update '+fmtAge(offlineSince);}" \
    "else{msg=lastOk?('Reconnecting… last update '+fmtAge(offlineSince)):'Reconnecting…';}" \
    "bb.querySelector('.msg').textContent=msg;" \
    "bb.classList.add('visible');" \
    "bb.classList.toggle('warn',browserOffline||offlineSince>=60000);" \
    "}else if(b){b.classList.remove('visible');b.classList.remove('warn');}" \
    "}" \
    "setInterval(tick,1000);" \
    "var orig=window.fetch;" \
    "window.fetch=function(input,init){" \
    "var url=typeof input==='string'?input:((input&&input.url)||'');" \
    "var isApi=url.indexOf('/api/')===0;" \
    "return orig.call(this,input,init).then(function(r){" \
    "if(isApi){" \
    "if(r.ok){lastOk=Date.now();var b=document.getElementById('hs-conn-banner');if(b)b.classList.remove('visible');}" \
    "else{lastFailedAt=Date.now();}" \
    "}" \
    "return r;" \
    "}).catch(function(e){if(isApi)lastFailedAt=Date.now();throw e;});" \
    "};" \
    "})();" \
    "</script>"

#define UI_HEAD(title) \
    "<!doctype html><html lang='en'><meta charset='utf-8'>" \
    "<meta name='viewport' content='width=device-width,initial-scale=1'>" \
    "<title>" title "</title>" \
    "<link rel='icon' type='image/svg+xml' href='/favicon.svg'>" \
    UI_FONT_LINKS \
    "<link rel='stylesheet' href='/style.css?v=" FW_VERSION "'>" \
    "<script src='/demo.js'></script>" \
    "<script src='/heatsync.js'></script>" \
    UI_EDIT_GUARD \
    UI_TOAST \
    UI_CHART_INTERACT \
    UI_PREFETCH \
    UI_CONNECTION

// Inline brand mark — mirrors site/src/assets/heatsync-mark.svg. Slate
// rounded square (rendered by .brand-mark CSS) with two cyan sync
// waves + a centred dot. Used on every page so docs and device share
// a single visual identity.
#define UI_BRAND_MARK \
    "<span class='brand-mark'>" \
      "<svg viewBox='0 0 64 64' aria-hidden='true'>" \
        "<path d='M12 24 Q22 14 32 24 T52 24' stroke='#22d3ee' stroke-width='4' fill='none' stroke-linecap='round'/>" \
        "<path d='M12 44 Q22 34 32 44 T52 44' stroke='#22d3ee' stroke-width='4' fill='none' stroke-linecap='round' opacity='.55'/>" \
        "<circle cx='32' cy='34' r='3.5' fill='#22d3ee'/>" \
      "</svg>" \
    "</span>"

// Masthead with right-aligned mono sub-label (e.g. AP IP).
#define UI_BRAND_META(sub) \
    "<div class='brand'>" UI_BRAND_MARK "<span class='name'>HeatSync</span>" \
    "<span class='sub'>" sub "</span></div>"

// Standard authenticated masthead — sticky two-row app bar.
// Row 1: brand-mark + subtitle (unit identity, filled by JS from
//   productCapaKw) on the left; outdoor-temp chip + overflow ⋯ on the right.
// Row 2: primary tabs (Dashboard / Diagnostics / Config) with a coral
//   underline marking the active page.
// (Wizard, login and captive portal still use UI_BRAND_META — simpler
//  single-row masthead, no tabs.)
#define UI_BRAND_NAV \
    /* Skip-to-content link — first focusable element on every page. */ \
    /* Visually hidden until it receives focus, then reveals as a */ \
    /* pinned button top-left. Target is the <main> emitted at the end */ \
    /* of this macro. Keyboard/AT users Tab once and jump straight past */ \
    /* the 10-15 nav links; sighted users never see it. */ \
    "<a class='skip-link' href='#main-content'>Skip to content</a>" \
    "<header class='app-bar'>" \
      "<div class='app-bar-row'>" \
        "<a class='app-brand' href='/'>" \
          UI_BRAND_MARK \
          "<span class='brand-text'>" \
            "<span class='brand-name'>HeatSync</span>" \
            "<span class='brand-sub' id='brandSub' hidden></span>" \
          "</span>" \
        "</a>" \
        "<div class='app-bar-actions'>" \
          "<span class='app-outside' id='appOutside' hidden>" \
            ICON("thermometer") \
            "<span class='val'>—</span>" \
          "</span>" \
        "</div>" \
      "</div>" \
      "<nav class='app-bar-tabs' aria-label='Sections'>" \
        "<a href='/' data-nav='/'>Home</a>" \
        "<a href='/insights' data-nav='/insights'>Insights</a>" \
        "<a href='/diagnostics' data-nav='/diagnostics'>Engineer</a>" \
        "<a href='/config' data-nav='/config'>Settings</a>" \
      "</nav>" \
    "</header>" \
    /* Skip-link target + document landmark. HTML5 parser will */ \
    /* auto-close <main> at </body> since pages don't emit </main> */ \
    /* themselves; keeps the change zero-touch for every route file. */ \
    "<main id='main-content' tabindex='-1'>" \
    "<nav class='bottom-nav' aria-label='Primary'>" \
      "<a href='/' data-nav='/'>" ICON("home") "<span>Home</span></a>" \
      "<a href='/insights' data-nav='/insights'>" ICON("sparkles") "<span>Insights</span></a>" \
      "<a href='/diagnostics' data-nav='/diagnostics'>" ICON("server") "<span>Engineer</span></a>" \
      "<a href='/config' data-nav='/config'>" ICON("settings") "<span>Settings</span></a>" \
    "</nav>"

// Engineer-view sub-tabs — emitted at the top of /diagnostics + /sniffer
// (and /faults + /insights, which are also under the engineer tab).
// The demo.js nav highlighter (matches data-nav against location.pathname)
// automatically marks the active one. "Reference" used to live on-device
// at /fsv; the page was removed in v0.8.11 to free flash for BLE — the
// canonical FSV table now lives on the docs site, where it can be
// updated independently of firmware releases.
#define UI_SUBTABS \
    "<nav class='subtabs' aria-label='Engineer views'>" \
      "<a href='/diagnostics' data-nav='/diagnostics'>Live</a>" \
      "<a href='/sniffer'     data-nav='/sniffer'>Bus</a>" \
      "<a href='/trends'      data-nav='/trends'>Trends</a>" \
      "<a href='/faults'      data-nav='/faults'>Faults</a>" \
      "<a href='/insights'    data-nav='/insights'>Insights</a>" \
      "<a href='https://heatsync.dev/reference/fsv/' target='_blank' rel='noopener' style='opacity:.7'>Reference ↗</a>" \
    "</nav>"

#endif // UI_STYLES_H
