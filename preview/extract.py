#!/usr/bin/env python3
"""
Extract HeatSync's HTML/CSS/JS PROGMEM blobs from the C++ source so the UI
can be previewed locally in a browser without flashing.

Output: preview/dist/{index,login,wizard,config,ble,update,portal}.html
        preview/dist/{style.css,demo.js,heatsync.js,icons.svg}

Re-runnable; safe to invoke from build.sh.
"""

import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
DIST = Path(__file__).resolve().parent / "dist"

# ─── Sources we read ──────────────────────────────────────────────────────
# Paths updated after the src/ subdirectory reorg.
WEB     = (ROOT / "src" / "web" / "web_server.cpp").read_text()
# Route-group files (Phase C.1) — concatenated into WEB so extract_const
# can still find the const by name without per-row routing. Add a line
# here when a new route file lands in src/web/routes/.
WEB    += (ROOT / "src" / "web" / "routes" / "hot_water.cpp").read_text()
WEB    += (ROOT / "src" / "web" / "routes" / "heating.cpp").read_text()
WEB    += (ROOT / "src" / "web" / "routes" / "dashboard.cpp").read_text()
WEB    += (ROOT / "src" / "web" / "routes" / "schedule.cpp").read_text()
WEB    += (ROOT / "src" / "web" / "routes" / "diagnostics.cpp").read_text()
WEB    += (ROOT / "src" / "web" / "routes" / "system.cpp").read_text()
WEB    += (ROOT / "src" / "web" / "routes" / "wizard.cpp").read_text()
WEB    += (ROOT / "src" / "web" / "routes" / "config_landing.cpp").read_text()
WEB    += (ROOT / "src" / "web" / "routes" / "config_device.cpp").read_text()
WEB    += (ROOT / "src" / "web" / "routes" / "config_energy.cpp").read_text()
WEB    += (ROOT / "src" / "web" / "routes" / "config_home_assistant.cpp").read_text()
WEB    += (ROOT / "src" / "web" / "routes" / "config_data_sources.cpp").read_text()
WEB    += (ROOT / "src" / "web" / "routes" / "config_api.cpp").read_text()
WEB    += (ROOT / "src" / "web" / "routes" / "system_check.cpp").read_text()
WEB    += (ROOT / "src" / "web" / "routes" / "sniffer.cpp").read_text()
WEB    += (ROOT / "src" / "web" / "routes" / "ble.cpp").read_text()
WEB    += (ROOT / "src" / "web" / "routes" / "update.cpp").read_text()
WEB    += (ROOT / "src" / "web" / "routes" / "faults.cpp").read_text()
WEB    += (ROOT / "src" / "web" / "routes" / "insights.cpp").read_text()
WEB    += (ROOT / "src" / "web" / "routes" / "trends.cpp").read_text()
PORTAL  = (ROOT / "src" / "net" / "captive_portal.cpp").read_text()
STYLES  = (ROOT / "src" / "web" / "ui_styles.cpp").read_text()
DEMO    = (ROOT / "src" / "web" / "ui_demo.cpp").read_text()


# ─── Helpers ──────────────────────────────────────────────────────────────

def extract_const(src: str, name: str) -> str:
    """Return the concatenated value of `[static] const char NAME[] PROGMEM = ... ;`.

    Walks character-by-character from `=` to the matching top-level `;`,
    skipping over raw strings (whose content may contain `;`) and plain
    `"…"` literals.
    """
    m = re.search(
        rf'(?:static\s+)?const\s+char\s+{re.escape(name)}\s*\[\]\s+PROGMEM\s*=',
        src,
    )
    if not m:
        raise KeyError(f"Couldn't find {name} in source")
    i = m.end()
    n = len(src)
    while i < n:
        c = src[i]
        # Skip raw string R"DELIM(...)DELIM"
        if c == 'R' and i + 1 < n and src[i + 1] == '"':
            j = src.index('(', i)
            delim = src[i + 2:j]
            end = src.index(f'){delim}"', j)
            i = end + len(delim) + 2
            continue
        # Skip plain "..." string
        if c == '"':
            i += 1
            while i < n and src[i] != '"':
                if src[i] == '\\' and i + 1 < n:
                    i += 2
                else:
                    i += 1
            i += 1
            continue
        if c == ';':
            return parse_concat(src[m.end():i])
        i += 1
    raise ValueError(f"Unterminated {name}")


