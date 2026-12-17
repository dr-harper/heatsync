"""Read the board for the case: its outline, its hole, and every part the case answers to, into
build/case/features.json. Runs under KiCad's Python (pcbnew), which case.sh finds.

    case.sh            # runs this, then the CadQuery tools

Coordinates are layout.json's: millimetres from the board's top-left corner, x right, y down.
Which part is which comes from design/case.json's `match` selectors (shell-style patterns on a
footprint's library name, value or reference), never from coordinates. For every footprint it
records the courtyard, fab and pad boxes, whether its 3D model resolves in this KiCad, and the
datasheet height case.json gives it; for the edge connectors, which edge each faces.

Ported from emonhp-esp32's hardware/tools/case_features.py (OpenEnergyMonitor, CC-BY-SA-4.0),
without the display's front board, with this board's parts (one hole, a screw terminal and a
Grove port on the bottom edge, the USB-C on the left, the button on the top).
"""

import argparse
import fnmatch
import json
import os
import re
import sys
from pathlib import Path

import pcbnew

ROOT = Path(__file__).resolve().parent.parent
CASE = ROOT / "design" / "case.json"
BOARD = ROOT / "kicad" / "board.kicad_pcb"
OUT = ROOT / "build" / "case" / "features.json"
EDGES = ("top", "bottom", "left", "right")
ROLES = ("terminal", "grove", "usb", "status_led", "button", "hole")
EDGE_ROLES = ("terminal", "grove", "usb", "button")
MM = pcbnew.ToMM


def rnd(values, digits=3):
    return [round(v, digits) for v in values]


def box_mm(bb, origin):
    return rnd((MM(bb.GetX()) - origin[0], MM(bb.GetY()) - origin[1],
                MM(bb.GetRight()) - origin[0], MM(bb.GetBottom()) - origin[1]))


def layer_box(fp, layer, origin):
    boxes = [g.GetBoundingBox() for g in fp.GraphicalItems() if g.GetLayer() == layer]
    if not boxes:
        return None
    bb = boxes[0]
    for b in boxes[1:]:
        bb.Merge(b)
    return box_mm(bb, origin)


def courtyard(fp, origin):
    poly = fp.GetCourtyard(pcbnew.B_CrtYd if fp.IsFlipped() else pcbnew.F_CrtYd)
    if poly.OutlineCount():
        return box_mm(poly.BBox(), origin)
    return layer_box(fp, pcbnew.F_CrtYd, origin)


def pads_box(fp, origin):
    pads = list(fp.Pads())
    if not pads:
        return None
    bb = pads[0].GetBoundingBox()
    for p in pads[1:]:
        bb.Merge(p.GetBoundingBox())
    return box_mm(bb, origin)


def model_resolves(filename):
    path = re.sub(r"\$\{(\w+)\}", lambda m: os.environ.get(m.group(1), m.group(0)), filename)
    return "${" not in path and Path(path).exists()


def matches(fp, selector):
    """A footprint against a case.json selector: every key given must match (shell patterns)."""
    fields = {"footprint": str(fp.GetFPID().GetLibItemName()), "value": fp.GetValue(), "ref": fp.GetReference()}
    return all(fnmatch.fnmatchcase(fields[k], v) for k, v in selector.items() if k in fields)


def height_for(fp, table):
    for row in table:
        if matches(fp, row["select"]):
            return row["height"]
    return None


def nearest_edge(body, board_box):
    """The board edge a body meets or overhangs, and by how much it stands past it."""
    gaps = {"top": body[1] - board_box[1], "bottom": board_box[3] - body[3],
            "left": body[0] - board_box[0], "right": board_box[2] - body[2]}
    edge = min(EDGES, key=lambda e: gaps[e])
    return edge, round(-gaps[edge], 3)


