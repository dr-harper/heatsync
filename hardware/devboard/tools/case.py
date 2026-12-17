"""Build the HeatSync board's case: a base and a lid, as STEP and STL in case/, from
design/case.json, build/case/features.json (tools/case_features.py) and the populated board's
STEP (build/case/board.step, kicad-cli). Also writes build/case/geometry.json (every level the case
was built to, for the check and the README) and the board's and the plugs' bodies as STL for the
renders.

    ./case.sh          # runs this between case_features.py and the check and renders

Coordinates: see case_geom.py. The board rests on a ledge round the base's cavity and on its boss
under the hole; one countersunk M2.5 goes in from the back, through the base and the board, into a
heat-set insert in the lid's boss, and clamps the board as it closes the case; posts from the lid
hold the board's far side down. The field terminal's wires and the Grove cable come in through the
bottom wall, the USB-C through the left; the lid has a slot over the terminal's screws, a pin hole
over the button and a hole for a light pipe over the LED. Two keyholes in the back hang it on a
wall. Everything here is read from the board and case.json: no coordinates of the board's own
but the posts' and the keyholes' (case.json), which case_check.py holds clear of the parts.

Ported from emonhp-esp32's hardware/tools/case.py (OpenEnergyMonitor, CC-BY-SA-4.0): the joint,
the openings, the screw, the keyholes and the sliver check are its; the ledge, the posts and the
lid's holes are this board's.
"""

import argparse
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

import cadquery as cq
import case_geom as g
from case_geom import box, cone, cut, cyl, fuse, rbox


def merge_spans(spans, min_pillar):
    """Opening spans along a wall, neighbours closer than min_pillar merged into one."""
    spans = sorted(spans)
    if not spans:
        return []
    out = [list(spans[0])]
    for a, b, z0, z1 in spans[1:]:
        last = out[-1]
        if a - last[1] < min_pillar:
            last[1] = max(last[1], b)
            last[2], last[3] = min(last[2], z0), max(last[3], z1)
        else:
            out.append([a, b, z0, z1])
    return out


def wall_openings(p, feat, lv):
    """Cutting solids for every connector's opening, through whichever walls they meet."""
    t = lv["front"]
    o = p["openings"]
    sill = t - p["joint"]["rebate_depth"]
    outer, inner = lv["outer"], lv["inner"]
    spans = []
    for role in ("terminal", "grove"):
        part = feat["parts"][role]
        if part["edge"] != "bottom":
            sys.exit("case: the {} ({}) is expected on the bottom edge, found {}".format(role, part["ref"], part["edge"]))
        c = o[role]["clearance"]
        top = t + lv["heights"][part["ref"]] + o[role].get("top_extra", c)
        spans.append((part["fab"][0] - c, part["fab"][2] + c, sill, top))
    tools, names = [], []
    for a0, a1, z0, z1 in merge_spans(spans, p["min_wall"] + 0.5):
        if z1 > lv["ceiling"] - 0.01:
            sys.exit(f"case: an opening in the bottom wall reaches the lid's inner face (z {z1:.2f})")
        tools.append(box(a0, inner[3] - 0.01, a1, outer[3] + 1, z0, z1))
        names.append(f"bottom wall {a0:.2f}..{a1:.2f} x, z {z0:.2f}..{z1:.2f}")
    usb, u = feat["parts"]["usb"], o["usb"]
    if usb["edge"] != "left":
        sys.exit("case: the USB-C is expected on the left edge, found {}".format(usb["edge"]))
    cy = (usb["fab"][1] + usb["fab"][3]) / 2
    zc = t + u["centre_above_board"]
    tools.append(cq.Workplane("YZ", origin=(outer[0] - 1, -cy, zc)).rect(u["width"], u["height"])
                 .extrude(feat["board"]["box"][0] + p["plug_clearance"] + 0.1 - outer[0] + 1.0).edges("|X").fillet(u["radius"]).val())
    # (through the wall and on to the board's edge, so the ledge under the board's edge is cut back
    # where the plug's overmould meets it)
    names.append("left wall: USB-C {:.1f} x {:.1f}".format(u["width"], u["height"]))
    return tools, names


