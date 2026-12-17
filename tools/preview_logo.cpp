// Host-side preview of the on-device display drawing logic.
//
// Compiles the same src/ui/logo.cpp the device firmware uses, but
// renders against an SvgCanvas instead of M5GFX. The output is an
// SVG file that any browser (or rsvg-convert) can rasterise to PNG.
//
// Build + run via tools/preview_logo.sh — that handles the g++
// invocation, SVG → PNG conversion, and opens the result for you.
//
// Why SVG and not direct PNG? Two reasons:
//   1. No image-library dependency. SVG is just text we emit.
//   2. SVG renders the same drawing primitives the M5GFX produces —
//      stroked polylines, filled circles, antialiased text — at any
//      resolution. PNG-via-Pillow would force pixel-level decisions
//      that diverge from how the LCD actually rasterises.

#include "src/ui/canvas.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

namespace {

// Convert RGB565 → CSS "#rrggbb" for SVG emission.
std::string rgb565_to_hex(uint16_t c) {
    uint8_t r5 = (c >> 11) & 0x1F;
    uint8_t g6 = (c >> 5)  & 0x3F;
    uint8_t b5 = (c)       & 0x1F;
    // Up-scale to 8-bit using the standard "shift + replicate low bits"
    // formula so e.g. 0x1F (R5 max) → 0xFF rather than 0xF8.
    uint8_t r8 = (uint8_t)((r5 << 3) | (r5 >> 2));
    uint8_t g8 = (uint8_t)((g6 << 2) | (g6 >> 4));
    uint8_t b8 = (uint8_t)((b5 << 3) | (b5 >> 2));
    char buf[8];
    std::snprintf(buf, sizeof(buf), "#%02x%02x%02x", r8, g8, b8);
    return buf;
}

struct SvgCanvas final : public display::Canvas {
    int width;
    int height;
    std::string body;
    std::string bg = "#000000";  // last fillScreen colour

    SvgCanvas(int w, int h) : width(w), height(h) {
        body.reserve(8192);
    }

    void fillScreen(uint16_t color) override {
        bg = rgb565_to_hex(color);
    }

    void fillCircle(int cx, int cy, int r, uint16_t color) override {
        char buf[256];
        std::snprintf(buf, sizeof(buf),
            "  <circle cx='%d' cy='%d' r='%d' fill='%s'/>\n",
            cx, cy, r, rgb565_to_hex(color).c_str());
        body += buf;
    }

    void drawWideLine(float x0, float y0, float x1, float y1,
                      float radius, uint16_t color) override {
        // SVG strokes are centred on the path, so stroke-width =
        // M5GFX's radius × 2 (radius is the half-width).
        char buf[320];
        std::snprintf(buf, sizeof(buf),
            "  <line x1='%.2f' y1='%.2f' x2='%.2f' y2='%.2f' "
            "stroke='%s' stroke-width='%.2f' stroke-linecap='round'/>\n",
            x0, y0, x1, y1, rgb565_to_hex(color).c_str(), radius * 2.0f);
        body += buf;
    }

    void drawQuadBezier(float x0, float y0, float x1, float y1,
                        float x2, float y2,
                        float radius, uint16_t color) override {
        // Native SVG quadratic Bezier path — `M start Q ctl end`.
        // The browser/rsvg-convert renders this as a smooth curve
        // with proper round-cap stroke, matching what M5GFX's
        // drawBezier-with-y-offsets produces on the device.
        char buf[384];
        std::snprintf(buf, sizeof(buf),
            "  <path d='M %.2f %.2f Q %.2f %.2f %.2f %.2f' "
            "stroke='%s' stroke-width='%.2f' "
            "fill='none' stroke-linecap='round'/>\n",
            x0, y0, x1, y1, x2, y2,
            rgb565_to_hex(color).c_str(), radius * 2.0f);
        body += buf;
    }

    void drawString(const char *text, int cx, int cy,
                    uint16_t color, int size) override {
        // M5GFX size=1 ≈ 8 px line height; size=2 ≈ 12-14 px.
        // Approximate with a font-size that scales similarly.
        int font_px = (size <= 1) ? 8 : (4 + 6 * size);
        char buf[512];
        std::snprintf(buf, sizeof(buf),
            "  <text x='%d' y='%d' fill='%s' "
            "font-family='-apple-system, Helvetica, Arial, sans-serif' "
            "font-weight='700' font-size='%d' "
            "text-anchor='middle' dominant-baseline='central'>%s</text>\n",
            cx, cy, rgb565_to_hex(color).c_str(), font_px, text);
        body += buf;
    }

    std::string finish() const {
        char header[256];
        std::snprintf(header, sizeof(header),
            "<svg xmlns='http://www.w3.org/2000/svg' "
            "viewBox='0 0 %d %d' width='%d' height='%d'>\n"
            "  <rect width='%d' height='%d' fill='%s'/>\n",
            width, height, width, height, width, height, bg.c_str());
        return std::string(header) + body + "</svg>\n";
    }
};

} // namespace

int main(int argc, char **argv) {
    int width  = (argc > 1) ? std::atoi(argv[1]) : 128;
    int height = (argc > 2) ? std::atoi(argv[2]) : 128;
    const char *out = (argc > 3) ? argv[3] : "tools/preview_logo.svg";

    SvgCanvas canvas(width, height);
    display::drawLogo(canvas, width, height);

    std::string svg = canvas.finish();
    std::FILE *f = std::fopen(out, "w");
    if (!f) {
        std::fprintf(stderr, "Failed to open %s for writing\n", out);
        return 1;
    }
    std::fwrite(svg.data(), 1, svg.size(), f);
    std::fclose(f);

    std::printf("Wrote %s (%zu bytes, %d × %d)\n", out, svg.size(), width, height);
    return 0;
}
