// Thin drawing-primitive interface so the display drawing code in
// logo.cpp + future state machine views compile once and render
// against either:
//
//   • M5GFX on the AtomS3R (real LCD), via M5Canvas in display.cpp
//   • SVG output on the host, via SvgCanvas in tools/preview_logo.cpp
//
// The intent is that the C++ drawing logic is the single source of
// truth — no parallel Python mirror to drift. Iterating on a layout
// happens locally (edit the C++, run `make preview`, open the PNG),
// then `./build.sh upload` to flash the same code to the device.
//
// Deliberately minimal — only the primitives we actually use. Adding
// new ones is cheap; both adapters need a one-line implementation.

#pragma once

#include <cstdint>
#include <cstddef>

namespace display {

struct Canvas {
    virtual ~Canvas() = default;

    // RGB565 colours throughout for compatibility with M5GFX. The
    // host adapter converts to 24-bit when writing SVG.
    virtual void fillScreen(uint16_t color) = 0;
    virtual void fillCircle(int cx, int cy, int r, uint16_t color) = 0;

    // drawWideLine: variable-width line segment. `radius` is the
    // half-width (M5GFX semantics) so radius=2.0 produces a ~4 px
    // stroke. Used to render bezier curves as polylines.
    virtual void drawWideLine(float x0, float y0, float x1, float y1,
                              float radius, uint16_t color) = 0;

    // drawQuadBezier: quadratic Bezier curve in a single primitive
    // call. M5GFX has drawBezier() which renders a 1-pixel
    // antialiased curve — far cleaner than approximating with a
    // polyline whose round endcaps create visible "chain of dots"
    // joints on the LCD. For thickness, the adapter draws the curve
    // multiple times with small perpendicular offsets; `radius` is
    // the half-thickness in pixels.
    virtual void drawQuadBezier(float x0, float y0, float x1, float y1,
                                float x2, float y2,
                                float radius, uint16_t color) = 0;

    // drawString: text rendering at (cx, cy), centred on that point
    // (M5GFX's `middle_center` text datum). `size` is the M5GFX text
    // size multiplier (1, 2, 3 …). The host adapter approximates
    // M5GFX's bundled font with a similar sans-serif at the
    // equivalent pixel height.
    virtual void drawString(const char *text, int cx, int cy,
                            uint16_t color, int size) = 0;
};

// Pure drawing logic — defined in logo.cpp, no Arduino or M5GFX
// dependencies. Caller supplies a 128×128 Canvas (or any other size;
// the layout scales proportionally inside).
void drawLogo(Canvas &c, int width, int height);

} // namespace display