def keyholes(p, lv):
    k = p["keyholes"]
    back = lv["back"]
    pad_top = back + k["skin"] + k["pocket"]
    pads, cuts = [], []
    for x, y in k["points"]:
        pads.append(cyl(x, y - k["slot"] / 2, k["pad"], lv["floor_top"] - 0.01, pad_top))
        cuts.append(cyl(x, y, k["head"], back - 1, pad_top + 1))
        cuts.append(box(x - k["shank"] / 2, y - k["slot"], x + k["shank"] / 2, y, back - 1, back + k["skin"] + 0.01))
        cuts.append(cyl(x, y - k["slot"], k["shank"], back - 1, back + k["skin"] + 0.01))
        cuts.append(box(x - k["head"] / 2, y - k["slot"], x + k["head"] / 2, y, back + k["skin"], pad_top + 1))
        cuts.append(cyl(x, y - k["slot"], k["head"], back + k["skin"], pad_top + 1))
    return pads, cuts, round(pad_top, 3)


def ledge(p, feat, lv):
    """The ledge the board's edge rests on: a frame under the board's outline, ledge wide inside
    it, from the floor up to the board's back face (and out to the walls, where they're near)."""
    b = feat["board"]["box"]
    w = p["supports"]["ledge"]
    gap = p["board_gap"]
    frame = cut(box(b[0] - gap - 0.01, b[1] - gap - 0.01, b[2] + gap + 0.01, b[3] + gap + 0.01, lv["floor_top"] - 0.01, 0.0),
                [box(b[0] + w, b[1] + w, b[2] - w, b[3] - w, lv["floor_top"] - 1, 1.0)])
    return frame


def build_base(p, feat, lv, openings):
    j = p["joint"]
    outer, inner = lv["outer"], lv["inner"]
    t = lv["front"]
    r = p["corner_radius"]
    shell = (cq.Workplane("XY", origin=((outer[0] + outer[2]) / 2, -(outer[1] + outer[3]) / 2, lv["back"]))
             .rect(outer[2] - outer[0], outer[3] - outer[1]).extrude(t - lv["back"])
             .edges("|Z").fillet(r).faces("<Z").edges().fillet(p["edge_fillet"]).val())
    cavity = rbox(inner[0], inner[1], inner[2], inner[3], lv["floor_top"], t + 1, p["board_gap"])
    w = j["rebate_width"]
    ring = cut(rbox(outer[0] - 1, outer[1] - 1, outer[2] + 1, outer[3] + 1, t - j["rebate_depth"], t + 1, r + 1),
               [rbox(outer[0] + w, outer[1] + w, outer[2] - w, outer[3] - w, t - j["rebate_depth"] - 1, t + 2, r - w)])
    key_pads, key_cuts, key_top = keyholes(p, lv)
    sc = p["screw"]
    h = feat["parts"]["hole"]
    boss = cyl(h["x"], h["y"], sc["base_boss_diameter"], lv["floor_top"] - 0.01, 0.0)
    pads = [cyl(x, y, d + 1.0, lv["floor_top"] - 0.01, 0.0) for x, y, d in p["supports"]["posts"]]
    csk_d = sc["head_diameter"] + 0.3
    csk_depth = (csk_d - sc["clearance_hole"]) / 2  # 90 degrees
    screw_hole = [cyl(h["x"], h["y"], sc["clearance_hole"], lv["back"] - 1, 0.01),
                  cone(h["x"], h["y"], csk_d, sc["clearance_hole"], lv["back"], lv["back"] + csk_depth),
                  cyl(h["x"], h["y"], csk_d, lv["back"] - 1, lv["back"] + 0.001)]
    base = cut(shell, [cavity, ring])
    base = fuse([base, ledge(p, feat, lv), boss] + pads + key_pads)
    base = cut(base, key_cuts + screw_hole + openings)
    k = p["keyholes"]
    for x, y in k["points"]:
        cy_ = y - k["slot"] / 2
        if abs(h["x"] - x) < (csk_d + k["pad"]) / 2 + p["min_wall"] and abs(h["y"] - cy_) < (csk_d + k["pad"]) / 2 + p["min_wall"]:
            sys.exit(f"case: the screw's head meets the keyhole at {x}, {y}")
    return base, {"keyhole_pad_top_z": key_top, "countersink_diameter": round(csk_d, 3)}


