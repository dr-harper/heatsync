#!/usr/bin/env python3
"""Build every sheet in design/ into kicad/, then run ERC on each.

    ./build.py          # generate + ERC all sheets
    ./build.py mcu      # just the mcu sheet

Needs KiCad installed (for its symbol libraries and kicad-cli) and the
kiutils package (pip install -r requirements.txt).
"""
import copy
import json
import math
import re
import subprocess
import sys
from pathlib import Path

import numpy as np

sys.path.insert(0, str(Path(__file__).parent / "tools"))
import kicad_gen  # noqa: E402
import pcb_gen    # noqa: E402

ROOT = Path(__file__).parent
DESIGN_DIR = ROOT / "design"
KICAD_DIR = ROOT / "kicad"


def find_kicad_cli():
    for candidate in [
        Path.home() / "Applications/KiCad/KiCad.app/Contents/MacOS/kicad-cli",
        Path("/Applications/KiCad/KiCad.app/Contents/MacOS/kicad-cli"),
        Path("/usr/bin/kicad-cli"),
    ]:
        if candidate.exists():
            return str(candidate)
    return "kicad-cli"  # hope it's on PATH


def build_sheet(name):
    design_path = DESIGN_DIR / f"{name}.json"
    design = json.loads(design_path.read_text())
    external_nets = design.get("external_nets", [])  # driven on another sheet, by design
    out_path = KICAD_DIR / f"{name}.kicad_sch"
    kicad_gen.run_sheet(str(design_path), str(out_path))
    print(f"  {name}: wrote {out_path.relative_to(ROOT)}")

    erc_path = KICAD_DIR / f"{name}.erc.json"
    cli = find_kicad_cli()
    subprocess.run(
        [cli, "sch", "erc", "--severity-all", "-o", str(erc_path), "--format", "json", str(out_path)],
        capture_output=True, text=True,
    )
    if not erc_path.exists():
        print(f"  {name}: ERC didn't produce a report — the schematic likely failed to load")
        return False

    pin_net = {}  # (ref, pin) -> net name, for resolving ERC items back to a net
    for net_name, pins in design["nets"].items():
        for ref, pin in pins:
            pin_net[(ref, pin)] = net_name

    def item_net(item_desc):
        m = re.search(r"Symbol (\S+) Pin (\S+) ", item_desc)
        return pin_net.get((m.group(1), m.group(2))) if m else None

    report = json.loads(erc_path.read_text())
    violations = [v for sheet in report["sheets"] for v in sheet["violations"]]

    # No blanket "pin not connected is fine" here: that rule hid an F3/F4
    # bias resistor with a floating end and a termination resistor that
    # could never connect. Unused pins are explicit no_connects instead.
    def is_expected(v):
        text = v["description"] + " ".join(i["description"] for i in v["items"])
        # Per-sheet ERC runs without a project, so it can't see the project's
        # own footprint library; the PCB build loads (and so checks) those.
        if v["type"] == "footprint_link_issues" and "'HeatSync'" in v["description"]:
            return True
        if any(net in text for net in external_nets):
            return True
        return any(item_net(i["description"]) in external_nets for i in v["items"])

    unexpected = [v for v in violations if not is_expected(v)]
    print(f"  {name}: {len(violations)} ERC notice(s) ({len(unexpected)} unexpected)")
    for v in unexpected:
        print(f"    ! {v['type']}: {v['description']} — {[i['description'] for i in v['items']]}")
    return not unexpected


SHEET_ORDER = ["mcu", "power", "rs485_f1f2"]


def build_board():
    paths = [DESIGN_DIR / f"{n}.json" for n in SHEET_ORDER]
    out_path = KICAD_DIR / "board.kicad_sch"
    kicad_gen.run_combined([str(p) for p in paths], str(out_path))
    print(f"  board: wrote {out_path.relative_to(ROOT)}")

    erc_path = KICAD_DIR / "board.erc.json"
    cli = find_kicad_cli()
    subprocess.run(
        [cli, "sch", "erc", "--severity-all", "-o", str(erc_path), "--format", "json", str(out_path)],
        capture_output=True, text=True,
    )
    if not erc_path.exists():
        print("  board: ERC didn't produce a report — the schematic likely failed to load")
        return False

    def is_expected(v):
        if v["type"] == "pin_to_pin":
            # Every sheet carries its own PWR_FLAG on +3V3/GND for
            # standalone-sheet ERC; once merged, several land on the
            # same real net and "flag tied to flag" is textbook benign.
            refs = [i["description"].split()[1] for i in v["items"]]
            return all(r.startswith("#FLG") for r in refs)
        return False

    report = json.loads(erc_path.read_text())
    violations = [v for sheet in report["sheets"] for v in sheet["violations"]]
    unexpected = [v for v in violations if not is_expected(v)]
    print(f"  board: {len(violations)} ERC notice(s) ({len(unexpected)} unexpected — every cross-sheet net should now be driven)")
    for v in unexpected:
        print(f"    ! {v['type']}: {v['description']} — {[i['description'] for i in v['items']]}")
    return not unexpected


