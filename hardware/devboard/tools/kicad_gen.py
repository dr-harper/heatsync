"""JSON -> KiCad schematic generator for heatsync's dev board.

Every part is pulled from the real KiCad symbol libraries on the machine
running this (never hand-transcribed), so pin numbers and positions are
authoritative. Nets are wired with global labels dropped at each pin's
real position plus a short stub wire, rather than hand-routed point-to-
point wires between symbols — correctness then only depends on reading
each pin's position right, not on drawing accurate geometry by hand.

Usage: see build.py in this directory.
"""
import json
import os
import uuid as uuidlib

from kiutils.symbol import SymbolLib
from kiutils.schematic import Schematic
from kiutils.items.common import Position, Property, Effects, Stroke
from kiutils.items.schitems import (
    SchematicSymbol, GlobalLabel, Connection, NoConnect,
    SymbolProjectInstance, SymbolProjectPath,
)


def _find_kicad_symbols_dir():
    env = os.environ.get("KICAD_SYMBOLS_DIR")
    if env:
        return env
    candidates = [
        os.path.expanduser("~/Applications/KiCad/KiCad.app/Contents/SharedSupport/symbols"),
        "/Applications/KiCad/KiCad.app/Contents/SharedSupport/symbols",
        "/usr/share/kicad/symbols",
        "/usr/local/share/kicad/symbols",
    ]
    for c in candidates:
        if os.path.isdir(c):
            return c
    raise RuntimeError(
        "Can't find KiCad's symbol library directory. Install KiCad, or set "
        "KICAD_SYMBOLS_DIR to the folder containing e.g. RF_Module.kicad_sym."
    )


KICAD_SYM_DIR = _find_kicad_symbols_dir()

_lib_cache = {}


def _load_lib(libname):
    if libname not in _lib_cache:
        _lib_cache[libname] = SymbolLib.from_file(f"{KICAD_SYM_DIR}/{libname}.kicad_sym")
    return _lib_cache[libname]


def load_symbol(libname, symid):
    # Match on entryName, not libId: libId is a *computed* property
    # (libraryNickname + ':' + entryName) on kiutils' Symbol class, so
    # setting libraryNickname below would break libId-based matching on
    # a second lookup of the same symbol (e.g. a second resistor).
    lib = _load_lib(libname)
    sym = next(s for s in lib.symbols if s.entryName == symid)
    sym.libraryNickname = libname
    return sym


def resolve_pin_symbol(sym):
    """Follow a symbol's `extends` chain to the ancestor that actually
    carries pins. Many pin-compatible parts (e.g. THVD1450D) share one
    drawn symbol this way, so the symbol you place isn't always the one
    with real pin data."""
    seen = set()
    cur = sym
    while cur.extends and cur.extends not in seen:
        seen.add(cur.extends)
        cur = load_symbol(cur.libraryNickname or "Interface_UART", cur.extends)
    return cur


def pin_positions(sym):
    """pin number -> Position, local to the symbol's own origin."""
    base = resolve_pin_symbol(sym)
    unit = next((u for u in base.units if u.pins), None)
    return {p.number: p.position for p in unit.pins} if unit else {}  # a mounting hole has no pins


def pin_names(sym):
    base = resolve_pin_symbol(sym)
    unit = next((u for u in base.units if u.pins), None)
    out = {}
    for p in (unit.pins if unit else []):
        out.setdefault(p.name, []).append(p.number)
    return out


