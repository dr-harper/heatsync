// Pure drawing logic for the HeatSync mark — no Arduino, no M5GFX.
// Compiles identically against the on-device M5Canvas (display.cpp)
// and the host-side SvgCanvas (tools/preview_logo.cpp).
//
// To iterate the layout: edit this file, run `tools/preview_logo.sh`
// to render to a PNG, eyeball it, repeat. Once happy, `./build.sh
// upload` flashes the exact same code to the AtomS3R.

#include "src/ui/canvas.h"

namespace display {

namespace {

// Colours derived from site/src/assets/heatsync-mark.svg, converted
// to RGB565 for compatibility with M5GFX. R5/G6/B5 packing:
//   #0f172a (dark slate) → 0x08A5
//   #22d3ee (cyan)       → 0x269D
// Faded cyan at SVG opacity 0.55 → manually attenuated RGB565 → 0x1390
constexpr uint16_t BG_DARK   = 0x08A5;
constexpr uint16_t CY_BRIGHT = 0x269D;
constexpr uint16_t CY_FADED  = 0x1390;

struct Pt { float x; float y; };

// Sample a quadratic Bezier (p0 → p2 via control p1) at t ∈ [0, 1].
Pt bezier(Pt p0, Pt p1, Pt p2, float t) {
    float u = 1.0f - t;
    return {
        u * u * p0.x + 2.0f * u * t * p1.x + t * t * p2.x,
        u * u * p0.y + 2.0f * u * t * p1.y + t * t * p2.y,
    };
}

// Draw the two-segment wave from the SVG path "M12 y Q22 (y-10) 32 y T52 y"
// at the given y_offset (in 64-unit SVG coordinates), scaled to fit
// the canvas width. Renders as TWO native quadratic Beziers via the
// canvas — single primitive per curve, no visible polyline joints.
void drawWave(Canvas &c, int width, int height,
              float y_offset, uint16_t colour, float radius) {
    float sx = (float)width  / 64.0f;
    float sy = (float)height / 64.0f;

    Pt segs[2][3] = {
        // Segment 1: control above baseline → bump goes UP.
        { {12, y_offset}, {22, y_offset - 10}, {32, y_offset} },
        // Segment 2: SVG T command reflects control to (42, y+10)
        // → bump goes DOWN. Net shape: sine wave.
        { {32, y_offset}, {42, y_offset + 10}, {52, y_offset} },
    };

    for (int s = 0; s < 2; s++) {
        c.drawQuadBezier(
            segs[s][0].x * sx, segs[s][0].y * sy,
            segs[s][1].x * sx, segs[s][1].y * sy,
            segs[s][2].x * sx, segs[s][2].y * sy,
            radius, colour);
    }
}

} // anonymous namespace

void drawLogo(Canvas &c, int width, int height) {
    float sx = (float)width  / 64.0f;
    float sy = (float)height / 64.0f;

    c.fillScreen(BG_DARK);

    // Two waves — top opaque, bottom 55% faded — matching the SVG.
    // Stroke radius scales with the canvas size so it stays
    // proportional from 32 px favicons up to 256 px presentations.
    //
    // Wave y_offsets shifted up 4 SVG units from the original SVG
    // mark layout (was 24/44) so the wordmark below has more
    // breathing room on the 128 px tall LCD. On the favicon size the
    // text isn't drawn, so the shift just centres the mark slightly
    // higher — visually neutral.
    float stroke_radius = 2.0f * sx;
    drawWave(c, width, height, /*y_offset=*/16.0f, CY_BRIGHT, stroke_radius);
    drawWave(c, width, height, /*y_offset=*/36.0f, CY_FADED,  stroke_radius);

    // Centred dot, follows the waves up.
    c.fillCircle((int)(32 * sx), (int)(26 * sy),
                 (int)(3.5f * sx), CY_BRIGHT);

    // Wordmark below the mark. M5GFX size=2 is ~12 px tall on the
    // device; placement at y=55 (~110 on the 128 LCD) keeps a ~18 px
    // bottom margin. Now sits below the lower wave with ~12 SVG
    // units (~24 px) of vertical breathing room instead of the
    // previous ~10 px.
    c.drawString("HeatSync",
                 (int)(32 * sx),
                 (int)(55 * sy),
                 CY_BRIGHT,
                 /*size=*/2);
}

} // namespace display