def parse_concat(rhs: str) -> str:
    """Walk the RHS expression collecting string fragments, expanding macros."""
    out = []
    i = 0
    n = len(rhs)
    while i < n:
        c = rhs[i]
        if c.isspace():
            i += 1
            continue
        # R"DELIM( ... )DELIM"
        if c == 'R' and i + 1 < n and rhs[i + 1] == '"':
            j = rhs.index('(', i)
            delim = rhs[i + 2:j]
            end = rhs.index(f'){delim}"', j)
            out.append(rhs[j + 1:end])
            i = end + len(delim) + 2
            continue
        # Plain "..." literal — accumulate, honouring backslash escapes
        if c == '"':
            i += 1
            buf = []
            while i < n and rhs[i] != '"':
                if rhs[i] == '\\' and i + 1 < n:
                    nxt = rhs[i + 1]
                    buf.append({'n': '\n', 't': '\t', 'r': '\r', '"': '"',
                                '\\': '\\', "'": "'"}.get(nxt, nxt))
                    i += 2
                else:
                    buf.append(rhs[i])
                    i += 1
            i += 1  # skip closing "
            out.append(''.join(buf))
            continue
        # Macro call — UI_HEAD("…"), UI_BRAND_META("…"), UI_BRAND_NAV("…"),
        # UI_FONT_LINKS (no args).
        if c.isalpha() or c == '_':
            j = i
            while j < n and (rhs[j].isalnum() or rhs[j] == '_'):
                j += 1
            macro = rhs[i:j]
            if j < n and rhs[j] == '(':
                # Capture the argument(s) — single arg of "..." form is enough
                depth = 1
                k = j + 1
                while k < n and depth:
                    if rhs[k] == '(':
                        depth += 1
                    elif rhs[k] == ')':
                        depth -= 1
                    k += 1
                arg_src = rhs[j + 1:k - 1].strip()
                if arg_src.startswith('"') and arg_src.endswith('"'):
                    arg = arg_src[1:-1]
                else:
                    arg = arg_src
                out.append(expand_macro(macro, arg))
                i = k
            else:
                out.append(expand_macro(macro, None))
                i = j
            continue
        # Anything else (commas, etc.) — skip
        i += 1
    return ''.join(out)


BRAND_MARK = (
    "<span class='brand-mark'>"
      "<svg viewBox='0 0 64 64' aria-hidden='true'>"
        "<path d='M12 24 Q22 14 32 24 T52 24' stroke='#22d3ee' stroke-width='4' fill='none' stroke-linecap='round'/>"
        "<path d='M12 44 Q22 34 32 44 T52 44' stroke='#22d3ee' stroke-width='4' fill='none' stroke-linecap='round' opacity='.55'/>"
        "<circle cx='32' cy='34' r='3.5' fill='#22d3ee'/>"
      "</svg>"
    "</span>"
)


