"""Design JSON + layout -> routed .kicad_pcb.

Footprints come from the KiCad libraries on this machine. Routing is a
raster maze router: every pad, track, via and keep-out is drawn into a
0.05mm occupancy raster per copper layer, and a candidate trace position
is legal only if the exact distance (scipy's Euclidean distance
transform) from it to the nearest other-net copper is at least half its
width plus the clearance. A* runs over a 0.2mm node grid on top of that,
on both layers, with vias where both layers have room for one.
"""
import copy
import heapq
import math
import os
import re
import uuid as uuidlib

import numpy as np
from scipy.ndimage import distance_transform_edt

from kiutils.board import Board, Net, Segment, Via, GrRect, GrText, GrLine
from kiutils.footprint import Footprint, Model, Coordinate
from kiutils.items.common import Position, Effects, Font, Stroke, Justify
from kiutils.items.fpitems import FpText
from kiutils.items.zones import Zone, ZonePolygon, FillSettings, Hatch

LAYERS = ("F.Cu", "B.Cu")
KEEPOUT = -1  # owner value for copper no net may come near


def _find_kicad_footprints_dir():
    env = os.environ.get("KICAD_FOOTPRINTS_DIR")
    if env:
        return env
    for c in [
        os.path.expanduser("~/Applications/KiCad/KiCad.app/Contents/SharedSupport/footprints"),
        "/Applications/KiCad/KiCad.app/Contents/SharedSupport/footprints",
        "/usr/share/kicad/footprints",
        "/usr/local/share/kicad/footprints",
    ]:
        if os.path.isdir(c):
            return c
    raise RuntimeError("Can't find KiCad's footprint library directory. Set KICAD_FOOTPRINTS_DIR.")


FP_DIR = _find_kicad_footprints_dir()
# The project's own footprints (parts KiCad's library doesn't carry, drawn
# from the exact LCSC part JLCPCB will place) win over KiCad's.
LOCAL_FP_DIR = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "footprints")
_fp_cache = {}


def load_footprint(fp_ref):
    if fp_ref not in _fp_cache:
        libname, fpname = fp_ref.split(":", 1)
        base = LOCAL_FP_DIR if os.path.isdir(f"{LOCAL_FP_DIR}/{libname}.pretty") else FP_DIR
        fp = Footprint.from_file(f"{base}/{libname}.pretty/{fpname}.kicad_mod")
        fp.libraryNickname = libname
        _fp_cache[fp_ref] = fp
    return _fp_cache[fp_ref]


def rotate(x, y, deg):
    """KiCad's convention: positive angle = counter-clockwise on screen,
    with y pointing down."""
    t = math.radians(deg)
    c, s = math.cos(t), math.sin(t)
    return x * c + y * s, -x * s + y * c


def footprint_bbox(fp, rot=0):
    xs, ys = [], []
    for g in fp.graphicItems:
        layer = getattr(g, "layer", None)
        if not layer or "CrtYd" not in layer:
            continue
        if hasattr(g, "center"):  # a circle: its extent, which rotation doesn't change
            rad = math.hypot(g.end.X - g.center.X, g.end.Y - g.center.Y)
            cx, cy = rotate(g.center.X, g.center.Y, rot)
            xs += [cx - rad, cx + rad]
            ys += [cy - rad, cy + rad]
            continue
        for p in getattr(g, "coordinates", None) or [g.start, g.end]:
            x, y = rotate(p.X, p.Y, rot)
            xs.append(x)
            ys.append(y)
    if not xs:
        for p in fp.pads:
            for dx in (-p.size.X / 2, p.size.X / 2):
                for dy in (-p.size.Y / 2, p.size.Y / 2):
                    x, y = rotate(p.position.X + dx, p.position.Y + dy, rot)
                    xs.append(x)
                    ys.append(y)
    return min(xs), min(ys), max(xs), max(ys)


# 3D models for renders only: copper never depends on these. Footprints
# whose own model KiCad doesn't ship (the USB-C), or that we drew from
# JLCPCB's data and so have none, borrow the closest part KiCad does have,
# positioned on the same pins and facing the same way.
#   footprint name: (model under ${KICAD10_3DMODEL_DIR}, offset mm with y up, z rotation, xy scale)
JLC_MIN_DRILL = 0.3  # mm, JLCPCB 1-2 layer boards