# Track widths by net (mm); anything unlisted gets the 0.2mm signal default.
# Fine-pitch pads can't take a wide trace straight off them, so each
# connection falls back to narrower widths before giving up.
NET_WIDTH = {"VIN": 0.5, "V1_RAIL": 0.5, "V2_IN": 0.5, "VBUS": 0.5, "SW_NODE": 0.5, "BUCK_OUT": 0.4, "+5V": 0.4,
             "+3V3": 0.4}
POUR_NET = "GND"       # logic ground: a pour on both layers, every SMD pad stitched down with a via
SIGNAL_WIDTH = 0.2
CLEARANCE = 0.15
PRO_RULES = {
    "min_clearance": CLEARANCE, "min_connection": 0.15, "min_copper_edge_clearance": 0.3,
    "min_hole_clearance": 0.25, "min_hole_to_hole": 0.25, "min_microvia_diameter": 0.2,
    "min_microvia_drill": 0.1, "min_silk_clearance": 0.0,
    # Fine-pitch ground pads (USB-C, SOT-583) only fit one
    # thermal spoke; every SMD ground pad also has its own via to the B.Cu
    # pour, so one spoke is not the only connection.
    "min_resolved_spokes": 1, "min_text_height": 0.8,
    "min_text_thickness": 0.08,
    # 0.2mm, not KiCad's generic 0.3mm: Espressif's own WROOM-1 footprint
    # has 0.2mm thermal vias under the module. JLCPCB drills 0.2mm.
    "min_through_hole_diameter": 0.3,
    "min_track_width": 0.15, "min_via_annular_width": 0.1, "min_via_diameter": 0.5,
    "solder_mask_to_copper_clearance": 0.0,
}


def write_project(path):
    pro = {
        "board": {"design_settings": {"rules": PRO_RULES}},
        "net_settings": {"classes": [{
            "name": "Default", "clearance": CLEARANCE, "track_width": SIGNAL_WIDTH,
            "via_diameter": pcb_gen.RasterRouter.VIA_SIZE, "via_drill": pcb_gen.RasterRouter.VIA_DRILL,
            "diff_pair_gap": 0.25, "diff_pair_via_gap": 0.25, "diff_pair_width": 0.2,
            "microvia_diameter": 0.3, "microvia_drill": 0.1, "priority": 2147483647,
            "wire_width": 6, "bus_width": 12, "line_style": 0,
            "pcb_color": "rgba(0, 0, 0, 0.000)", "schematic_color": "rgba(0, 0, 0, 0.000)",
        }], "meta": {"version": 4}},
        "meta": {"filename": path.name, "version": 3},
    }
    path.write_text(json.dumps(pro, indent=2) + "\n")


def _layout():
    return json.loads((DESIGN_DIR / "layout.json").read_text())


def _place_all(parts, nets, layout):
    W, H = layout["board"]["width"], layout["board"]["height"]
    pb = pcb_gen.PcbBuilder()
    pb.outline(W, H)
    by_key = {}
    for p in parts:
        if not p.get("footprint"):
            continue  # #FLG* — schematic-only
        key = f'{SHEET_ORDER[p["_sheet"]]}:{p["_local"]}'
        if key not in layout["parts"]:
            raise SystemExit(f"layout.json has no position for {key} ({p['ref']})")
        x, y, rot = layout["parts"][key]
        pb.place(p["ref"], p["footprint"], p["value"], x, y, rot,
                 description=p.get("description"), dnp=p.get("dnp", False))
        by_key[key] = p["ref"]
    for name, pins in nets.items():
        real = [(r, n) for r, n in pins if r in pb.inst]
        if len(real) >= 2 or (name == POUR_NET and real):
            pb.net(name, real)
    return pb, by_key, W, H


