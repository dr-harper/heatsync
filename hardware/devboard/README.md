# HeatSync dev board

One 34 × 44 mm board to replace the M5Stack Atom S3 Lite and Atomic RS485
Base stack. It taps the same F1/F2 bus, runs off the indoor unit's own
V1/V2 rail, gives the project PSRAM headroom, and leaves a Grove port free
for expansion.

**Status: rev A is fully routed. ERC is clean, DRC reports 0 errors and 0
unconnected, and Gerbers, a BOM and a CPL are generated for JLCPCB. It
hasn't been fabricated yet.** Check the [caveats](#before-ordering) before
ordering.

![Top of the board](docs/top.png)

## Wiring

| Port | Pins | Goes to |
|---|---|---|
| Bottom, 4-way screw terminal | **F1 F2 V1 V2** | The indoor unit's terminals of the same name, wired straight across: the NASA bus plus its 12 V rail, which powers the board (V2 is ground). Accepts 12–18 V |
| Bottom, Grove (HY2.0-4P) | GND, 5 V, GPIO13, GPIO14 | Anything on M5's Port.A: sensors, or the M5 Isolated RS485 Unit (U094) for F3/F4 |
| Left side, USB-C | | Flashing, serial log, bench power. Diode-ORed with V1, so plugging both in is safe |

### Why F3/F4 isn't on the board

An earlier rev A carried an isolated F3/F4 transceiver (ADM2587E). It took
half the parts cost and a third of the board, for a bus that has never been
shown to work, and it was one listen-only port when ADR-007's in-series
plan needs two ports that can transmit. F3/F4 stays an experiment on the
Grove port instead: the U094 plugs straight in and the firmware already
drives it. If that pans out, it earns a proper rev B. Don't wire F3/F4 to
the screw terminal: it carries 12 V that destroys non-isolated
transceivers (ADR-007).

## Hardware

| | Why |
|---|---|
| **ESP32-S3-WROOM-1-N16R8** | 16 MB flash and 8 MB octal PSRAM, the same family as the AtomS3R in [ADR-008](../../docs/architecture/ADR-008-atoms3r-migration.md). It sits against the right edge with its antenna over the top edge, clear of copper. Its right-hand pins aren't used |
| F1/F2 RS-485 | THVD1450D. It isn't auto-direction, so GPIO7 drives DE/~RE (with a 10K pull-down, so the bus stays in receive while the chip boots) |
| Power | V1 (12–18 V) → reverse-polarity Schottky and SMF18A TVS → TPS62933 buck to 5.3 V → Schottky → **+5 V rail**, ORed with USB's VBUS → AP2112K LDO → **+3.3 V** for the ESP32 and transceiver |
| Status LED | One WS2812C-2020 addressable RGB LED, the one the Atom carries and the firmware already drives. It runs from 3.3 V, below its 3.7 V datasheet minimum, as the Atom boards run theirs. That keeps the 3.3 V data line within its logic threshold |
| Protection | Resettable 50 mA PTC fuses in series with F1 and F2, then an SM712 TVS behind them. An AO3400A MOSFET in the V2 (ground) return blocks reversed power. A 120 Ω terminator sits behind an open solder jumper (JP1), plus unfitted bias resistors you can add if your bus needs them |

### Pins and firmware

Build and flash with the board profile:

```bash
HEATSYNC_BOARD=devboard ./build.sh upload
```

That targets a generic ESP32-S3 with 16 MB flash and uses this board's
pins from `config.h`. The N16R8's octal PSRAM takes GPIO35–37, so
several pins differ from the Atom:

| Signal | GPIO | Atom |
|---|---|---|
| F1/F2 TX / RX | 6 / 5 | same |
| F1/F2 DE (driver enable) | 7 | none: the UART runs in RS-485 half-duplex mode, RTS on GPIO7 |
| Grove pin 3 / pin 4 (F3/F4 via U094: TX / RX) | 13 / 14 | 1 / 2 |
| Status LED (addressable RGB) | 4 | 35 |
| Button | 0 | 41. It's also the BOOT strap: hold it during reset to reach the ROM bootloader |

### If it's wired wrong

Every mistake below just stops it working until it's wired correctly:

| Mistake | What happens |
|---|---|
| F1 and F2 swapped | Inverted data, so nothing decodes. Swap them back |
| V1 and V2 swapped | The MOSFET in the ground return stays off and the board stays unpowered. Board ground never touches the heat pump's +12 V, so nothing flows through the bus protection, or through a laptop on USB |
| F and V pairs swapped, or V1's voltage on F1/F2 | The PTC fuses trip within seconds and reset once the wiring is fixed. The SM712 behind them never carries a sustained current |
| Wired to F3/F4 | Its 12–15 V offset is outside RS-485's range, so nothing decodes. If it pushes enough current to matter, the PTCs trip |

## How it's built

KiCad 10 and a few hundred lines of Python, with no hand-drawn files.

```
design/*.json ──kicad_gen──▶ kicad/*.kicad_sch ──ERC──┐
design/layout.json ──pcb_gen + router──▶ board.kicad_pcb ──DRC──▶ fab/
```

- **`design/<sheet>.json`**: parts and nets for each sheet: MCU, power and
  the F1/F2 tap. Symbols and pin numbers come from KiCad's own libraries,
  not typed by hand.
- **`design/layout.json`**: where every part goes, keyed `sheet:ref` so
  renumbering never moves anything.