MODEL_STANDINS = {
    "USB_C_Receptacle_HRO_TYPE-C-31-M-12":
        ("Connector_USB.3dshapes/USB_C_Receptacle_GCT_USB4105-xx-A_16P_TopMnt_Horizontal.step", (0, 0, 0), 0, 1),
    "FNR4030": ("Inductor_SMD.3dshapes/L_Changjiang_FNR4030S.step", (0, 0, 0), 0, 1),
    "WS2812C-2020": ("LED_SMD.3dshapes/LED_WS2812B-Mini_PLCC4_3.5x3.5mm.step", (0, 0, 0), 0, 2.0 / 3.46),
    # JST PH side-entry: same 2 mm housing, mouth towards +y like HY2.0's
    # (checked with a straight-on render of the board edge), fronts lined up
    "HY2.0-4P-WT_SMD_Horizontal":
        ("Connector_JST.3dshapes/JST_PH_S4B-PH-K_1x04_P2.00mm_Horizontal.step", (-3, 0.87, 0), 0, 1),
    # Phoenix PT 3.5mm: turned so its wire openings face XY350V's (-y), on its pins
    "XY350V-3.5-4P":
        ("TerminalBlock_Phoenix.3dshapes/TerminalBlock_Phoenix_PT-1,5-4-3.5-H_1x04_P3.50mm_Horizontal.step", (5.25, -0.7, 0), 180, 1),
}