def build_lid(p, feat, lv, openings):
    j = p["joint"]
    outer, inner = lv["outer"], lv["inner"]
    t = lv["front"]
    r = p["corner_radius"]
    z_skirt = t - j["rebate_depth"] + j["gap"]
    shell = (cq.Workplane("XY", origin=((outer[0] + outer[2]) / 2, -(outer[1] + outer[3]) / 2, z_skirt))
             .rect(outer[2] - outer[0], outer[3] - outer[1]).extrude(lv["top"] - z_skirt)
             .edges("|Z").fillet(r).faces(">Z").edges().fillet(p["edge_fillet"]).val())
    w = j["rebate_width"] + j["gap"]
    skirt_inside = rbox(outer[0] + w, outer[1] + w, outer[2] - w, outer[3] - w, z_skirt - 1, t, r - w)
    cavity = rbox(inner[0], inner[1], inner[2], inner[3], t - 1, lv["ceiling"], p["board_gap"])
    lid = cut(shell, [skirt_inside, cavity])

    sc = p["screw"]
    h = feat["parts"]["hole"]
    boss = cyl(h["x"], h["y"], sc["lid_boss_diameter"], t, lv["ceiling"] + 0.01)
    pilot = sc["pilot"]
    pilot_hole = cyl(h["x"], h["y"], pilot["hole"], t - 0.01, t + pilot["depth"])
    if t + pilot["depth"] > lv["ceiling"] - p["min_wall"]:
        sys.exit("case: the screw's pilot hole comes within min_wall of the lid's face")
    su = p["supports"]
    posts = [cyl(x, y, d, t + su["post_gap"], lv["ceiling"] + 0.01) for x, y, d in su["posts"]]

    o = p["openings"]
    holes = []
    # The terminal's screws: one slot over its pins, through the lid.
    screws = g.terminal_screws(feat)
    ys = [y for _, y in screws]
    if max(ys) - min(ys) > 0.01:
        sys.exit("case: the terminal's screws aren't in a row along x")
    slot = o["terminal"]["screw_slot"]
    x0, x1 = min(x for x, _ in screws), max(x for x, _ in screws)
    holes.append(rbox(x0 - slot / 2, ys[0] - slot / 2, x1 + slot / 2, ys[0] + slot / 2, lv["ceiling"] - 0.5, lv["top"] + 1, slot / 2))
    # The button's pin hole and the LED's light pipe hole, straight over each part.
    for role in ("button", "status_led"):
        part = feat["parts"][role]
        d = o["button" if role == "button" else "led"]["diameter"]
        c = part["pads"]
        holes.append(cyl((c[0] + c[2]) / 2, (c[1] + c[3]) / 2, d, lv["ceiling"] - 0.5, lv["top"] + 1))

    lid = fuse([lid, boss] + posts)
    lid = cut(lid, [pilot_hole] + holes + openings)
    led = feat["parts"]["status_led"]
    led_top = t + lv["heights"].get(led["ref"], 0.0)
    info = {
        "terminal_slot": [round(x0 - slot / 2, 3), round(ys[0] - slot / 2, 3), round(x1 + slot / 2, 3), round(ys[0] + slot / 2, 3)],
        "light_pipe_length": round(lv["top"] - led_top - 0.5, 2),
        "led_top_z": round(led_top, 3),
    }
    return lid, info


def export(shape, stem):
    g.OUT.mkdir(parents=True, exist_ok=True)
    cq.exporters.export(shape, str(g.OUT / (stem + ".step")))
    cq.exporters.export(shape, str(g.OUT / (stem + ".stl")), tolerance=0.02, angularTolerance=0.15)


def export_stl(shape, path):
    Path(path).parent.mkdir(parents=True, exist_ok=True)
    cq.exporters.export(shape, str(path), tolerance=0.05, angularTolerance=0.3)


