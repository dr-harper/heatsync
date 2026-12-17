"""Check the case against the populated board: nothing of the case may enter any part of the board,
and every gap must be at least case.json's min_clearance, except where contact is intended (the
bosses round the hole, the ledge under the board's edge, the posts that hold it down). Also checks
that each mating plug clears its opening on its way in and out, and that a screwdriver reaches
each of the field terminal's screws straight down through the lid's slot. Writes
build/case/check.json and exits non-zero on any failure.

    ./case.sh          # runs this after case.py

The board is kicad-cli's STEP of the populated board (build/case/board.step), with a stand-in body
for each part this KiCad has no model for (case_geom.load_board). Gaps are exact (OCCT's
BRepExtrema) between the case's solids and each part's solids; a part that the case's material
swallows whole is caught by a point-in-solid test, and any overlap is measured as a volume.

Ported from emonhp-esp32's hardware/tools/case_check.py (OpenEnergyMonitor, CC-BY-SA-4.0).
"""

import argparse
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

import cadquery as cq
import case_geom as g

TOUCH = 1e-3  # mm: closer than this is contact
OVERLAP = 1e-3  # mm3: more shared volume than this is interference


def gap(a, b):
    """The distance between two shapes, 0 if they touch or overlap, and the overlap's volume."""
    d = a.distance(b)
    if d > TOUCH:
        inside = any(a.isInside(v.Center(), 1e-6) for v in b.Vertices()[:1]) or \
            any(b.isInside(v.Center(), 1e-6) for v in a.Vertices()[:1])
        if not inside:
            return d, 0.0
    common = a.intersect(b)
    volume = common.Volume() if common.Solids() else 0.0
    if volume <= OVERLAP:
        # OCCT's distance now and then reports 0 for shapes that don't meet (a model whose faces'
        # surfaces run past their trims). b lies inside its bounding box, so the distance to that
        # box is a true lower bound on the gap: take it.
        bb = b.BoundingBox()
        boxed = cq.Solid.makeBox(max(bb.xlen, 1e-3), max(bb.ylen, 1e-3), max(bb.zlen, 1e-3), cq.Vector(bb.xmin, bb.ymin, bb.zmin))
        return max(d, a.distance(boxed)), volume
    return 0.0, volume


def close(a, b, margin):
    """Bounding boxes within margin of each other (a cheap first filter)."""
    p, q = a.BoundingBox(), b.BoundingBox()
    return not (p.xmin > q.xmax + margin or q.xmin > p.xmax + margin or p.ymin > q.ymax + margin or
                q.ymin > p.ymax + margin or p.zmin > q.zmax + margin or q.zmin > p.zmax + margin)


def contact_zones(p, feat, lv):
    """Where the case may touch the board: round the hole and each post (their full height), and
    the ledge's band round the board's edge below its front face."""
    sc, su = p["screw"], p["supports"]
    h = feat["parts"]["hole"]
    r = max(sc["base_boss_diameter"], sc["lid_boss_diameter"]) + 0.2
    zones = [g.cyl(h["x"], h["y"], r, lv["back"] - 1, lv["top"] + 1)]
    zones += [g.cyl(x, y, d + 1.2, lv["back"] - 1, lv["top"] + 1) for x, y, d in su["posts"]]
    b = feat["board"]["box"]
    w = su["ledge"] + 0.1
    zones.append(g.cut(g.box(b[0] - 1, b[1] - 1, b[2] + 1, b[3] + 1, lv["back"] - 1, lv["front"] - 0.01),
                       [g.box(b[0] + w, b[1] + w, b[2] - w, b[3] - w, lv["back"] - 2, lv["front"] + 1)]))
    return g.fuse(zones)


def check_set(case_parts, bodies, minimum, results, label, margin):
    """Every (case part, body) pair: the least gap, failures under `minimum` or overlapping."""
    worst = {}
    failures = []
    for cname, cshape in case_parts:
        for bname, bshape in bodies:
            if not close(cshape, bshape, margin):
                continue
            d, vol = gap(cshape, bshape)
            key = (cname, bname)
            if key not in worst or d < worst[key][0]:
                worst[key] = (d, vol)
    for (cname, bname), (d, vol) in sorted(worst.items(), key=lambda kv: kv[1][0]):
        row = {"case": cname, "body": bname, "gap": round(d, 3)}
        if vol > OVERLAP:
            row["overlap_mm3"] = round(vol, 4)
        if vol > OVERLAP or d < minimum - TOUCH:
            failures.append(row)
        results.setdefault(label, []).append(row)
    return failures


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.parse_args()
    p = g.params()
    feat = g.features()
    pcb, parts = g.load_board(feat)
    lv = g.levels(p, feat, g.measured_heights(parts, feat["board"]["thickness"]))
    base = cq.importers.importStep(str(g.OUT / (g.NAME + "-base.step"))).val()
    lid = cq.importers.importStep(str(g.OUT / (g.NAME + "-lid.step"))).val()
    case_parts = [("base", base), ("lid", lid)]
    m = p["min_clearance"]
    results = {}
    failures = []

    # 1. Each part on the board against the base and the lid.
    print(f"case_check: {len(parts)} solids on the board ({len({r for r, _ in parts})} parts), min_clearance {m} mm")
    failures += check_set(case_parts, parts, m, results, "parts", m + 1.0)

    # 2. The PCB itself: the bosses, the ledge and the posts may touch it (and nothing may enter
    # it); elsewhere min_clearance.
    zones = contact_zones(p, feat, lv)
    for cname, cshape in case_parts:
        d, vol = gap(cshape, pcb)
        row = {"case": cname, "body": "PCB", "gap": round(d, 3), "contact": "bosses, ledge, posts"}
        if vol > OVERLAP:
            row["overlap_mm3"] = round(vol, 4)
            failures.append(row)
        results.setdefault("pcb", []).append(row)
    failures += check_set([(n + " away from its supports", s.cut(zones)) for n, s in case_parts], [("PCB", pcb)], m,
                          results, "pcb", m + 1.0)

    # 3. The plugs, home and swept out, against their openings; a screwdriver onto each of the
    # terminal's screws through the lid's slot.
    swept = g.plugs(p, feat, lv, travel=p["plug_travel"])
    failures += check_set(case_parts, list(swept.items()), p["plug_clearance"], results, "plugs", 2.0)
    failures += check_set(case_parts, list(g.screwdrivers(p, feat, lv).items()),
                          p["openings"]["terminal"]["screwdriver_clearance"], results, "screwdrivers", 2.0)

    def least(label, exclude_contact=False):
        rows = [r for r in results.get(label, []) if not (exclude_contact and r.get("contact"))]
        return min(rows, key=lambda r: r["gap"]) if rows else None

    summary = {label: least(label, exclude_contact=(label == "pcb")) for label in ("parts", "pcb", "plugs", "screwdrivers")}
    g.write_json(g.BUILD / "check.json", {"min_clearance": m, "plug_clearance": p["plug_clearance"], "least": summary,
                                          "failures": failures, "pairs": results})
    print("  least gaps (mm):")
    for label, row in summary.items():
        if row:
            print("    {:<14} {:>6.3f}  {} to {}".format(label, row["gap"], row["case"], row["body"]))
    if failures:
        print(f"case_check: FAILED, {len(failures)} pair(s):")
        for r in failures:
            print("    {} to {}: gap {} mm{}".format(r["case"], r["body"], r["gap"],
                                                      ", overlap {} mm3".format(r["overlap_mm3"]) if "overlap_mm3" in r else ""))
        return 1
    print("case_check: passed (build/case/check.json)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