class PcbBuilder:
    def __init__(self):
        self.board = Board.create_new()
        self.board.footprints = []
        self.board.traceItems = []
        self.board.graphicItems = []
        self.board.zones = []
        self.board.nets = [Net(number=0, name="")]
        self.inst = {}          # ref -> Footprint (placed)
        self.net_number = {}    # name -> number
        self.net_pins = {}      # name -> [(ref, pad_number)]

    def num(self, name):
        if name not in self.net_number:
            self.net_number[name] = len(self.net_number) + 1
            self.board.nets.append(Net(number=self.net_number[name], name=name))
        return self.net_number[name]

    def place(self, ref, fp_ref, value, x, y, rot=0, description=None, dnp=False):
        fp = copy.deepcopy(load_footprint(fp_ref))
        fp.position = Position(X=x, Y=y, angle=rot)
        standin = MODEL_STANDINS.get(fp_ref.split(":", 1)[1])
        if standin:
            path, (ox, oy, oz), rz, sc = standin
            fp.models = [Model(path="${KICAD10_3DMODEL_DIR}/" + path, pos=Coordinate(ox, oy, oz),
                               scale=Coordinate(sc, sc, 1), rotate=Coordinate(0, 0, rz))]
        # In a .kicad_pcb (unlike a .kicad_mod) pad and text angles are
        # absolute, so they pick up the footprint's own rotation.
        for pad in fp.pads:
            pad.position.angle = ((pad.position.angle or 0) + rot) % 360
            # JLCPCB's 2-layer process drills 0.3mm at the smallest; KiCad's
            # ESP32 module footprint carries 0.2mm thermal vias in 0.6mm pads
            drill = getattr(pad, "drill", None)
            if drill is not None and not drill.oval and drill.diameter and drill.diameter < JLC_MIN_DRILL:
                drill.diameter = JLC_MIN_DRILL
        for g in fp.graphicItems:
            if isinstance(g, FpText):
                g.position.angle = ((g.position.angle or 0) + rot) % 360
                if g.type == "reference":
                    g.text = ref
                    g.layer = "F.Fab"   # refdes on the fab drawing, not crowding the silkscreen
                elif g.type == "value":
                    g.text = value
        fp.properties["Reference"] = ref
        fp.properties["Value"] = value
        if description:
            fp.properties["Description"] = description
        if dnp:
            fp.attributes.excludeFromBom = True
            fp.attributes.excludeFromPosFiles = True
        fp.tstamp = str(uuidlib.uuid4())
        self.board.footprints.append(fp)
        self.inst[ref] = fp
        return fp

    def rot_of(self, ref):
        return self.inst[ref].position.angle or 0

    def bbox_abs(self, ref):
        fp = self.inst[ref]
        x0, y0, x1, y1 = footprint_bbox(fp, self.rot_of(ref))
        return fp.position.X + x0, fp.position.Y + y0, fp.position.X + x1, fp.position.Y + y1

    def pad_geoms(self, ref, pad_num=None):
        """Absolute geometry of a footprint's pads (all, or one number):
        dicts of x, y, w, h (axis-aligned after rotation), shape, type,
        drill, layers, number."""
        fp = self.inst[ref]
        rot = self.rot_of(ref)
        out = []
        for p in fp.pads:
            if pad_num is not None and p.number != pad_num:
                continue
            dx, dy = rotate(p.position.X, p.position.Y, rot)
            w, h = p.size.X, p.size.Y
            if p.shape == "custom" and p.customPadPrimitives:
                # e.g. a solder jumper's rounded half-pads: the anchor
                # `size` is only part of the copper.
                pxs, pys = [], []
                for prim in p.customPadPrimitives:
                    if hasattr(prim, "center") and getattr(prim, "end", None) is not None:
                        r = math.hypot(prim.end.X - prim.center.X, prim.end.Y - prim.center.Y)
                        pxs += [prim.center.X - r, prim.center.X + r]
                        pys += [prim.center.Y - r, prim.center.Y + r]
                    for c in getattr(prim, "coordinates", None) or []:
                        pxs.append(c.X)
                        pys.append(c.Y)
                if pxs:
                    w = max(w, 2 * max(abs(v) for v in pxs))
                    h = max(h, 2 * max(abs(v) for v in pys))
            if round(p.position.angle or 0) % 180 == 90:
                w, h = h, w
            drill = getattr(p.drill, "diameter", None) if p.drill else None
            out.append(dict(x=fp.position.X + dx, y=fp.position.Y + dy, w=w, h=h, shape=p.shape,
                            type=p.type, drill=drill, number=p.number, pad=p,
                            layers=LAYERS if p.type in ("thru_hole", "np_thru_hole") else ("F.Cu",)))
        return out

    def net(self, name, pins):
        self.net_pins.setdefault(name, []).extend(tuple(p) for p in pins)

    def assign_nets(self):
        for name, pins in self.net_pins.items():
            n = self.num(name)
            for ref, pad_num in pins:
                for g in self.pad_geoms(ref, pad_num):
                    g["pad"].net = Net(number=n, name=name)

    def segment(self, x1, y1, x2, y2, net, layer, width):
        if abs(x1 - x2) < 1e-6 and abs(y1 - y2) < 1e-6:
            return
        self.board.traceItems.append(Segment(
            start=Position(X=round(x1, 4), Y=round(y1, 4)), end=Position(X=round(x2, 4), Y=round(y2, 4)),
            width=width, layer=layer, net=net, tstamp=str(uuidlib.uuid4())))

    def via(self, x, y, net, size, drill):
        # No `type=`: a plain through-via has no type keyword in a real
        # KiCad file, and kiutils writing "through" makes one kicad-cli's
        # own parser rejects.
        self.board.traceItems.append(Via(
            position=Position(X=round(x, 4), Y=round(y, 4)), size=size, drill=drill,
            layers=list(LAYERS), net=net, tstamp=str(uuidlib.uuid4())))

    def outline(self, w, h):
        self.board.graphicItems.append(GrRect(
            start=Position(X=0, Y=0), end=Position(X=w, Y=h), layer="Edge.Cuts", width=0.1,
            tstamp=str(uuidlib.uuid4())))

    def text(self, x, y, s, size=1.0, angle=0, layer="F.SilkS"):
        self.board.graphicItems.append(GrText(
            text=s, position=Position(X=x, Y=y, angle=angle), layer=layer,
            # JLCPCB prints silkscreen strokes down to 0.153mm; thinner ones break up
            effects=Effects(font=Font(height=size, width=size, thickness=max(0.16, round(size * 0.15, 3))),
                            justify=Justify(mirror=layer.startswith("B."))),
            tstamp=str(uuidlib.uuid4())))

    def line(self, x1, y1, x2, y2, layer="F.SilkS", width=0.15):
        self.board.graphicItems.append(GrLine(
            start=Position(X=x1, Y=y1), end=Position(X=x2, Y=y2), layer=layer, width=width,
            tstamp=str(uuidlib.uuid4())))

    def zone(self, net_name, layer, x0, y0, x1, y1, clearance=0.25):
        self.zone_poly(net_name, layer, [(x0, y0), (x1, y0), (x1, y1), (x0, y1)], clearance)

    def zone_poly(self, net_name, layer, pts, clearance=0.25):
        self.board.zones.append(Zone(
            net=self.num(net_name), netName=net_name, layers=[layer], tstamp=str(uuidlib.uuid4()),
            hatch=Hatch(style="edge", pitch=0.5), clearance=clearance, minThickness=0.25,
            fillSettings=FillSettings(yes=True, thermalGap=0.3, thermalBridgeWidth=0.4),
            polygons=[ZonePolygon(coordinates=[Position(X=x, Y=y) for x, y in pts])]))

    def trim_offboard_silk(self, w, h, margin=0.15):
        for fp in self.inst.values():
            a = fp.position.angle or 0
            keep = []
            for g in fp.graphicItems:
                layer = getattr(g, "layer", "") or ""
                if "SilkS" in layer and not isinstance(g, FpText):
                    pts = getattr(g, "coordinates", None) or [getattr(g, "start", None), getattr(g, "end", None)]
                    pts = [p for p in pts if p is not None]
                    absol = [(fp.position.X + rotate(p.X, p.Y, a)[0], fp.position.Y + rotate(p.X, p.Y, a)[1]) for p in pts]
                    if any(not (margin <= x <= w - margin and margin <= y <= h - margin) for x, y in absol):
                        continue
                keep.append(g)
            fp.graphicItems = keep

    def write(self, path):
        self.assign_nets()
        self.board.to_file(path)
        # kiutils' SetupData has no field for this; fine-pitch footprints
        # (USB-C, SOT-583) legitimately have mask webs too thin to keep.
        with open(path) as f:
            text = f.read()
        text = text.replace("(setup", "(setup\n    (allow_soldermask_bridges_in_footprints yes)", 1)
        # kiutils writes footprint properties with no position or layer,
        # which KiCad then drops at the part's centre on the silkscreen —
        # every refdes printed on top of its own part. References go to the
        # fab (assembly) layer; everything else is hidden there too.
        fab = '(at 0 0 0) (layer "F.Fab") {hide}(effects (font (size 0.5 0.5) (thickness 0.08)))'
        text = re.sub(r'\(property "Reference" "([^"]*)"\)',
                      lambda m: f'(property "Reference" "{m.group(1)}" {fab.format(hide="")})', text)
        text = re.sub(r'\(property "([^"]*)" "([^"]*)"\)',
                      lambda m: f'(property "{m.group(1)}" "{m.group(2)}" {fab.format(hide="(hide yes) ")})', text)
        with open(path, "w") as f:
            f.write(text)


