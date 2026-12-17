#!/usr/bin/env python3
"""Make a KiCad footprint from JLCPCB/EasyEDA's footprint for one LCSC part.

For parts KiCad's library doesn't carry, the safest land pattern is the one
JLCPCB itself places the part with. This converts its pads, silkscreen and
body outline into footprints/HeatSync.pretty/<name>.kicad_mod, keeping
EasyEDA's origin, so tools/jlc_check.py finds no rotation or offset for it.

    tools/easyeda_footprint.py C167874 FNR4030 "Shielded power inductor 4x4mm"

Every footprint in HeatSync.pretty was made this way; FOOTPRINTS below
lists them so they can all be regenerated with --all.
"""
import json
import re
import sys
import time
import urllib.error
import urllib.request
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
CACHE = ROOT / ".jlc-cache"
OUT = ROOT / "footprints" / "HeatSync.pretty"
UNIT = 0.254  # EasyEDA canvas unit (10 mil) in mm


def download(url, attempts=4):
    """EasyEDA rate-limits bursts with a 403; back off and retry."""
    for i in range(attempts):
        try:
            req = urllib.request.Request(url, headers={"User-Agent": "heatsync-devboard"})
            return urllib.request.urlopen(req, timeout=30).read()
        except urllib.error.HTTPError as e:
            if e.code != 403 or i == attempts - 1:
                raise
            time.sleep(15 * (i + 1))

FOOTPRINTS = {
    "C722729": ("HY2.0-4P-WT_SMD_Horizontal", "Grove/HY2.0 4-pin, 2.0mm pitch, SMD right-angle (HY2.0-4P-WT). Cable opening faces +y; mounting pads are MP"),
    "C557656": ("XY350V-3.5-4P", "Screw terminal 1x4, 3.5mm pitch (XY350V-3.5-4P)"),
    "C167874": ("FNR4030", "Shielded power inductor 4.0x4.0mm (FNR4030S4R7MT)"),
    "C55109522": ("WS2812C-2020", "Addressable RGB LED 2.0x2.0mm, pins 1 DOUT 2 GND 3 DIN 4 VDD (WS2812C-2020-V6)"),
}
# EasyEDA pad numbers that are mechanical only (no pin): renamed MP so they
# carry no net and need no symbol pin.
MECHANICAL = {"C722729": {"5", "6"}}


def fetch(lcsc):
    CACHE.mkdir(exist_ok=True)
    f = CACHE / f"{lcsc}.json"
    if not f.exists():
        f.write_bytes(download(f"https://easyeda.com/api/products/{lcsc}/components?version=6.4.19.5"))
    return json.loads(f.read_text())["result"]["packageDetail"]["dataStr"]


def r(v):
    # EasyEDA's 10-mil units leave 0.0001mm noise (1.5001); snap to 0.01mm
    return round(v, 2) + 0.0


def convert(lcsc, name, desc):
    ds = fetch(lcsc)
    ox, oy = float(ds["head"]["x"]), float(ds["head"]["y"])
    pads, silk, body, tht = [], [], None, False
    for s in ds["shape"]:
        f = s.split("~")
        if f[0] == "PAD":
            x, y = (float(f[2]) - ox) * UNIT, (float(f[3]) - oy) * UNIT
            w, h = float(f[4]) * UNIT, float(f[5]) * UNIT
            num = "MP" if f[8] in MECHANICAL.get(lcsc, ()) else f[8]
            hole = float(f[9] or 0) * 2 * UNIT
            rot = float(f[11]) if len(f) > 11 and f[11] else 0
            if round(rot) % 180 == 90:
                w, h = h, w
            if hole > 0:
                tht = True
                shape = "circle" if f[1] == "ELLIPSE" else "rect"
                pads.append((num, x, y, w, h,
                             f'(pad "{num}" thru_hole {shape} (at {r(x)} {r(y)}) (size {r(w)} {r(h)}) (drill {r(hole)}) (layers "*.Cu" "*.Mask"))'))
            else:
                pads.append((num, x, y, w, h,
                             f'(pad "{num}" smd rect (at {r(x)} {r(y)}) (size {r(w)} {r(h)}) (layers "F.Cu" "F.Paste" "F.Mask"))'))
        elif f[0] == "TRACK" and f[2] == "3":
            p = list(map(float, f[4].split()))
            pts = [((p[i] - ox) * UNIT, (p[i + 1] - oy) * UNIT) for i in range(0, len(p) - 1, 2)]
            silk += [f'(fp_line (start {r(a)} {r(b)}) (end {r(c)} {r(d)}) (stroke (width 0.12) (type solid)) (layer "F.SilkS"))'
                     for (a, b), (c, d) in zip(pts, pts[1:])]
        elif f[0] == "SOLIDREGION" and f[1] == "99":
            n = list(map(float, re.findall(r"-?\d+\.?\d*", f[3])))
            xs = [(n[i] - ox) * UNIT for i in range(0, len(n) - 1, 2)]
            ys = [(n[i] - oy) * UNIT for i in range(1, len(n), 2)]
            body = (min(xs), min(ys), max(xs), max(ys))
    pad_ext = [(x - w / 2, y - h / 2, x + w / 2, y + h / 2) for _, x, y, w, h, _ in pads]
    if body is None:  # no body outline drawn: the pads' extent stands in
        body = (min(e[0] for e in pad_ext), min(e[1] for e in pad_ext),
                max(e[2] for e in pad_ext), max(e[3] for e in pad_ext))
    ext = [body] + pad_ext
    cx0, cy0 = min(e[0] for e in ext) - 0.25, min(e[1] for e in ext) - 0.25
    cx1, cy1 = max(e[2] for e in ext) + 0.25, max(e[3] for e in ext) + 0.25
    bx0, by0, bx1, by1 = body
    lines = [
        f'(footprint "{name}" (version 20221018) (generator heatsync)',
        '\t(layer "F.Cu")',
        f'\t(descr "{desc}. LCSC {lcsc}. Pads and outline converted from JLCPCB/EasyEDA\'s footprint for this part by tools/easyeda_footprint.py.")',
        f'\t(attr {"through_hole" if tht else "smd"})',
        f'\t(fp_text reference "REF**" (at 0 {r(cy0 - 1)}) (layer "F.Fab") (effects (font (size 0.8 0.8) (thickness 0.12))))',
        f'\t(fp_text value "{name}" (at 0 {r(cy1 + 1)}) (layer "F.Fab") (effects (font (size 0.8 0.8) (thickness 0.12))))',
        f'\t(fp_rect (start {r(bx0)} {r(by0)}) (end {r(bx1)} {r(by1)}) (stroke (width 0.1) (type solid)) (fill none) (layer "F.Fab"))',
        f'\t(fp_rect (start {r(cx0)} {r(cy0)}) (end {r(cx1)} {r(cy1)}) (stroke (width 0.05) (type solid)) (fill none) (layer "F.CrtYd"))',
    ] + ["\t" + s for s in silk] + ["\t" + p[-1] for p in pads] + [")"]
    OUT.mkdir(parents=True, exist_ok=True)
    (OUT / f"{name}.kicad_mod").write_text("\n".join(lines) + "\n")
    print(f"{name}: {len(pads)} pads from {lcsc}")


if __name__ == "__main__":
    if sys.argv[1:] == ["--all"]:
        for code, (fp_name, d) in FOOTPRINTS.items():
            convert(code, fp_name, d)
    else:
        convert(*sys.argv[1:4])
