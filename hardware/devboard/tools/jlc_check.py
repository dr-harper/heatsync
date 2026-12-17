#!/usr/bin/env python3
"""Check every assembled part's footprint against the one JLCPCB places it with.

JLCPCB positions parts using its own (EasyEDA) footprint for each LCSC
part, not ours. Where the two disagree on which way is "0°", or where
their origins sit, the pick-and-place file needs a correction, or the part
goes on rotated or offset. A footprint whose pads don't line up with
JLCPCB's at any rotation means the land pattern itself is wrong.

For each part this fetches JLCPCB's footprint (cached under .jlc-cache/),
matches pads by number, and finds the rotation r and offset t with
    jlc_pad ≈ rotate(our_pad, r) + t
It writes design/jlc_cpl.json, which build.py applies to the CPL, and
prints the worst pad mismatch so a bad land pattern can't hide.

Usage: tools/jlc_check.py            (needs network on first run)
"""
import json
import math
import sys
import urllib.request

from easyeda_footprint import download
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent
sys.path.insert(0, str(HERE))
import kicad_gen  # noqa: E402
import pcb_gen    # noqa: E402

CACHE = ROOT / ".jlc-cache"
EASYEDA = "https://easyeda.com/api/products/{}/components?version=6.4.19.5"
UNIT = 0.254          # EasyEDA canvas unit (10 mil) in mm
TOLERANCE = 0.25      # mm a pad centre may sit from JLCPCB's after fitting; KiCad's and
                      # JLCPCB's IPC land patterns for one package differ by up to ~0.2


def easyeda_pads(lcsc):
    CACHE.mkdir(exist_ok=True)
    f = CACHE / f"{lcsc}.json"
    if not f.exists():
        f.write_bytes(download(EASYEDA.format(lcsc)))
    res = json.loads(f.read_text())["result"]
    ds = res["packageDetail"]["dataStr"]
    ox, oy = float(ds["head"]["x"]), float(ds["head"]["y"])
    pads = {}
    for s in ds["shape"]:
        p = s.split("~")
        if p[0] == "PAD":
            pads.setdefault(p[8], []).append(((float(p[2]) - ox) * UNIT, (float(p[3]) - oy) * UNIT))
    names = {}
    for s in (res.get("dataStr") or {}).get("shape") or []:
        if s.startswith("P~"):
            bits = s.split("^^")
            num = bits[0].split("~")[3]
            name = bits[3].split("~")[4] if len(bits) > 3 and len(bits[3].split("~")) > 4 else ""
            names[num] = name
    return {k: centroid(v) for k, v in pads.items()}, names, res["packageDetail"].get("title", "")


def centroid(pts):
    return (sum(x for x, _ in pts) / len(pts), sum(y for _, y in pts) / len(pts))


def our_pads(footprint):
    fp = pcb_gen.load_footprint(footprint)
    pads = {}
    for p in fp.pads:
        if p.type == "np_thru_hole" or not p.number:
            continue
        pads.setdefault(str(p.number), []).append((p.position.X, p.position.Y))
    return {k: centroid(v) for k, v in pads.items()}


def fit(ours, theirs):
    """Best of 0/90/180/270: rotation r, offset t, worst residual, pads compared."""
    common = sorted(set(ours) & set(theirs))
    best = None
    for r in (0, 90, 180, 270):
        rot = {k: pcb_gen.rotate(*ours[k], r) for k in common}
        tx = sum(theirs[k][0] - rot[k][0] for k in common) / len(common)
        ty = sum(theirs[k][1] - rot[k][1] for k in common) / len(common)
        worst = max(math.hypot(theirs[k][0] - rot[k][0] - tx, theirs[k][1] - rot[k][1] - ty) for k in common)
        if best is None or worst < best[2] - 1e-6:
            best = (r, (tx, ty), worst)
    return (*best, common)


def main():
    sheets = ["mcu", "power", "rs485_f1f2"]  # build.py SHEET_ORDER
    parts, _, _ = kicad_gen.combine_designs([str(ROOT / "design" / f"{s}.json") for s in sheets])
    by_fp = {}
    for p in parts:
        if p.get("lcsc") and not p.get("dnp"):
            by_fp.setdefault((p["footprint"], p["lcsc"]), []).append(p["ref"])

    corrections, problems = {}, []
    print(f"{'refs':16} {'LCSC':10} {'footprint':44} {'rot':>4} {'offset mm':>14} {'worst':>6} pads")
    for (footprint, lcsc), refs in sorted(by_fp.items(), key=lambda kv: kv[1][0]):
        theirs, names, title = easyeda_pads(lcsc)
        ours = our_pads(footprint)
        # Polarised two-pin parts: JLCPCB's library doesn't always number the
        # cathode 1 (one SMF18A numbers its anode 1), and matching by number
        # would then "correct" the part on backwards. KiCad's diode
        # footprints put the cathode on pad 1, so match cathode to cathode.
        if footprint.startswith("Diode_SMD:") or footprint.startswith("LED_SMD:LED_0"):
            role = {k: ("K" if v.strip().upper() in ("K", "-", "C", "CATHODE") else
                        "A" if v.strip().upper() in ("A", "+", "ANODE") else None) for k, v in names.items()}
            if set(role.values()) != {"K", "A"}:
                problems.append(f"{','.join(refs)} {lcsc}: can't tell JLCPCB's cathode from its pin names {names}")
            else:
                theirs = {("1" if role[k] == "K" else "2"): v for k, v in theirs.items() if k in role}
        r, (tx, ty), worst, common = fit(ours, theirs)
        missing = sorted(set(ours) ^ set(theirs))
        flag = ""
        if worst > TOLERANCE:
            flag = "  ← PADS DON'T MATCH"
            problems.append(f"{','.join(refs)} {footprint}: pads off by up to {worst:.2f} mm from JLCPCB's {title}")
        if missing:
            flag += f"  (unmatched pads {missing})"
        print(f"{','.join(refs)[:16]:16} {lcsc:10} {footprint.split(':')[1][:44]:44} {r:>4} "
              f"{tx:>6.2f},{ty:>6.2f} {worst:>6.3f} {len(common)}{flag}")
        if r or abs(tx) > 0.01 or abs(ty) > 0.01:
            corrections[lcsc] = {"footprint": footprint, "rotation": r, "offset": [round(tx, 3), round(ty, 3)]}
        # pin-1 sanity for polarised two-pad parts: name the pad JLCPCB calls 1
        if len(ours) == 2 and names:
            print(f"{'':16} JLCPCB pin names by pad: {names}")

    out = ROOT / "design" / "jlc_cpl.json"
    out.write_text(json.dumps({
        "comment": "Written by tools/jlc_check.py: per LCSC part (two parts can share a footprint yet sit differently in JLCPCB's library), the rotation r and offset t (mm, in JLCPCB's "
                   "footprint frame) such that JLCPCB's pad = rotate(our pad, r) + t. build.py applies these to "
                   "the CPL so JLCPCB's placement matches our copper. Re-run the check after changing a part.",
        "corrections": corrections}, indent=1) + "\n")
    print(f"\nwrote {out.relative_to(ROOT)} ({len(corrections)} footprint corrections)")
    for p in problems:
        print("PROBLEM:", p)
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main())