class SheetBuilder:
    """Builds one schematic sheet from a part list + net map."""

    GRID = 1.27  # KiCad's schematic grid; every wire/label endpoint must land on it

    def __init__(self, title, licence, project_name="heatsync-devboard"):
        self.project_name = project_name
        self.title = title
        self.licence = licence
        self.schematic = Schematic.create_new()
        self.schematic.libSymbols = []
        self.schematic.schematicSymbols = []
        self.schematic.graphicalItems = []
        self.schematic.globalLabels = []
        self.schematic.noConnects = []
        self._lib_seen = set()
        self._instances = {}  # ref -> (SchematicSymbol, lib symbol, placed Position)
        self._net_pins = {}   # net name -> [(ref, pin_number), ...]
        self._no_connects = []  # [(ref, pin_number), ...]

    @classmethod
    def _snap(cls, v):
        return round(v / cls.GRID) * cls.GRID

    def _ensure_lib_symbol(self, sym):
        if sym.libId not in self._lib_seen:
            self._lib_seen.add(sym.libId)
            self.schematic.libSymbols.append(sym)
        # A symbol defined via `extends` (e.g. THVD1450D extends MAX481E)
        # needs its whole ancestor chain embedded too, or KiCad can't
        # resolve its graphics/pins when the file is opened standalone.
        if sym.extends:
            base = load_symbol(sym.libraryNickname, sym.extends)
            self._ensure_lib_symbol(base)

    def place(self, ref, libname, symid, value, footprint, x, y, mpn=None, description=None, dnp=False):
        x, y = self._snap(x), self._snap(y)
        sym = load_symbol(libname, symid)
        self._ensure_lib_symbol(sym)
        pos = Position(X=x, Y=y, angle=0)
        pins = {num: str(uuidlib.uuid4()) for num in pin_positions(sym)}
        inst = SchematicSymbol(
            libraryNickname=libname,
            entryName=symid,
            position=pos,
            unit=1,
            inBom=True,
            onBoard=True,
            dnp=bool(dnp),
            uuid=str(uuidlib.uuid4()),
            properties=[
                Property(key="Reference", value=ref, position=Position(X=x, Y=y - 2, angle=0)),
                Property(key="Value", value=value, position=Position(X=x, Y=y + 2, angle=0)),
                Property(key="Footprint", value=footprint or "", position=Position(X=x, Y=y, angle=0), effects=Effects(hide=True)),
            ],
            pins=pins,
            instances=[
                SymbolProjectInstance(
                    name=self.project_name,
                    paths=[SymbolProjectPath(sheetInstancePath="/", reference=ref, unit=1)],
                )
            ],
        )
        if mpn:
            inst.properties.append(Property(key="MPN", value=mpn, position=Position(X=x, Y=y, angle=0), effects=Effects(hide=True)))
        if description:
            inst.properties.append(Property(key="Description", value=description, position=Position(X=x, Y=y, angle=0), effects=Effects(hide=True)))
        self.schematic.schematicSymbols.append(inst)
        self._instances[ref] = (inst, sym, pos)
        return inst

    def net(self, name, pins):
        self._net_pins.setdefault(name, []).extend(tuple(p) for p in pins)

    def no_connect(self, ref, pin_num):
        """Mark a pin as deliberately unconnected (e.g. EN left floating
        on its own internal pull-up, per the datasheet) so ERC doesn't
        flag it as a mistake."""
        self._no_connects.append((ref, pin_num))

    def validate(self):
        """Catch the one mistake ERC can't: the same (ref, pin) listed
        under two different net names, which silently drops one of
        them — ERC sees a pin with a label, not a pin with two
        contradictory ones."""
        seen = {}
        for net_name, pins in self._net_pins.items():
            for p in pins:
                if p in seen and seen[p] != net_name:
                    raise ValueError(f"{p[0]} pin {p[1]} is on both {seen[p]!r} and {net_name!r}")
                seen[p] = net_name

    @staticmethod
    def _stub_direction(angle):
        # KiCad pin angle: 0=right, 90=up, 180=left, 270=down — the
        # direction the pin's free (connectable) end points away from
        # the body, in screen-space (Y down).
        return {0: (1, 0), 90: (0, -1), 180: (-1, 0), 270: (0, 1)}[int(angle) % 360]

    def _pin_abs_pos(self, ref, pin_num):
        _, sym, pos = self._instances[ref]
        local = pin_positions(sym)[pin_num]
        # Library symbols are Y-up; the schematic sheet is Y-down.
        return pos.X + local.X, pos.Y - local.Y, local.angle

    def _wire_nets(self, stub_len=2.54):
        for ref, pin_num in self._no_connects:
            abs_x, abs_y, _ = self._pin_abs_pos(ref, pin_num)
            self.schematic.noConnects.append(
                NoConnect(position=Position(X=abs_x, Y=abs_y), uuid=str(uuidlib.uuid4()))
            )
        for net_name, pins in self._net_pins.items():
            for ref, pin_num in pins:
                abs_x, abs_y, angle = self._pin_abs_pos(ref, pin_num)
                dx, dy = self._stub_direction(angle)
                end_x, end_y = abs_x + dx * stub_len, abs_y + dy * stub_len
                self.schematic.graphicalItems.append(
                    Connection(
                        type="wire",
                        points=[Position(X=abs_x, Y=abs_y), Position(X=end_x, Y=end_y)],
                        stroke=Stroke(),
                        uuid=str(uuidlib.uuid4()),
                    )
                )
                self.schematic.globalLabels.append(
                    GlobalLabel(
                        text=net_name,
                        shape="input" if net_name in ("GND", "+3V3") else "bidirectional",
                        position=Position(X=end_x, Y=end_y, angle=int(angle) % 360),
                        effects=Effects(),
                        uuid=str(uuidlib.uuid4()),
                        properties=[],
                    )
                )

    def write(self, path):
        self.validate()
        self._wire_nets()
        self.schematic.to_file(path)


