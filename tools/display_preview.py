#!/usr/bin/env python3
"""
Host-side render of the AtomS3R LCD splash so we can iterate on the
layout without flashing the device.

Mirrors the drawing logic in src/ui/display.cpp — same bezier control
points, same colour values, same scaling. The output PNG won't be
pixel-identical to the real LCD (different anti-aliasing, font), but
it's close enough to verify shape, positioning, and colour.

Usage:
    python3 tools/display_preview.py
    open tools/display_preview.png

When iterating on the C++ display code, update both this file and
display.cpp together (or here first to preview, then mirror to C++).
"""
from PIL import Image, ImageDraw, ImageFont
from pathlib import Path

# Canvas matches the LCD (128×128 native; we render larger for clarity
# then resize down so the comparison with the actual hardware photo
# is one-to-one in apparent pixel size).
W = H = 128

# Colours from heatsync-mark.svg
BG_DARK = (0x0F, 0x17, 0x2A)
CY_BRIGHT = (0x22, 0xD3, 0xEE)
CY_FADED = tuple(int(c * 0.55) for c in CY_BRIGHT)   # SVG opacity .55


def bezier(p0, p1, p2, t):
    """Quadratic Bezier point at parameter t in [0,1]."""
    u = 1.0 - t
    return (
        u * u * p0[0] + 2 * u * t * p1[0] + t * t * p2[0],
        u * u * p0[1] + 2 * u * t * p1[1] + t * t * p2[1],
    )


def draw_wave(draw, y_offset, colour, stroke_width=4):
    """Two-segment wave matching the SVG path 'M12 y Qcx (y-10) 32 y T52 y'.

    Segment 1: bump UP (control y above baseline).
    Segment 2: bump DOWN (T reflects control through endpoint).
    """
    SVG_VIEWBOX = 64
    SCALE = W / SVG_VIEWBOX     # 2× for 128-wide canvas

    segs = [
        [(12, y_offset), (22, y_offset - 10), (32, y_offset)],
        # T command — reflect (22, y-10) through (32, y) → (42, y+10)
        [(32, y_offset), (42, y_offset + 10), (52, y_offset)],
    ]
    N = 32  # samples per segment for smooth curve
    for seg in segs:
        pts = [bezier(seg[0], seg[1], seg[2], i / N) for i in range(N + 1)]
        pts_scaled = [(p[0] * SCALE, p[1] * SCALE) for p in pts]
        draw.line(pts_scaled, fill=colour, width=stroke_width, joint="curve")


def render_logo(out_path: Path):
    img = Image.new("RGB", (W, H), BG_DARK)
    draw = ImageDraw.Draw(img)

    draw_wave(draw, 24, CY_BRIGHT, stroke_width=4)
    draw_wave(draw, 44, CY_FADED, stroke_width=4)

    # Circle at SVG (32, 34), radius 3.5 → scaled
    cx, cy, r = 32 * 2, 34 * 2, 3.5 * 2
    draw.ellipse((cx - r, cy - r, cx + r, cy + r), fill=CY_BRIGHT)

    # Wordmark below — Pillow default font is small, use a larger one if available
    try:
        font = ImageFont.truetype("/System/Library/Fonts/Helvetica.ttc", 14)
    except OSError:
        font = ImageFont.load_default()
    text = "HeatSync"
    tb = draw.textbbox((0, 0), text, font=font)
    tw = tb[2] - tb[0]
    th = tb[3] - tb[1]
    draw.text(((W - tw) / 2, 110 - th / 2), text, fill=CY_BRIGHT, font=font)

    img.save(out_path)
    print(f"Saved → {out_path}")


if __name__ == "__main__":
    here = Path(__file__).resolve().parent
    render_logo(here / "display_preview.png")