def check_walls(p):
    """Refuse parameters that would print a section thinner than min_wall."""
    j, k, sc = p["joint"], p["keyholes"], p["screw"]
    sections = {
        "wall (floor, lid top)": p["wall"],
        "side_wall": p["side_wall"],
        "the lid's skirt (rebate_width - gap)": j["rebate_width"] - j["gap"],
        "the base's lip (side_wall - rebate_width)": p["side_wall"] - j["rebate_width"],
        "the lid's boss round its pilot hole": (sc["lid_boss_diameter"] - sc["pilot"]["hole"]) / 2,
        "the base's boss round its screw": (sc["base_boss_diameter"] - sc["clearance_hole"]) / 2,
        "the keyholes' skin": k["skin"],
    }
    thin = [f"{n} {v:.2f}" for n, v in sections.items() if v < p["min_wall"] - 1e-9]
    if thin:
        sys.exit("case: thinner than min_wall {}: {}".format(p["min_wall"], ", ".join(thin)))


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.parse_args()
    p = g.params()
    feat = g.features()
    check_walls(p)
    pcb, parts = g.load_board(feat)
    thick = feat["board"]["thickness"]
    lv = g.levels(p, feat, g.measured_heights(parts, thick))
    below = g.lowest_pin(parts, thick)
    if below < lv["floor_top"] + p["min_clearance"]:
        sys.exit("case: pins stand {:.2f} mm below the board, the floor is {} mm under it".format(-below, p["standoff"]))

    openings, opening_names = wall_openings(p, feat, lv)
    base, base_info = build_base(p, feat, lv, openings)
    lid, lid_info = build_lid(p, feat, lv, openings)
    for name, part in (("base", base), ("lid", lid)):
        if not part.isValid():
            sys.exit(f"case: the {name} isn't a valid solid")
        loose = [sl for sl in part.Solids() if sl.Volume() < 1.0]
        if loose:
            b = loose[0].BoundingBox()
            sys.exit(f"case: the {name} has {len(loose)} loose sliver(s), the first at board x {b.xmin:.2f}-{b.xmax:.2f}, y {-b.ymax:.2f}-{-b.ymin:.2f}: two cuts "
                     "come closer than a printable wall")
        export(part, f"{g.NAME}-{name}")

    # The board's bodies and the plugs at home, for the renders.
    export_stl(pcb, g.BUILD / "pcb.stl")
    export_stl(fuse([s for _, s in parts]), g.BUILD / "components.stl")
    export_stl(fuse(list(g.plugs(p, feat, lv).values())), g.BUILD / "plugs.stl")

    o = lv["outer"]
    geometry = dict(lv, openings=opening_names, base=base_info, lid=lid_info, pins_below_board=below,
                    outside={"width": round(o[2] - o[0], 2), "height": round(o[3] - o[1], 2),
                             "depth": round(lv["top"] - lv["back"], 2),
                             "lid_height": round(lv["top"] - lv["front"], 2),
                             "base_depth": round(lv["front"] - lv["back"], 2)},
                    volume_cm3={"base": round(base.Volume() / 1000, 2), "lid": round(lid.Volume() / 1000, 2)})
    g.write_json(g.GEOMETRY, geometry)
    s = geometry["outside"]
    print("case: {} x {} x {} mm outside (base {} deep below the board's front, lid {} above it); lid's inner face "
          "{} mm above the board, set by {} ({} mm)".format(
              s["width"], s["height"], s["depth"], s["base_depth"], s["lid_height"],
              round(lv["ceiling"] - lv["front"], 2), lv["tallest"]["ref"], lv["tallest"]["height"]))
    for n in opening_names:
        print("  opening: " + n)
    print("  light pipe for the LED: about {} mm long".format(lid_info["light_pipe_length"]))
    print("  wrote case/{0}-base.step, .stl and case/{0}-lid.step, .stl ({1} + {2} cm3)".format(
        g.NAME, geometry["volume_cm3"]["base"], geometry["volume_cm3"]["lid"]))
    return 0


if __name__ == "__main__":
    sys.exit(main())