def _raster(pb, by_key, layout, W, H):
    rt = pcb_gen.RasterRouter(pb, W, H, clearance=CLEARANCE)
    # No F.Cu under the WROOM module's body (its own pads overwrite this).
    wroom = pb.inst[by_key["mcu:U1"]]
    rt.keepout(wroom.position.X - 7.8, 0, wroom.position.X + 7.8, wroom.position.Y + 12.3, layers=("F.Cu",))
    # Solder-mask openings drawn as footprint graphics (a solder jumper's
    # gap) expose whatever copper runs beneath them: keep tracks out.
    for fp in pb.inst.values():
        a = fp.position.angle or 0
        for g in fp.graphicItems:
            if getattr(g, "layer", None) != "F.Mask" or not hasattr(g, "start") or not hasattr(g, "end"):
                continue
            pts = [pcb_gen.rotate(x, y, a) for x in (g.start.X, g.end.X) for y in (g.start.Y, g.end.Y)]
            xs = [fp.position.X + x for x, _ in pts]
            ys = [fp.position.Y + y for _, y in pts]
            rt.keepout(min(xs) - 0.3, min(ys) - 0.3, max(xs) + 0.3, max(ys) + 0.3, layers=("F.Cu",))
    pin_net = {(r, p): name for name, pins in pb.net_pins.items() for r, p in pins}
    for ref in pb.inst:
        for g in pb.pad_geoms(ref):
            name = pin_net.get((ref, g["number"]))
            rt.add_pad(g, pb.num(name) if name else 0)
    return rt


def _pad_mask(rt, geoms):
    """Exactly the cells of these pads (from the router's own pad-ID
    raster), so "reached the tree" always means "touched real copper"."""
    pids = [rt.pid_of[(round(g["x"], 4), round(g["y"], 4), g["number"], id(g["pad"]))]
            for g in geoms if g["type"] != "np_thru_hole"]
    return {L: np.isin(rt.pad_id[L], pids) for L in pcb_gen.LAYERS}


def _route_all(pb, rt, order):
    failed = []
    gnd = pb.num(POUR_NET)
    dist = rt.distances(gnd)
    for ref, pad_num in pb.net_pins.get(POUR_NET, []):
        geoms = pb.pad_geoms(ref, pad_num)
        if any(g["type"] == "thru_hole" for g in geoms):
            continue  # already on both layers — the pour takes it directly
        g = geoms[0]
        if not rt.via_stub(gnd, (g["x"], g["y"]), dist):
            failed.append((POUR_NET, ref, pad_num))

    for name in order:
        n = pb.num(name)
        pins = pb.net_pins[name]
        dist = rt.distances(n)
        geoms = {pin: pb.pad_geoms(*pin) for pin in pins}
        tree = _pad_mask(rt, geoms[pins[0]])
        done = [pins[0]]
        todo = list(pins[1:])
        while todo:
            centres = [(geoms[p][0]["x"], geoms[p][0]["y"]) for p in done]
            todo.sort(key=lambda p: min(math.hypot(geoms[p][0]["x"] - x, geoms[p][0]["y"] - y) for x, y in centres))
            pin = todo.pop(0)
            g = geoms[pin][0]
            before = {L: rt.owner[L] == n for L in pcb_gen.LAYERS}
            ok = False
            for w in sorted({NET_WIDTH.get(name, SIGNAL_WIDTH), 0.25, SIGNAL_WIDTH}, reverse=True):
                if w > NET_WIDTH.get(name, SIGNAL_WIDTH):
                    continue
                if rt.route(n, (g["x"], g["y"]), tree, dist, w):
                    ok = True
                    break
            if not ok:
                failed.append((name, *pin))
                continue
            pm = _pad_mask(rt, geoms[pin])
            for L in pcb_gen.LAYERS:
                tree[L] |= ((rt.owner[L] == n) & ~before[L]) | pm[L]
            done.append(pin)
    return failed