- **`tools/pcb_gen.py`**: places footprints, then routes with an A\* router
  on a 0.05 mm occupancy raster. It uses vias, rips up and retries stuck
  nets, snaps to pad centres and necks down at fine pitch, then pours GND on
  both layers.

```bash
python3 -m venv .venv && .venv/bin/pip install -r requirements.txt
.venv/bin/python build.py              # everything: sheets, board, pcb, fab
.venv/bin/python build.py pcb fab      # just re-route and re-export
```

You'll need KiCad installed for its libraries and `kicad-cli`. Edit
`design/`, never `kicad/` or `fab/`: they're regenerated on every run.

**Layout gotcha:** the router stitches every ground pad to the pour with a
via before it routes signals, so a crowded corner can fence a ground pad
into a pour island. Only DRC on the filled board sees that, so `build.py
pcb` only accepts a route once DRC reports nothing unconnected, rotating
the signal order and re-routing until it does. If it never gets there, the
fix is a placement change: move the part, or turn it so its ground pad
faces open pour.

**Footprints:** most come from KiCad's library. Four parts it doesn't
carry (the Grove socket, terminal block, inductor and LED) are in
`footprints/HeatSync.pretty`, converted from JLCPCB/EasyEDA's footprint
for the exact LCSC part, so the pads match what JLCPCB places.

## Bugs the checks caught

The ERC is strict: it only tolerates nets explicitly marked as crossing
sheets. Walking every pin turned up these schematic bugs, all fixed:

1. The THVD1450D was wired as auto-direction. It isn't, so it would have
   held the bus.
2. The F1/F2 terminator was broken.
3. The V1 TVS diode was reversed.
4. Three more in the old F3/F4 sheet (one bridged the isolation barrier),
   caught by the isolation check before that sheet was removed. See the
   git history.

## Case

A two-part printed case, generated from the board and checked against
its 3D model: [`case/`](case/README.md), built by `./case.sh`. The wires
come in through the bottom wall and the terminal's screws are reached
through a slot in the lid; it hangs on a wall by two keyholes. The case
and its tools are CC-BY-SA-4.0, ported from emonhp-esp32's case pipeline.

![The case, exploded](docs/case-exploded.png)

## Ordering

Upload to JLCPCB's PCB + assembly order: `fab/gerbers.zip` for the board
(2 layers, 1.6 mm, any colour), then `fab/bom-jlcpcb.csv` and
`fab/cpl-jlcpcb.csv` for top-side assembly. Every fitted part has an LCSC
number (chosen November 2026: in stock, basic wherever one exists; 13
"extended" parts at $3 each per order). Parts run about $9 a board at 5
off. The solder jumper and mounting hole are board-only and stay out of
both files.

What's already been checked, so JLCPCB's preview should hold no surprises:

- **Placement matches JLCPCB's footprints.** `tools/jlc_check.py`
  matches every part's pads against the footprint JLCPCB places that exact
  LCSC part with. It found 7 that need a correction (the ESP32 module's
  origin sits 3.63 mm from KiCad's, USB-C's 1.57 mm; SOT-23, SOT-23-5,
  SOT-583, SOT-666 and SOIC-8 rotate), and the CPL applies them, per LCSC
  part, since two parts in one package can sit differently in JLCPCB's library. Still give
  the preview a glance: pin-1 dots should sit on the footprint's pin-1
  marks.
- **The terminal block faces the right way.** JLCPCB's footprint for
  XY350V marks wire entry on its −y side, so it's mounted rotated 180° with
  the openings at the board edge, and its pins renumbered so the terminals
  still read F1 F2 V1 V2 left to right.
- **Silkscreen is legible:** 1.0 mm text with 0.16 mm strokes, above
  JLCPCB's minimum. The name, licence and an "F1 F2 V1 V2 only, never
  F3/F4" warning are on the back.
- **The regulator is set up per TI's datasheet:** RT tied to GND (1.2 MHz),
  EN floating (internal pull-up enables it), 10 nF soft-start (6.8 nF
  minimum). The inductor saturates at 2.3 A, against ~0.75 A peaks in PFM
  and 0.6 A ripple from 18 V.
- **Input surges stay inside the regulator's ratings.** The SMF18A clamps
  V1 at 29.2 V at full surge current, under the TPS62933's 32 V absolute
  maximum. A 24 V TVS would clamp at 38.9 V, which is why the input is
  12–18 V rather than 24 V. Samsung's V1/V2 is 12 V.
- **Drills:** nothing under 0.3 mm (JLCPCB's 2-layer minimum). KiCad's
  ESP32 module footprint has 0.2 mm thermal vias, which the build widens.
- **Every polarised part is checked by role, not pad number.** JLCPCB's
  SMF18A numbers its anode 1, so a number match would have placed it
  backwards across V1. `jlc_check.py` matches cathode to cathode, and pin
  names were compared for every multi-pin part.
- **Mounting hole:** one 2.7 mm hole between the terminal block and the
  Grove socket, which the printed case ([`case/`](case/README.md)) screws
  through.

Still worth knowing:

- **USB D+/D− aren't length-matched.** That's fine for full-speed USB,
  which is all the ESP32-S3 does.
- **The LDO warms up.** 5 V to 3.3 V at the ESP32's ~100 mA average is
  ~0.17 W, about +30 °C on the AP2112K. Fine, but keep the board out of
  the hottest corner of an airing cupboard.
- **The firmware needs a board profile** before it runs on this board
  (pins above).
- Three DRC warnings remain, all `lib_footprint_mismatch` (silk trimmed at
  the board edge, one solder jumper's thermal setting). None is a copper
  fault.