class RasterRouter:
    RES = 0.05      # mm per raster cell
    STEP = 4        # raster cells per routing node -> 0.2mm grid
    VIA_SIZE, VIA_DRILL = 0.6, 0.3
    VIA_COST = 12   # node-steps' worth, so layer swaps aren't free
    HOLE_CLEARANCE = 0.25
    VIA_PITCH = 0.9  # min centre spacing between any two vias (hole-to-hole + margin)

    def __init__(self, builder, width, height, clearance=0.15, edge=0.4):
        self.b = builder
        self.c = clearance
        self.nx = int(round(width / self.RES)) + 1
        self.ny = int(round(height / self.RES)) + 1
        self.owner = {L: np.zeros((self.ny, self.nx), np.int32) for L in LAYERS}
        self.is_pad = {L: np.zeros((self.ny, self.nx), bool) for L in LAYERS}
        self.pad_id = {L: np.full((self.ny, self.nx), -1, np.int32) for L in LAYERS}
        self.pad_centre = []   # pad_id -> (x, y, smaller side)
        self.pid_of = {}
        self.vias = []         # (x, y, net)
        e = int(math.ceil(edge / self.RES))
        for L in LAYERS:
            o = self.owner[L]
            o[:e, :] = o[-e:, :] = o[:, :e] = o[:, -e:] = KEEPOUT
        self.xs = np.arange(self.nx) * self.RES
        self.ys = np.arange(self.ny) * self.RES

    # ---- rasterisation -------------------------------------------------
    def _window(self, x0, y0, x1, y1):
        c0 = max(0, int(math.floor(x0 / self.RES)))
        c1 = min(self.nx, int(math.ceil(x1 / self.RES)) + 1)
        r0 = max(0, int(math.floor(y0 / self.RES)))
        r1 = min(self.ny, int(math.ceil(y1 / self.RES)) + 1)
        return r0, r1, c0, c1

    def fill_rect(self, L, x0, y0, x1, y1, val, pad=False, pid=-1):
        r0, r1, c0, c1 = self._window(x0, y0, x1, y1)
        X = self.xs[c0:c1][None, :]
        Y = self.ys[r0:r1][:, None]
        m = (X >= x0) & (X <= x1) & (Y >= y0) & (Y <= y1)
        self.owner[L][r0:r1, c0:c1][m] = val
        if pad:
            self.is_pad[L][r0:r1, c0:c1][m] = True
            self.pad_id[L][r0:r1, c0:c1][m] = pid

    def fill_circle(self, L, cx, cy, r, val, pad=False, pid=-1):
        r0, r1, c0, c1 = self._window(cx - r, cy - r, cx + r, cy + r)
        X = self.xs[c0:c1][None, :]
        Y = self.ys[r0:r1][:, None]
        m = (X - cx) ** 2 + (Y - cy) ** 2 <= r * r
        self.owner[L][r0:r1, c0:c1][m] = val
        if pad:
            self.is_pad[L][r0:r1, c0:c1][m] = True
            self.pad_id[L][r0:r1, c0:c1][m] = pid

    def fill_segment(self, L, x1, y1, x2, y2, hw, val):
        r0, r1, c0, c1 = self._window(min(x1, x2) - hw, min(y1, y2) - hw, max(x1, x2) + hw, max(y1, y2) + hw)
        X = self.xs[c0:c1][None, :]
        Y = self.ys[r0:r1][:, None]
        dx, dy = x2 - x1, y2 - y1
        ll = dx * dx + dy * dy
        t = np.clip(((X - x1) * dx + (Y - y1) * dy) / ll, 0, 1) if ll > 0 else 0
        m = (X - (x1 + t * dx)) ** 2 + (Y - (y1 + t * dy)) ** 2 <= hw * hw
        self.owner[L][r0:r1, c0:c1][m] = val

    def add_pad(self, g, net):
        if g["type"] == "np_thru_hole":
            extra = max(0.0, self.HOLE_CLEARANCE - self.c)
            for L in LAYERS:
                self.fill_circle(L, g["x"], g["y"], (g["drill"] or g["w"]) / 2 + extra, KEEPOUT)
            return
        val = net if net else KEEPOUT
        pid = len(self.pad_centre)
        self.pad_centre.append((g["x"], g["y"], min(g["w"], g["h"])))
        self.pid_of[(round(g["x"], 4), round(g["y"], 4), g["number"], id(g["pad"]))] = pid
        for L in g["layers"]:
            if g["shape"] == "circle":
                self.fill_circle(L, g["x"], g["y"], g["w"] / 2, val, pad=True, pid=pid)
            else:
                self.fill_rect(L, g["x"] - g["w"] / 2, g["y"] - g["h"] / 2,
                               g["x"] + g["w"] / 2, g["y"] + g["h"] / 2, val, pad=True, pid=pid)

    def keepout(self, x0, y0, x1, y1, layers=LAYERS):
        for L in layers:
            self.fill_rect(L, x0, y0, x1, y1, KEEPOUT)

    # ---- routing -------------------------------------------------------
    def distances(self, net):
        """Per layer: distance (mm) from every cell to the nearest copper
        that isn't this net's."""
        out = {}
        for L in LAYERS:
            o = self.owner[L]
            foreign = (o != 0) & (o != net)
            out[L] = distance_transform_edt(~foreign) * self.RES
        return out

    def _node_xy(self, i, j):
        return i * self.STEP * self.RES, j * self.STEP * self.RES

    def _node_of(self, x, y):
        p = self.STEP * self.RES
        return int(round(x / p)), int(round(y / p))

    def route(self, net, start, tree, dist, width, max_nodes=400000):
        """A* from `start` (x, y on F.Cu) to any cell of `tree` (this
        net's already-connected copper). Commits and returns True on
        success."""
        S, R = self.STEP, self.RES
        thr = width / 2 + self.c + R
        vthr = self.VIA_SIZE / 2 + self.c + R
        gmaxi, gmaxj = (self.nx - 1) // S, (self.ny - 1) // S

        # Every cell a trace occupies must be a full half-width + clearance
        # from other nets' copper. (An earlier version let a trace move
        # freely through its own net's copper, which let a wide VBUS trace
        # hug a USB-C pin it never had room to pass.)
        def ok_raster(L, r, c):
            if not (0 <= r < self.ny and 0 <= c < self.nx):
                return False
            return dist[L][r, c] >= thr

        def via_ok(i, j):
            r, c = j * S, i * S
            return all(dist[L][r, c] >= vthr and not self.is_pad[L][r, c] for L in LAYERS) and \
                self._via_room(*self._node_xy(i, j))

        # The start must itself have room for this width — a wide trace
        # leaving a fine-pitch pin is exactly what the narrower fallback
        # widths are for.
        sr, sc_ = int(round(start[1] / R)), int(round(start[0] / R))
        sx, sy = self._node_xy(*self._node_of(*start))
        if dist["F.Cu"][int(round(sy / R)), int(round(sx / R))] < thr or dist["F.Cu"][sr, sc_] < thr:
            return False
        targets = np.argwhere(tree["F.Cu"] | tree["B.Cu"])
        if len(targets) == 0:
            return False
        si, sj = self._node_of(*start)
        tpts = targets[:: max(1, len(targets) // 400)] / S  # (row, col) in node units
        d2 = (tpts[:, 0] - sj) ** 2 + (tpts[:, 1] - si) ** 2
        near = tpts[np.argsort(d2)[:24]]

        def h(i, j):
            best = 1e9
            for tj, ti in near:
                dx, dy = abs(i - ti), abs(j - tj)
                v = max(dx, dy) + 0.4142 * min(dx, dy)
                if v < best:
                    best = v
            return best

        start_state = ("F.Cu", si, sj)
        openq = [(h(si, sj), 0.0, start_state)]
        parent = {start_state: None}
        cost = {start_state: 0.0}
        dirs = [(1, 0, 1.0), (-1, 0, 1.0), (0, 1, 1.0), (0, -1, 1.0),
                (1, 1, 1.4142), (1, -1, 1.4142), (-1, 1, 1.4142), (-1, -1, 1.4142)]
        expanded = 0
        while openq:
            _, g, state = heapq.heappop(openq)
            if g > cost.get(state, 1e18):
                continue
            L, i, j = state
            if tree[L][j * S, i * S] and state != start_state:
                pid = self.pad_id[L][j * S, i * S]
                end = self.pad_centre[pid] if pid >= 0 else None
                self._commit(net, parent, state, start, width, end=(L, end) if end else None,
                             start_pad=self.pad_id["F.Cu"][sr, sc_])
                return True
            expanded += 1
            if expanded > max_nodes:
                return False
            for dx, dy, sc in dirs:
                ni, nj = i + dx, j + dy
                if not (0 <= ni <= gmaxi and 0 <= nj <= gmaxj):
                    continue
                if not ok_raster(L, nj * S, ni * S) or not ok_raster(L, j * S + dy * S // 2, i * S + dx * S // 2):
                    continue
                ns = (L, ni, nj)
                ng = g + sc
                if ng < cost.get(ns, 1e18):
                    cost[ns] = ng
                    parent[ns] = state
                    heapq.heappush(openq, (ng + h(ni, nj), ng, ns))
            other = "B.Cu" if L == "F.Cu" else "F.Cu"
            ns = (other, i, j)
            if via_ok(i, j):
                ng = g + self.VIA_COST
                if ng < cost.get(ns, 1e18):
                    cost[ns] = ng
                    parent[ns] = state
                    heapq.heappush(openq, (ng + h(i, j), ng, ns))
        return False

    def _via_room(self, x, y):
        return all(math.hypot(x - vx, y - vy) >= self.VIA_PITCH for vx, vy, _ in self.vias)

    def _add_via(self, x, y, net):
        self.b.via(x, y, net, self.VIA_SIZE, self.VIA_DRILL)
        self.vias.append((x, y, net))
        for L in LAYERS:
            self.fill_circle(L, x, y, self.VIA_SIZE / 2, net)

    def _commit(self, net, parent, last, start, width, end=None, start_pad=-1):
        path = []
        s = last
        while s is not None:
            path.append(s)
            s = parent[s]
        path.reverse()
        hw = width / 2
        if end:
            # Finish on the destination pad's centre, not wherever in its
            # bounding box the search happened to arrive — a rounded
            # corner of a pad's box isn't copper, and KiCad agrees. Necked
            # to the pad's own width so the stub can't overhang it.
            L_end, (ex, ey, eside) = end
            ew = min(width, eside)
            lx, ly = self._node_xy(path[-1][1], path[-1][2])
            self.b.segment(lx, ly, ex, ey, net, L_end, ew)
            self.fill_segment(L_end, lx, ly, ex, ey, ew / 2, net)
        # stub from the real pad centre to the first grid node (inside the pad)
        sw = min(width, self.pad_centre[start_pad][2]) if start_pad >= 0 else width
        x0, y0 = self._node_xy(path[0][1], path[0][2])
        self.b.segment(start[0], start[1], x0, y0, net, "F.Cu", sw)
        self.fill_segment("F.Cu", start[0], start[1], x0, y0, sw / 2, net)
        i = 0
        while i < len(path) - 1:
            L = path[i][0]
            if path[i + 1][0] != L:  # via at this node
                x, y = self._node_xy(path[i][1], path[i][2])
                self._add_via(x, y, net)
                i += 1
                continue
            j = i
            d = None
            while j + 1 < len(path) and path[j + 1][0] == L:
                step = (path[j + 1][1] - path[j][1], path[j + 1][2] - path[j][2])
                if d is None:
                    d = step
                elif step != d:
                    break
                j += 1
            x1, y1 = self._node_xy(path[i][1], path[i][2])
            x2, y2 = self._node_xy(path[j][1], path[j][2])
            self.b.segment(x1, y1, x2, y2, net, L, width)
            self.fill_segment(L, x1, y1, x2, y2, hw, net)
            i = j  # next run starts where this one ended: corners are shared vertices

    def via_stub(self, net, start, dist, width=0.3, max_nodes=20000):
        """Drop a via as close to `start` (an SMD pad on F.Cu) as the
        surrounding copper allows, joined by a short stub — how every
        SMD ground pad reaches the B.Cu ground pour."""
        S, R = self.STEP, self.RES
        thr = width / 2 + self.c + R
        vthr = self.VIA_SIZE / 2 + self.c + R
        si, sj = self._node_of(*start)
        mine = [(vx, vy) for vx, vy, vn in self.vias if vn == net]
        openq = [(0.0, si, sj)]
        parent = {(si, sj): None}
        seen = 0
        while openq:
            g, i, j = heapq.heappop(openq)
            seen += 1
            if seen > max_nodes:
                return False
            r, c = j * S, i * S
            nx_, ny_ = self._node_xy(i, j)
            reuse = next(((vx, vy) for vx, vy in mine if math.hypot(vx - nx_, vy - ny_) < 0.05), None)
            if reuse or (all(dist[L][r, c] >= vthr for L in LAYERS) and not self.is_pad["F.Cu"][r, c]
                         and not self.is_pad["B.Cu"][r, c] and self._via_room(nx_, ny_)):
                path = []
                n = (i, j)
                while n is not None:
                    path.append(n)
                    n = parent[n]
                path.reverse()
                pts = [start] + [self._node_xy(a, b) for a, b in path]
                for (x1, y1), (x2, y2) in zip(pts, pts[1:]):
                    self.b.segment(x1, y1, x2, y2, net, "F.Cu", width)
                    self.fill_segment("F.Cu", x1, y1, x2, y2, width / 2, net)
                if not reuse:
                    self._add_via(*pts[-1], net)
                return True
            for dx, dy, sc in ((1, 0, 1), (-1, 0, 1), (0, 1, 1), (0, -1, 1),
                               (1, 1, 1.41), (1, -1, 1.41), (-1, 1, 1.41), (-1, -1, 1.41)):
                ni, nj = i + dx, j + dy
                rr, cc = nj * S, ni * S
                if (ni, nj) in parent or not (0 <= rr < self.ny and 0 <= cc < self.nx):
                    continue
                if dist["F.Cu"][rr, cc] < thr:
                    continue
                parent[(ni, nj)] = (i, j)
                heapq.heappush(openq, (g + sc, ni, nj))
        return False


def natural_key(s):
    return [int(t) if t.isdigit() else t for t in re.split(r"(\d+)", s)]