def build_pcb():
    paths = [DESIGN_DIR / f"{n}.json" for n in SHEET_ORDER]
    parts, nets, _ = kicad_gen.combine_designs([str(p) for p in paths])
    layout = _layout()

    probe, by_key, W, H = _place_all(parts, nets, layout)
    routable = [n for n, pins in probe.net_pins.items() if n != POUR_NET and len(pins) >= 2]

    def span(name):
        xs = [g["x"] for r, p in probe.net_pins[name] for g in probe.pad_geoms(r, p)]
        ys = [g["y"] for r, p in probe.net_pins[name] for g in probe.pad_geoms(r, p)]
        return (max(xs) - min(xs)) + (max(ys) - min(ys))

    # Wide power nets first (they need the room), then signals shortest-first.
    order = sorted([n for n in routable if n in NET_WIDTH], key=span) + \
        sorted([n for n in routable if n not in NET_WIDTH], key=span)

    # A clean route can still leave a ground pad in a pour island: every GND
    # pad is stitched to the pour before signals route, and later tracks can
    # fence a patch of pour off on both layers. Only DRC on the filled board
    # sees that, so a route only counts once DRC agrees; otherwise rotate the
    # signal order and route again.
    best = None
    for attempt in range(1, 13):
        pb, by_key, W, H = _place_all(parts, nets, layout)
        rt = _raster(pb, by_key, layout, W, H)
        failed = _route_all(pb, rt, order)
        if failed:
            print(f"  pcb: attempt {attempt}: {len(failed)} connection(s) unrouted")
            if best is None or (len(failed), 0) < best[0]:
                best = ((len(failed), 0), pb, failed)
            bad = list(dict.fromkeys(f[0] for f in failed if f[0] != POUR_NET))
            order = bad + [n for n in order if n not in bad]  # rip up, retry with the stuck nets routed first
            continue
        errors, unconnected, counts = _finish(pb, layout, W, H)
        print(f"  pcb: attempt {attempt}: routed; DRC {len(errors)} error(s), {len(unconnected)} unconnected")
        if best is None or (0, len(errors) + len(unconnected)) < best[0]:
            best = ((0, len(errors) + len(unconnected)), pb, failed)
        if not errors and not unconnected:
            break
        signals = [n for n in order if n not in NET_WIDTH]
        order = [n for n in order if n in NET_WIDTH] + signals[1:] + signals[:1]

    _, pb, failed = best
    for name, ref, pad in failed:
        print(f"    ! no route: {name} {ref}.{pad}")
    errors, unconnected, counts = _finish(pb, layout, W, H)
    print(f"  pcb: wrote {(KICAD_DIR / 'board.kicad_pcb').relative_to(ROOT)}")
    warnings = sum(counts.values()) - len(errors)
    print(f"  pcb: DRC {len(errors)} error(s), {warnings} warning(s), {len(unconnected)} unconnected")
    for t, c in sorted(counts.items(), key=lambda kv: -kv[1]):
        print(f"    {c:4} {t}")
    return not errors and not unconnected and not failed


def _finish(pb, layout, W, H):
    """Pour, label, write and DRC one routed board; returns (errors,
    unconnected, violation counts by type)."""
    pb = copy.deepcopy(pb)
    for L in pcb_gen.LAYERS:
        pb.zone(POUR_NET, L, 0.3, 0.3, W - 0.3, H - 0.3)
    for s, x, y, size, angle, *layer in layout.get("labels", {}).get("text", []):
        pb.text(x, y, s, size, angle, *layer)
    pb.trim_offboard_silk(W, H)
    out_path = KICAD_DIR / "board.kicad_pcb"
    pb.write(str(out_path))
    write_project(KICAD_DIR / "board.kicad_pro")
    drc_path = KICAD_DIR / "board.drc.json"
    drc_path.unlink(missing_ok=True)
    subprocess.run([find_kicad_cli(), "pcb", "drc", "--refill-zones", "--save-board", "--severity-all",
                    "-o", str(drc_path), "--format", "json", str(out_path)], capture_output=True, text=True)
    if not drc_path.exists():
        print("  pcb: DRC didn't produce a report — the board likely failed to load")
        return [{"type": "drc_failed"}], [], {"drc_failed": 1}
    report = json.loads(drc_path.read_text())
    violations = report.get("violations", [])
    counts = {}
    for v in violations:
        counts[v["type"]] = counts.get(v["type"], 0) + 1
    return [v for v in violations if v["severity"] == "error"], report.get("unconnected_items", []), counts