def record(fp, origin, table):
    pos = fp.GetPosition()
    models = [m.m_Filename for m in fp.Models() if m.m_Show]
    return {
        "ref": fp.GetReference(),
        "value": fp.GetValue(),
        "footprint": str(fp.GetFPID().GetLibItemName()),
        "x": round(MM(pos.x) - origin[0], 3),
        "y": round(MM(pos.y) - origin[1], 3),
        "rotation": round(fp.GetOrientationDegrees(), 3),
        "side": "back" if fp.IsFlipped() else "front",
        "courtyard": courtyard(fp, origin),
        "fab": layer_box(fp, pcbnew.B_Fab if fp.IsFlipped() else pcbnew.F_Fab, origin),
        "pads": pads_box(fp, origin),
        "pins": sorted(rnd((MM(p.GetPosition().x) - origin[0], MM(p.GetPosition().y) - origin[1]))
                       for p in fp.Pads() if p.GetNumber() and p.GetNumber()[0].isdigit()),
        "tht": sorted(rnd((MM(p.GetPosition().x) - origin[0], MM(p.GetPosition().y) - origin[1],
                           MM(max(p.GetSize().x, p.GetSize().y))))
                      for p in fp.Pads() if p.GetDrillSize().x > 0 and p.GetAttribute() == pcbnew.PAD_ATTRIB_PTH),
        "model": all(model_resolves(m) for m in models) if models else None,
        "height": height_for(fp, table),
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("--board", default=str(BOARD))
    parser.add_argument("--case", default=str(CASE))
    parser.add_argument("--out", default=str(OUT))
    args = parser.parse_args()

    case = json.loads(Path(args.case).read_text(encoding="utf-8"))
    board = pcbnew.LoadBoard(args.board)
    poly = pcbnew.SHAPE_POLY_SET()
    if not board.GetBoardPolygonOutlines(poly, False) or poly.OutlineCount() != 1:
        sys.exit("case_features: the board's outline isn't one closed shape")
    edges = poly.BBox()  # the outline itself, not the Edge.Cuts lines' width
    origin = (MM(edges.GetX()), MM(edges.GetY()))
    board_box = box_mm(edges, origin)
    table = case.get("heights", [])
    footprints = list(board.GetFootprints())
    items = {f.GetReference(): record(f, origin, table) for f in footprints}

    parts = {}
    for role in ROLES:
        found = [f for f in footprints if matches(f, case["match"][role])]
        if len(found) != 1:
            sys.exit("case_features: case.json's match.{} found {} parts ({}), not one".format(
                role, len(found), ", ".join(f.GetReference() for f in found) or "none"))
        it = items[found[0].GetReference()]
        if role in EDGE_ROLES:
            edge, overhang = nearest_edge(it["fab"] or it["courtyard"], board_box)
            it = dict(it, edge=edge, overhang=overhang)
        if role == "hole":
            pad = next(iter(found[0].Pads()))
            it = dict(it, drill=round(MM(pad.GetDrillSize().x), 3))
        parts[role] = it

    # The case's cavity has to hold everything that stands past the board's edges too (the
    # module's antenna over the top edge, the connectors' mouths): the union of the board and
    # every part's fab box.
    bodies = [it["fab"] or it["courtyard"] for it in items.values() if (it["fab"] or it["courtyard"])]
    envelope = [min([board_box[0]] + [b[0] for b in bodies]), min([board_box[1]] + [b[1] for b in bodies]),
                max([board_box[2]] + [b[2] for b in bodies]), max([board_box[3]] + [b[3] for b in bodies])]

    out = {
        "about": f"Generated by tools/case_features.py from {os.path.relpath(args.board, str(ROOT))} and design/case.json; don't edit. Board "
                 "coordinates (mm from the top-left, x right, y down). Boxes are [x0, y0, x1, y1]; height is "
                 "the datasheet height above the board's front face from case.json, where it gives one; model "
                 "is whether the part's 3D model resolves in this KiCad.",
        "board": {
            "box": board_box,
            "envelope": rnd(envelope),
            "width": round(board_box[2] - board_box[0], 3),
            "height": round(board_box[3] - board_box[1], 3),
            "thickness": round(MM(board.GetDesignSettings().GetBoardThickness()), 3),
            "origin": rnd(origin),
        },
        "parts": parts,
        "missing_models": sorted(r for r, it in items.items() if it["model"] is False),
        "footprints": [items[k] for k in sorted(items)],
    }
    path = Path(args.out)
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(out, indent=1) + "\n", encoding="utf-8")
    print("{}: {} footprints; {}".format(os.path.relpath(str(path), str(ROOT)), len(items), ", ".join(
        "{} {}{}".format(k, v["ref"], " ({})".format(v["edge"]) if "edge" in v else "") for k, v in parts.items())))
    if out["missing_models"]:
        print("  no 3D model in this KiCad (the check uses fab box x datasheet height): " + ", ".join(out["missing_models"]))
    return 0


if __name__ == "__main__":
    sys.exit(main())
