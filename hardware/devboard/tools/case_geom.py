"""Shared by the case tools (case.py, case_check.py, case_render.py): the parameters, the board's
features, the populated board from its STEP, the heights that set the lid, and the solids that
aren't the case (the mating plugs, a screwdriver over the terminal's screws). Runs under CadQuery
(`uvx --python 3.12 --with cadquery python`, as case.sh does).

CAD coordinates: X is the board's x, Y is minus the board's y (so the board lies in X 0..34,
Y -44..0, as in layout.json), Z up from the board's back face, the viewer looking down -Z.

Ported from emonhp-esp32's hardware/tools/case_geom.py (OpenEnergyMonitor, CC-BY-SA-4.0).
"""

import json
import sys
from pathlib import Path

import cadquery as cq

ROOT = Path(__file__).resolve().parent.parent
CASE_JSON = ROOT / "design" / "case.json"
BUILD = ROOT / "build" / "case"
FEATURES = BUILD / "features.json"
BOARD_STEP = BUILD / "board.step"
GEOMETRY = BUILD / "geometry.json"
OUT = ROOT / "case"
DOCS = ROOT / "docs"
NAME = "heatsync-devboard-case"


def load_json(path):
    try:
        return json.loads(Path(path).read_text(encoding="utf-8"))
    except FileNotFoundError:
        sys.exit(f"case: no {path} (run ./case.sh)")


def params():
    return load_json(CASE_JSON)


def features():
    return load_json(FEATURES)


# -- primitives, in board coordinates (x right, y down) -----------------------------------------

def box(x0, y0, x1, y1, z0, z1):
    """A box over board x0..x1, y0..y1 (either order) and z0..z1."""
    xa, xb = sorted((x0, x1))
    ya, yb = sorted((y0, y1))
    za, zb = sorted((z0, z1))
    return cq.Solid.makeBox(xb - xa, yb - ya, zb - za, cq.Vector(xa, -yb, za))


def rbox(x0, y0, x1, y1, z0, z1, r):
    """A box with its vertical edges rounded to r."""
    xa, xb = sorted((x0, x1))
    ya, yb = sorted((y0, y1))
    w, h = xb - xa, yb - ya
    wp = cq.Workplane("XY", origin=((xa + xb) / 2, -(ya + yb) / 2, z0)).rect(w, h).extrude(z1 - z0)
    r = min(r, w / 2 - 0.01, h / 2 - 0.01)
    if r > 0.01:
        wp = wp.edges("|Z").fillet(r)
    return wp.val()


def cyl(x, y, d, z0, z1):
    return cq.Solid.makeCylinder(d / 2, z1 - z0, cq.Vector(x, -y, z0), cq.Vector(0, 0, 1))


def cone(x, y, d0, d1, z0, z1):
    """A cone from diameter d0 at z0 to d1 at z1."""
    return cq.Solid.makeCone(d0 / 2, d1 / 2, z1 - z0, cq.Vector(x, -y, z0), cq.Vector(0, 0, 1))


def fuse(shapes):
    shapes = [s for s in shapes if s is not None]
    if not shapes:
        return None
    out = shapes[0]
    if len(shapes) > 1:
        out = out.fuse(*shapes[1:])
    return out.clean()


def cut(shape, tools):
    tools = [t for t in tools if t is not None]
    if not tools:
        return shape
    return shape.cut(*tools).clean()


# -- the populated board ----------------------------------------------------------------------------

def load_board(feat, step=BOARD_STEP):
    """The board's STEP (kicad-cli pcb export step) in CAD coordinates: the PCB body, each
    component solid with the footprint it belongs to, and a stand-in body (fab box x datasheet
    height, inside its courtyard) for each part whose model this KiCad lacks."""
    if not Path(step).exists():
        sys.exit(f"case: no {step} (case.sh exports it)")
    x0, y0 = feat["board"]["origin"]
    shape = cq.importers.importStep(str(step)).val()
    shape = shape.translate(cq.Vector(-x0, y0, 0))
    thick = feat["board"]["thickness"]
    width, height = feat["board"]["width"], feat["board"]["height"]
    pcb = None
    parts = []
    fps = [f for f in feat["footprints"] if f.get("courtyard")]
    for solid in shape.Solids():
        b = solid.BoundingBox()
        if abs(b.xlen - width) < 0.5 and abs(b.ylen - height) < 0.5 and abs(b.zlen - thick) < 0.15:
            pcb = solid  # KiCad leaves out copper and mask: 1.51 of a 1.6 board
            continue
        cx, cy = (b.xmin + b.xmax) / 2, -(b.ymin + b.ymax) / 2
        parts.append((owner_of(fps, cx, cy), solid))
    if pcb is None:
        sys.exit(f"case: no {width} x {height} x {thick} board body in {step}")
    for f in feat["footprints"]:
        if f["model"] is False:
            body = stand_in(f, thick)
            if body is not None:
                parts.append((f["ref"], body))
    return pcb, parts