def combine_designs(design_paths):
    """Merge several per-concern design files into one part list + net
    map for a single board, renumbering references so e.g. 'U1' in
    mcu.json and 'U1' in power.json don't collide. Nets merge by name
    (the same mechanism as a global label spanning sheets), so a net
    called '+3V3' in two files becomes one net once combined."""
    import re as _re

    X_SPACING = 250  # mm between each sheet's region on the combined canvas
    counters = {}
    parts, nets, no_connects = [], {}, []
    for sheet_index, path in enumerate(design_paths):
        with open(path) as f:
            design = json.load(f)
        ref_map = {}
        for part in design["parts"]:
            old_ref = part["ref"]
            prefix = _re.match(r"#?[A-Za-z]+", old_ref).group(0)
            counters[prefix] = counters.get(prefix, 0) + 1
            new_ref = f"{prefix}{counters[prefix]}"
            ref_map[old_ref] = new_ref
            parts.append({**part, "ref": new_ref, "x": part["x"] + sheet_index * X_SPACING,
                           "_sheet": sheet_index, "_local": old_ref})
        for net_name, pins in design["nets"].items():
            nets.setdefault(net_name, []).extend([ref_map[r], p] for r, p in pins)
        for r, p in design.get("no_connects", []):
            no_connects.append([ref_map[r], p])
    return parts, nets, no_connects


def run_combined(design_paths, out_path, title="HeatSync dev board", project_name="heatsync-devboard"):
    parts, nets, no_connects = combine_designs(design_paths)
    builder = SheetBuilder(title, "Copyright 2026 Michael Harper. MIT licence, see LICENSE.", project_name)
    for part in parts:
        builder.place(
            ref=part["ref"], libname=part["lib"], symid=part["symbol"],
            value=part["value"], footprint=part.get("footprint"),
            x=part["x"], y=part["y"],
            mpn=part.get("mpn"), description=part.get("description"), dnp=part.get("dnp", False),
        )
    for net_name, pins in nets.items():
        builder.net(net_name, pins)
    for ref, pin_num in no_connects:
        builder.no_connect(ref, pin_num)
    builder.write(out_path)
    return out_path, parts, nets


def run_sheet(design_path, out_path):
    with open(design_path) as f:
        design = json.load(f)
    builder = SheetBuilder(design["title"], design.get("licence", ""))
    for part in design["parts"]:
        builder.place(
            ref=part["ref"], libname=part["lib"], symid=part["symbol"],
            value=part["value"], footprint=part.get("footprint"),
            x=part["x"], y=part["y"],
            mpn=part.get("mpn"), description=part.get("description"), dnp=part.get("dnp", False),
        )
    for net_name, pins in design["nets"].items():
        builder.net(net_name, pins)
    for ref, pin_num in design.get("no_connects", []):
        builder.no_connect(ref, pin_num)
    builder.write(out_path)
    return out_path