def build_fab():
    """Gerbers, drill, and JLCPCB-format BOM + pick-and-place from the
    routed board. Run `build.py pcb` first."""
    import csv
    board = KICAD_DIR / "board.kicad_pcb"
    out = ROOT / "fab"
    gerbers = out / "gerbers"
    gerbers.mkdir(parents=True, exist_ok=True)
    cli = find_kicad_cli()
    layers = "F.Cu,B.Cu,F.Paste,F.SilkS,B.SilkS,F.Mask,B.Mask,Edge.Cuts"
    for cmd in (["pcb", "export", "gerbers", "--layers", layers, "--no-protel-ext", "-o", str(gerbers) + "/", str(board)],
                ["pcb", "export", "drill", "--format", "excellon", "--excellon-separate-th",
                 "--generate-map", "--map-format", "gerberx2", "-o", str(gerbers) + "/", str(board)],
                ["pcb", "export", "pos", "--format", "csv", "--units", "mm", "--side", "front",
                 "--exclude-dnp", "-o", str(out / "pos-kicad.csv"), str(board)]):
        r = subprocess.run([cli] + cmd, capture_output=True, text=True)
        if r.returncode != 0:
            print(f"  fab: {' '.join(cmd[:3])} failed: {r.stdout}{r.stderr}")
            return False

    # What JLCPCB assembles: every fitted part with an LCSC number. A fitted
    # part without one is a mistake, unless it is board-only (a solder
    # jumper, a mounting hole), which JLCPCB must not try to source.
    paths = [DESIGN_DIR / f"{n}.json" for n in SHEET_ORDER]
    parts, _, _ = kicad_gen.combine_designs([str(p) for p in paths])
    assembled = {p["ref"]: p for p in parts
                 if p.get("footprint") and not p.get("dnp") and not p.get("board_only") and not p["ref"].startswith("#")}
    unsourced = sorted((r for r, p in assembled.items() if not p.get("lcsc")), key=pcb_gen.natural_key)
    if unsourced:
        print(f"  fab: no LCSC part for {', '.join(unsourced)} — give each an \"lcsc\" or mark it board_only")
        return False

    # JLCPCB places each part by its own footprint's origin and 0°, which
    # differ from KiCad's for some packages; tools/jlc_check.py measured
    # them (JLCPCB pad = rotate(our pad, r) + t). Its origin sits at our
    # local rotate(-t, -r); KiCad's position file has y pointing up.
    corrections = json.loads((DESIGN_DIR / "jlc_cpl.json").read_text())["corrections"]
    with open(out / "pos-kicad.csv") as f, open(out / "cpl-jlcpcb.csv", "w", newline="") as g:
        w = csv.writer(g)
        w.writerow(["Designator", "Mid X", "Mid Y", "Layer", "Rotation"])
        placed = set()
        for row in csv.DictReader(f):
            ref = row["Ref"]
            if ref not in assembled:
                continue
            x, y, rot = float(row["PosX"]), -float(row["PosY"]), float(row["Rot"]) % 360
            c = corrections.get(assembled[ref]["lcsc"])
            if c:
                r, (tx, ty) = c["rotation"], c["offset"]
                lx, ly = pcb_gen.rotate(-tx, -ty, -r)
                dx, dy = pcb_gen.rotate(lx, ly, rot)
                x, y, rot = x + dx, y + dy, (rot - r) % 360
            w.writerow([ref, f"{x:.3f}mm", f"{-y:.3f}mm", "Top" if row["Side"] == "top" else "Bottom", f"{rot:.0f}"])
            placed.add(ref)
    (out / "pos-kicad.csv").unlink()
    missing = sorted(set(assembled) - placed, key=pcb_gen.natural_key)
    if missing:
        print(f"  fab: {', '.join(missing)} missing from KiCad's position file")
        return False

    groups = {}
    for p in assembled.values():
        key = (p["value"], p["footprint"].split(":", 1)[1], p.get("mpn", ""), p["lcsc"])
        groups.setdefault(key, []).append(p["ref"])
    with open(out / "bom-jlcpcb.csv", "w", newline="") as g:
        w = csv.writer(g)
        w.writerow(["Comment", "Designator", "Footprint", "MPN", "LCSC Part #"])
        for (value, fpname, mpn, lcsc), refs in sorted(groups.items(), key=lambda kv: pcb_gen.natural_key(kv[1][0])):
            w.writerow([value, ",".join(sorted(refs, key=pcb_gen.natural_key)), fpname, mpn, lcsc])

    import zipfile
    with zipfile.ZipFile(out / "gerbers.zip", "w", zipfile.ZIP_DEFLATED) as z:
        for fpath in sorted(gerbers.iterdir()):
            z.write(fpath, fpath.name)
    print(f"  fab: wrote {out.relative_to(ROOT)}/ — gerbers.zip ({len(list(gerbers.iterdir()))} files), "
          f"bom-jlcpcb.csv ({sum(len(r) for r in groups.values())} parts, {len(groups)} lines), cpl-jlcpcb.csv")
    return True


def main():
    sheets = list(SHEET_ORDER)
    args = sys.argv[1:] or [*sheets, "board", "pcb", "fab"]
    KICAD_DIR.mkdir(exist_ok=True)
    ok = True
    for name in args:
        if name == "pcb":
            ok = build_pcb() and ok
        elif name == "fab":
            ok = build_fab() and ok
        elif name == "board":
            ok = build_board() and ok
        else:
            ok = build_sheet(name) and ok
    sys.exit(0 if ok else 1)


if __name__ == "__main__":
    main()