def owner_of(fps, x, y, grow=0.5):
    """The footprint whose courtyard (grown a little) holds (x, y), the smallest if several."""
    best = None
    for f in fps:
        c = f["courtyard"]
        if c[0] - grow <= x <= c[2] + grow and c[1] - grow <= y <= c[3] + grow:
            area = (c[2] - c[0]) * (c[3] - c[1])
            if best is None or area < best[0]:
                best = (area, f["ref"])
    return best[1] if best else "?"


def stand_in(f, thick):
    if f.get("height") is None:
        return None
    fab, crt = f.get("fab") or f["courtyard"], f["courtyard"]
    x0, y0 = max(fab[0], crt[0]), max(fab[1], crt[1])
    x1, y1 = min(fab[2], crt[2]), min(fab[3], crt[3])
    return box(x0, y0, x1, y1, thick, thick + f["height"])


def measured_heights(parts, thick):
    """Each footprint's top above the board's front face, from its solids."""
    tops = {}
    for ref, solid in parts:
        top = solid.BoundingBox().zmax - thick
        tops[ref] = max(tops.get(ref, -1e9), top)
    return {k: round(v, 3) for k, v in tops.items()}


def lowest_pin(parts, thick):
    """The furthest anything stands below the board's back face (through-hole pins)."""
    return round(min([0.0] + [s.BoundingBox().zmin for _, s in parts]), 3)


# -- the levels that set the case ------------------------------------------------------------------

def levels(p, feat, heights):
    """Every height the case is built to, from the parameters, the board and its parts' heights."""
    t = feat["board"]["thickness"]
    datasheet = {f["ref"]: f["height"] for f in feat["footprints"] if f.get("height") is not None}
    tall = dict(heights)
    for ref, h in datasheet.items():
        tall[ref] = max(tall.get(ref, h), h)
    tallest_ref = max(tall, key=lambda r: tall[r])
    ceiling = t + tall[tallest_ref] + p["lid_clearance"]
    floor_top = -p["standoff"]
    back = floor_top - p["wall"]
    top = ceiling + p["wall"]
    g = p["board_gap"] + p["side_wall"]
    env = feat["board"]["envelope"]
    return {
        "board_thickness": t,
        "front": t,
        "floor_top": floor_top,
        "back": back,
        "ceiling": round(ceiling, 3),
        "top": round(top, 3),
        "tallest": {"ref": tallest_ref, "height": round(tall[tallest_ref], 3)},
        "heights": {k: round(v, 3) for k, v in sorted(tall.items())},
        "outer": [env[0] - g, env[1] - g, env[2] + g, env[3] + g],
        "inner": [env[0] - p["board_gap"], env[1] - p["board_gap"], env[2] + p["board_gap"], env[3] + p["board_gap"]],
    }


# -- what isn't the case ---------------------------------------------------------------------------

def plugs(p, feat, lv, travel=0.0):
    """The mating plugs at home, or swept `travel` outwards: name -> solid. The field terminal
    takes bare wires, so it has none; its screwdriver is screwdrivers()."""
    t = lv["front"]
    o = p["openings"]
    out = {}
    gr = feat["parts"]["grove"]
    if gr["edge"] != "bottom":
        sys.exit("case: the Grove socket is expected on the bottom edge, found {}".format(gr["edge"]))
    gp = o["grove"]
    cx = sum(x for x, _ in gr["pins"]) / len(gr["pins"])
    w, h = gp["plug"]
    zc = t + gp["plug_centre_above_board"]
    out[gr["ref"] + " plug"] = box(cx - w / 2, gr["fab"][3] - 2.0, cx + w / 2, gr["fab"][3] + 12.0 + travel, zc - h / 2, zc + h / 2)
    usb = feat["parts"]["usb"]
    u = o["usb"]
    if usb["edge"] != "left":
        sys.exit("case: the USB-C is expected on the left edge, found {}".format(usb["edge"]))
    cy = (usb["fab"][1] + usb["fab"][3]) / 2
    pw, ph = u["plug"]
    length = 25 + travel
    # The overmould stops at the board's edge, the plug's metal going on into the receptacle.
    front = min(usb["fab"][0], feat["board"]["box"][0])
    plug = cq.Workplane("YZ", origin=(front - length, -cy, t + u["centre_above_board"])).rect(pw, ph).extrude(length)
    out[usb["ref"] + " plug"] = plug.edges("|X").fillet(u["plug_radius"]).val()
    return out


def terminal_screws(feat):
    """The field terminal's screws: over each of its pins (a rising-clamp terminal's screw is above
    its pin), as (x, y)."""
    term = feat["parts"]["terminal"]
    return [(x, y) for x, y in term["pins"]]


def screwdrivers(p, feat, lv, length=40.0):
    """A screwdriver's shaft onto each terminal screw, from the terminal's top up: name -> solid."""
    o = p["openings"]["terminal"]
    term = feat["parts"]["terminal"]
    z0 = lv["front"] + lv["heights"][term["ref"]]
    return {"{} screw {}".format(term["ref"], i + 1): cyl(x, y, o["screwdriver"], z0, z0 + length)
            for i, (x, y) in enumerate(terminal_screws(feat))}


def write_json(path, data):
    Path(path).parent.mkdir(parents=True, exist_ok=True)
    Path(path).write_text(json.dumps(data, indent=1) + "\n", encoding="utf-8")