def expand_macro(name: str, arg) -> str:
    """Tiny preprocessor for the four macros we actually use."""
    if name == 'UI_HEAD':
        title = arg or "HeatSync"
        return (
            "<!doctype html><html lang='en'><meta charset='utf-8'>"
            "<meta name='viewport' content='width=device-width,initial-scale=1'>"
            f"<title>{title}</title>"
            "<link rel='preconnect' href='https://fonts.googleapis.com'>"
            "<link rel='preconnect' href='https://fonts.gstatic.com' crossorigin>"
            "<link href='https://fonts.googleapis.com/css2?family=Fraunces:"
            "opsz,wght@9..144,400;9..144,500;9..144,600"
            "&family=Geist+Mono:wght@400;500&family=Geist:wght@300;400;500;600"
            "&display=swap' rel='stylesheet'>"
            "<link rel='stylesheet' href='/style.css'>"
            "<script src='/demo.js'></script>"
            "<script src='/heatsync.js'></script>"
            # Mirrors UI_EDIT_GUARD in ui_styles.h — every polling refresh()
            # bails on isUserEditing() so a slider mid-drag or recently-
            # toggled checkbox/radio/input isn't clobbered by the live tick.
            # __lastFormEdit covers the case where focus doesn't durably
            # transfer to a checkbox (clicking a label doesn't focus the
            # input) — see ui_styles.h for the full comment.
            "<script>"
            "let __sliderActive=false;"
            "let __lastFormEdit=0;"
            "document.addEventListener('pointerdown',e=>{if(e.target.closest('input[type=range]'))__sliderActive=true;},true);"
            "const __sUp=()=>{__sliderActive=false;};"
            "document.addEventListener('pointerup',__sUp,true);"
            "document.addEventListener('pointercancel',__sUp,true);"
            "document.addEventListener('change',e=>{"
            "const t=e.target;if(!t||!t.matches)return;"
            "if(t.matches('input[type=checkbox],input[type=radio],input[type=number],input[type=text],select,textarea'))"
            "__lastFormEdit=Date.now();"
            "},true);"
            "function isUserEditing(){"
            "if(__sliderActive)return true;"
            "if(Date.now()-__lastFormEdit<8000)return true;"
            "const a=document.activeElement;if(!a)return false;"
            "const g=a.tagName;"
            "if(g==='INPUT'||g==='SELECT'||g==='TEXTAREA'){"
            "if(a.type==='button'||a.type==='submit'||a.type==='reset')return false;"
            "return true;}"
            "return false;"
            "}"
            "</script>"
            # Mirrors UI_TOAST in ui_styles.h — toast() is used across
            # the device UI in place of alert(). Demo runs the same JS
            # so it needs the same helper to avoid ReferenceErrors.
            "<script>"
            "window.toast=function(msg,opts){"
            "opts=opts||{};"
            "var type=opts.type||'info';"
            "var dur=opts.duration!=null?opts.duration:(type==='error'?6000:4000);"
            "var host=document.getElementById('hs-toasts');"
            "if(!host){host=document.createElement('div');host.id='hs-toasts';document.body.appendChild(host);}"
            "var t=document.createElement('div');"
            "t.className='hs-toast '+type;"
            "t.setAttribute('role',type==='error'?'alert':'status');"
            "t.textContent=msg;"
            "host.appendChild(t);"
            "var go=function(){if(t.classList.contains('leaving'))return;"
            "t.classList.add('leaving');setTimeout(function(){t.remove();},250);};"
            "t.addEventListener('click',go);"
            "setTimeout(go,dur);"
            "return go;"
            "};"
            "</script>"
            # Mirrors UI_CHART_INTERACT in ui_styles.h — makes the
            # weather + carbon panels tap-and-drag interactive in the
            # docs demo so visitors get the same experience the device
            # serves. Demo charts use the same data-chart-points attr.
            "<script>"
            "(function(){"
            "var tip;"
            "function getTip(){"
            "if(!tip){tip=document.createElement('div');tip.id='hs-chart-tip';document.body.appendChild(tip);}"
            "return tip;"
            "}"
            "function hide(){"
            "document.querySelectorAll('svg.chart.active').forEach(function(s){"
            "s.classList.remove('active');"
            "s.querySelectorAll('.chart-dot.active').forEach(function(d){d.classList.remove('active');});"
            "});"
            "if(tip)tip.classList.remove('visible');"
            "}"
            "function show(svg,clientX){"
            "var pts;try{pts=JSON.parse(svg.dataset.chartPoints||'[]');}catch(e){return;}"
            "if(!pts.length)return;"
            "var rect=svg.getBoundingClientRect();"
            "var vb=svg.viewBox.baseVal;"
            "var svgX=((clientX-rect.left)/rect.width)*vb.width;"
            "var best=0,bestD=Infinity;"
            "for(var i=0;i<pts.length;i++){var d=Math.abs(pts[i][0]-svgX);if(d<bestD){bestD=d;best=i;}}"
            "var px=pts[best][0],label=pts[best][1];"
            "svg.classList.add('active');"
            "svg.querySelectorAll('.chart-dot').forEach(function(d,i){d.classList.toggle('active',i===best);});"
            "var g=svg.querySelector('.chart-guide');"
            "if(g){g.setAttribute('x1',px);g.setAttribute('x2',px);}"
            "var screenX=rect.left+(px/vb.width)*rect.width;"
            "var t=getTip();"
            "t.textContent=label;"
            "t.style.left='-9999px';t.style.top='0';t.classList.add('visible');"
            "var tipW=t.offsetWidth||120;"
            "var clampedX=Math.max(tipW/2+8,Math.min(window.innerWidth-tipW/2-8,screenX));"
            "t.style.left=clampedX+'px';"
            "t.style.top=rect.top+'px';"
            "}"
            "function onMove(ev){"
            "var svg=ev.target.closest&&ev.target.closest('svg.chart');"
            "if(svg)show(svg,ev.clientX);"
            "}"
            "function onDown(ev){"
            "var svg=ev.target.closest&&ev.target.closest('svg.chart');"
            "if(svg)show(svg,ev.clientX);else hide();"
            "}"
            "function onOut(ev){"
            "if(ev.pointerType==='touch')return;"
            "var svg=ev.target.closest&&ev.target.closest('svg.chart');"
            "if(!svg)return;"
            "var rel=ev.relatedTarget;"
            "if(!rel||!rel.closest||!rel.closest('svg.chart'))hide();"
            "}"
            "document.addEventListener('pointerdown',onDown,true);"
            "document.addEventListener('pointermove',onMove);"
            "document.addEventListener('pointerout',onOut,true);"
            "window.addEventListener('scroll',hide,{passive:true});"
            "})();"
            "</script>"
            # UI_PREFETCH from ui_styles.h — staggered prefetch of
            # primary nav destinations. Self-skips on /demo/ paths.
            # 2026-06-16: was firing via requestIdleCallback which
            # Chromium fires too eagerly on small device-served pages
            # (Puppeteer caught all 5 fetches landing at startTime=616ms
            # competing with /dashboard.js + /api/live for ESP32 CPU).
            # Now triggers on `load` + 1.5s grace, then staggers each
            # URL by 600ms so the server only handles one extra HTML
            # render at a time.
            # NOTE: keep this body identical to UI_PREFETCH in
            # src/web/ui_styles.h — they're independent copies because
            # the gzip-assets bundler reads from this file, not from
            # the C++ header.
            "<script>"
            "(function(){"
            "if(/\\/demo\\//.test(location.pathname))return;"
            "function add(u){var l=document.createElement('link');l.rel='prefetch';l.href=u;l.as='document';document.head.appendChild(l);}"
            "function run(){var urls=['/heating','/hot-water','/insights','/diagnostics','/config'];urls.forEach(function(u,i){setTimeout(function(){add(u);},i*600);});}"
            "if(document.readyState==='complete'){setTimeout(run,1500);}else{window.addEventListener('load',function(){setTimeout(run,1500);},{once:true});}"
            "})();"
            "</script>"
            # UI_CONNECTION from ui_styles.h — banner appears when
            # no /api/* response has succeeded in >10 s. In demo
            # mode the fake fetch shim always succeeds so the banner
            # never fires; the helper still installs for parity.
            "<script>"
            "(function(){"
            # Banner fires only when the most-recent /api/* attempt
            # actually failed — v0.8.13's "10 s of no calls" trigger
            # false-fired on pages like /config/general that don't poll.
            "var lastOk=0,lastFailedAt=0;"
            "function fmtAge(ms){"
            "if(ms<60000)return Math.round(ms/1000)+' s ago';"
            "if(ms<3600000)return Math.round(ms/60000)+' min ago';"
            "return Math.round(ms/3600000)+' h ago';"
            "}"
            "function ensureBanner(){"
            "var b=document.getElementById('hs-conn-banner');"
            "if(b)return b;"
            "b=document.createElement('div');"
            "b.id='hs-conn-banner';"
            "b.setAttribute('role','status');"
            "b.innerHTML='<span class=\"dot\"></span><span class=\"msg\">Reconnecting…</span>';"
            "var app=document.querySelector('.app');"
            "var bar=app&&app.querySelector('.app-bar');"
            "if(bar&&bar.parentNode)bar.parentNode.insertBefore(b,bar.nextSibling);"
            "else document.body.insertBefore(b,document.body.firstChild);"
            "return b;"
            "}"
            "function tick(){"
            "var b=document.getElementById('hs-conn-banner');"
            "if(lastFailedAt&&lastFailedAt>lastOk){"
            "var bb=ensureBanner();"
            "var msg=lastOk?('Reconnecting… last update '+fmtAge(Date.now()-lastOk)):'Reconnecting…';"
            "bb.querySelector('.msg').textContent=msg;"
            "bb.classList.add('visible');"
            "}else if(b){b.classList.remove('visible');}"
            "}"
            "setInterval(tick,1000);"
            "var orig=window.fetch;"
            "window.fetch=function(input,init){"
            "var url=typeof input==='string'?input:((input&&input.url)||'');"
            "var isApi=url.indexOf('/api/')===0;"
            "return orig.call(this,input,init).then(function(r){"
            "if(isApi){"
            "if(r.ok){lastOk=Date.now();var b=document.getElementById('hs-conn-banner');if(b)b.classList.remove('visible');}"
            "else{lastFailedAt=Date.now();}"
            "}"
            "return r;"
            "}).catch(function(e){if(isApi)lastFailedAt=Date.now();throw e;});"
            "};"
            "})();"
            "</script>"
        )
    if name == 'UI_SUBTABS':
        # Reference moved to the docs site in v0.8.11 — see ui_styles.h.
        return (
            "<nav class='subtabs'>"
              "<a href='/diagnostics' data-nav='/diagnostics'>Live</a>"
              "<a href='/sniffer'     data-nav='/sniffer'>Bus</a>"
              "<a href='/faults'      data-nav='/faults'>Faults</a>"
              "<a href='/insights'    data-nav='/insights'>Insights</a>"
              "<a href='https://dr-harper.github.io/heatsync/reference/fsv/' "
                  "target='_blank' rel='noopener' style='opacity:.7'>Reference ↗</a>"
            "</nav>"
        )
    if name == 'UI_BRAND_META':
        sub = arg or ""
        return (
            "<div class='brand'>"
            + BRAND_MARK +
            "<span class='name'>HeatSync</span>"
            f"<span class='sub'>{sub}</span></div>"
        )
    if name == 'UI_BRAND_NAV':
        # Sticky two-row app bar — identical on every authenticated page.
        # Mirrors the macro defined in ui_styles.h so the local preview
        # matches what the device serves.
        return (
            "<header class='app-bar'>"
              "<div class='app-bar-row'>"
                "<a class='app-brand' href='/'>"
                  + BRAND_MARK +
                  "<span class='brand-text'>"
                    "<span class='brand-name'>HeatSync</span>"
                    "<span class='brand-sub' id='brandSub' hidden></span>"
                  "</span>"
                "</a>"
                "<div class='app-bar-actions'>"
                  "<span class='app-outside' id='appOutside' hidden>"
                    "<svg class='ico' viewBox='0 0 24 24' fill='none' stroke='currentColor' stroke-width='2' stroke-linecap='round' stroke-linejoin='round' aria-hidden='true'><path d='M14 4v10.54a4 4 0 1 1-4 0V4a2 2 0 0 1 4 0Z'/></svg>"
                    "<span class='val'>—</span>"
                  "</span>"
                "</div>"
              "</div>"
              "<nav class='app-bar-tabs'>"
                "<a href='/' data-nav='/'>Home</a>"
                "<a href='/insights' data-nav='/insights'>Insights</a>"
                "<a href='/diagnostics' data-nav='/diagnostics'>Engineer</a>"
                "<a href='/config' data-nav='/config'>Settings</a>"
              "</nav>"
            "</header>"
            "<nav class='bottom-nav' aria-label='Primary'>"
              "<a href='/' data-nav='/'>"
                "<svg class='ico'><use href='/icons.svg#home'/></svg>"
                "<span>Home</span>"
              "</a>"
              "<a href='/insights' data-nav='/insights'>"
                "<svg class='ico'><use href='/icons.svg#sparkles'/></svg>"
                "<span>Insights</span>"
              "</a>"
              "<a href='/diagnostics' data-nav='/diagnostics'>"
                "<svg class='ico'><use href='/icons.svg#server'/></svg>"
                "<span>Engineer</span>"
              "</a>"
              "<a href='/config' data-nav='/config'>"
                "<svg class='ico'><use href='/icons.svg#settings'/></svg>"
                "<span>Settings</span>"
              "</a>"
            "</nav>"
        )
    if name == 'UI_FONT_LINKS':
        # Mirror src/web/ui_styles.h UI_FONT_LINKS exactly — same fonts the
        # device requests, so the gzipped HTML produced from this extractor
        # matches what gets served from PROGMEM.
        return (
            "<link rel='preconnect' href='https://fonts.googleapis.com'>"
            "<link rel='preconnect' href='https://fonts.gstatic.com' crossorigin>"
            "<link href='https://fonts.googleapis.com/css2?family="
            "Fraunces:opsz,wght@9..144,400;9..144,500;9..144,600"
            "&family=Geist+Mono:wght@400;500"
            "&family=Geist:wght@300;400;500;600"
            "&display=swap' rel='stylesheet'>"
        )
    # Unknown macro — return empty so we don't break extraction
    sys.stderr.write(f"[extract] WARN: unknown macro {name}\n")
    return ""


