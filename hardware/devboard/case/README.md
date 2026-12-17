# The case

A two-part printed case for the HeatSync board: a **base** with a flat back that hangs on two wall
screws by its keyholes, and a **lid**. One countersunk screw goes in from the back, through the
base and the board into the lid, closing the case and clamping the board. The field wires and the
Grove cable come in through the **bottom wall**, the USB-C through the **left**. The lid has a
slot over the terminal's screws, so it's wired with the lid on, a pin hole over the BOOT/user
button, and a hole over the status LED.

![The case assembled](../docs/case-assembled.png)

Generated like the board: don't edit the STEP or STL here, edit
[`../design/case.json`](../design/case.json) or the tools and run `./case.sh`.

| File | What | Print |
|---|---|---|
| `heatsync-devboard-case-base.step`, `.stl` | the base | on its back, no supports |
| `heatsync-devboard-case-lid.step`, `.stl` | the lid | on its face, no supports |

PLA or PETG at 0.2 mm layers is fine. Both parts also suit JLC3DP's MJF nylon (walls over 1.2 mm).

## Licence

**CC-BY-SA-4.0** ([`LICENSE`](LICENSE)), not the MIT licence of the rest of HeatSync. The case and
its tools (`../tools/case*.py`, `../case.sh`, `../design/case.json`) are ported from
emonhp-esp32's case pipeline (OpenEnergyMonitor,
CC-BY-SA-4.0): its rebated joint, wall openings, screw, keyholes and clearance check. Share
changes to them under the same licence.

## Size

**40.2 x 56.3 x 20.7 mm** outside: the lid stands 12.6 mm above the board's front face and the base
8.1 mm below it. Side walls 2.6 mm (each half of the rebated joint 1.2 mm), floor and lid top
2 mm, corners rounded 3 mm. The cavity runs 6 mm past the board's top edge for the module's
antenna, which is in plastic only, nothing metal near it. The lid's height is set by the field
terminal. `./case.sh` prints these and writes every level to `../build/case/geometry.json`.

## How it's made

```bash
cd hardware/devboard && ./case.sh
```

1. `tools/case_features.py` (KiCad's Python) reads the board into `build/case/features.json`: the
   outline, the hole, each footprint's boxes and datasheet height, and the parts the case answers
   to, found by `case.json`'s `match` patterns.
2. kicad-cli exports the populated board as STEP (`build/case/board.step`).
3. `tools/case.py` (CadQuery, run as `uvx --python 3.12 --with cadquery python`, nothing installed
   globally) builds the base and lid into this folder. It refuses parameters that would print a
   wall under 1.2 mm, or that would leave a loose sliver between two cuts.
4. `tools/case_check.py` checks them against the board's STEP and fails if the case enters any
   part or comes closer than 0.5 mm anywhere but the board's supports. It also sweeps each mating
   plug (USB-C, Grove) 20 mm out of its opening, and runs a screwdriver straight down onto each
   terminal screw through the lid's slot. Results in `build/case/check.json`. Today's least gaps:
   0.54 mm (lid to the terminal), 0.33 mm (base to the USB-C plug's overmould), 0.45 mm (lid to
   the screwdriver).
5. `tools/case_render.py` draws `docs/case-*.png` off screen: exploded, assembled, the lid's front,
   the base's back, the front with the lid see-through, and sections through the terminal and the
   screw.

## How the board is held

- **One screw, from the back.** The board has one hole, between the terminal and the Grove
  socket. Bosses above and below it clamp the board as the screw closes the case.
- **The far side rests on a ledge** 0.8 mm wide round the base, at the board's back face, and
  three posts from the lid come down onto clear spots on the board's front (`case.json`'s
  `supports.posts`; the check holds them clear of the parts round them).
- **A self-tapping screw, not a heat-set insert.** The hole is 3 mm from the field terminal, so
  the lid's boss can be at most 4.96 mm across, too thin round an insert. The screw cuts its own
  thread in a 2.2 mm pilot. Fine for a case that's rarely opened; don't overtighten it.

## Bill of extras

| Qty | Part | For |
|---|---|---|
| 1 | M2.5 x 14 countersunk self-tapping screw for plastics | from the back: base, board and into the lid |
| 2 | Wall screws, 3.5 mm pan head (head up to 7 mm), and plugs | wall mounting, 20 mm apart, level |
| 1 | 2 mm press-fit light pipe, about 10 mm long (Bivar PLPC2 series) | optional: the status LED; the hole works without one |

## Assembly

1. Lay the board in the base, the terminal and Grove socket to the bottom wall's openings and the
   USB-C to the left wall's.
2. Put the lid on, turn it over and drive the screw in from the back until its head is flush.
3. Wall: two screws 20 mm apart, level, heads about 3 mm proud; hang the case on them by its
   keyholes.
4. Wire F1 F2 V1 V2 through the bottom wall and tighten the terminal's screws through the lid's
   slot with a 2.5 mm screwdriver.

## What isn't confirmed

- **The real terminal block's height.** XY350V-3.5-4P is taken as 10.0 mm, unconfirmed against
  Xinya's drawing; its render stand-in (Phoenix PT 1,5/4-3,5-H) is 9.2 mm. If the real part is
  taller than 10.0 mm, set `heights` in `case.json` and run `./case.sh`.
- **The Grove socket** (HY2.0-4P-WT) is taken as 5.0 mm, and a Grove plug as 10.0 x 5.0 mm.
- **Where the terminal's screws are.** The slot is over the pins' row, where a rising-clamp
  terminal has them. Check on the first board.
- **The posts' spots and the ledge** are checked against KiCad's models of the parts, some of
  which are stand-ins. Print the lid first and look before printing more.