def write(name: str, contents: str):
    out = DIST / name
    out.write_text(contents)
    print(f"  → {out.relative_to(ROOT)} ({len(contents):,} bytes)")


# ─── Page table ────────────────────────────────────────────────────────────
PAGES = [
    # (output filename,    source text,  constant name)
    ("index.html",         WEB,          "DASHBOARD_HTML"),
    ("heating.html",       WEB,          "HEATING_DETAIL_HTML"),
    ("hot-water.html",     WEB,          "HOT_WATER_DETAIL_HTML"),
    ("schedule.html",      WEB,          "SCHEDULE_HTML"),
    ("login.html",         WEB,          "LOGIN_HTML"),
    ("wizard.html",        WEB,          "WIZARD_HTML"),
    # /config — hub landing + the three v0.9.0 subpages it tiles to.
    # Each subpage is a focused slice of what used to be the kitchen-
    # sink /config/general form (which now 301s to /config/device).
    ("config.html",               WEB, "CONFIG_LANDING_HTML"),
    ("config-device.html",        WEB, "CONFIG_DEVICE_HTML"),
    ("config-energy.html",        WEB, "CONFIG_ENERGY_HTML"),
    ("config-home-assistant.html",WEB, "CONFIG_HOME_ASSISTANT_HTML"),
    ("config-data-sources.html",  WEB, "CONFIG_DATA_SOURCES_HTML"),
    ("config-api.html",           WEB, "CONFIG_API_HTML"),
    ("config-troubleshooting.html", WEB, "SYSTEM_CHECK_HTML"),
    ("ble.html",           WEB,          "BLE_HTML"),
    ("sniffer.html",       WEB,          "SNIFFER_HTML"),
    ("diagnostics.html",   WEB,          "DIAGNOSTICS_HTML"),
    # FSV_HTML removed in v0.8.11 — see web_server.cpp handleFsvPage.
    ("faults.html",        WEB,          "FAULTS_HTML"),
    ("insights.html",      WEB,          "INSIGHTS_HTML"),
    ("trends.html",        WEB,          "TRENDS_HTML"),
    ("system.html",        WEB,          "SYSTEM_HTML"),
    ("update.html",        WEB,          "UPDATE_HTML"),
    ("portal.html",        PORTAL,       "PORTAL_HTML"),
]


def main():
    DIST.mkdir(parents=True, exist_ok=True)

    pages = {}
    for fname, src, const in PAGES:
        html = extract_const(src, const)
        pages[fname] = html
        write(fname, html)

    # Login page's "see demo" link points to /?demo=1 — that's the dashboard.
    write("style.css",     extract_const(STYLES, "UI_BASE_CSS"))
    write("demo.js",       extract_const(DEMO,   "UI_DEMO_JS"))
    write("heatsync.js",   extract_const(STYLES, "UI_HELPERS_JS"))
    write("icons.svg",     extract_const(STYLES, "ICON_SPRITE_SVG"))
    # Per-page JS extracted from web_server.cpp's *_HTML PROGMEM blobs.
    # Demo site loads these via <script src='/<page>.js'>. Pilot 2026-05-29.
    write("hot-water.js",  extract_const(WEB,    "HOT_WATER_PAGE_JS"))
    write("dashboard.js",        extract_const(WEB,    "DASHBOARD_PAGE_JS"))
    write("schedule.js",         extract_const(WEB,    "SCHEDULE_PAGE_JS"))
    write("diagnostics.js",      extract_const(WEB,    "DIAGNOSTICS_PAGE_JS"))
    write("system.js",           extract_const(WEB,    "SYSTEM_PAGE_JS"))
    write("wizard.js",           extract_const(WEB,    "WIZARD_PAGE_JS"))
    write("config.js",           extract_const(WEB,    "CONFIG_LANDING_PAGE_JS"))
    write("config-device.js",    extract_const(WEB,    "CONFIG_DEVICE_PAGE_JS"))
    write("config-energy.js",    extract_const(WEB,    "CONFIG_ENERGY_PAGE_JS"))
    write("config-home-assistant.js", extract_const(WEB,    "CONFIG_HOME_ASSISTANT_PAGE_JS"))
    write("config-data-sources.js", extract_const(WEB,    "CONFIG_DATA_SOURCES_PAGE_JS"))
    write("system-check.js",     extract_const(WEB,    "SYSTEM_CHECK_PAGE_JS"))
    write("sniffer.js",          extract_const(WEB,    "SNIFFER_PAGE_JS"))
    write("ble.js",              extract_const(WEB,    "BLE_PAGE_JS"))
    write("update.js",           extract_const(WEB,    "UPDATE_PAGE_JS"))
    write("faults.js",           extract_const(WEB,    "FAULTS_PAGE_JS"))
    write("insights.js",         extract_const(WEB,    "INSIGHTS_PAGE_JS"))
    write("heating.js",    extract_const(WEB,    "HEATING_PAGE_JS"))

    print()
    print(f"Wrote {len(pages) + 2} files to {DIST.relative_to(ROOT)}/")


if __name__ == "__main__":
    main()
