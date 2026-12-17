#include "src/ui/display.h"
#include "src/ui/canvas.h"
#include "src/core/features.h"

#if HEATSYNC_HAS_DISPLAY

#include <M5GFX.h>
#include <Arduino.h>

namespace {

M5GFX g_lcd;
bool  g_ready = false;

// Canvas adapter — forwards the abstract drawing primitives to
// M5GFX. The pure logic lives in logo.cpp; this file's only job is
// the on-device wiring + this thin glue layer.
struct M5Canvas final : public display::Canvas {
    void fillScreen(uint16_t color) override {
        g_lcd.fillScreen(color);
    }
    void fillCircle(int cx, int cy, int r, uint16_t color) override {
        g_lcd.fillCircle(cx, cy, r, color);
    }
    void drawWideLine(float x0, float y0, float x1, float y1,
                      float radius, uint16_t color) override {
        g_lcd.drawWideLine(x0, y0, x1, y1, radius, color);
    }
    void drawQuadBezier(float x0, float y0, float x1, float y1,
                        float x2, float y2,
                        float radius, uint16_t color) override {
        // M5GFX's drawBezier renders a single-pixel antialiased
        // curve. To get a thick stroke, draw the curve multiple
        // times stacked vertically — for a logo wave that's mostly
        // horizontal, this approximates a perpendicular-offset
        // stroke closely enough. (A proper offset-polygon would be
        // cleaner but ~20× the code for marginal visual gain.)
        int half = (int)(radius + 0.5f);
        for (int dy = -half; dy <= half; dy++) {
            g_lcd.drawBezier(
                (int32_t)x0, (int32_t)y0 + dy,
                (int32_t)x1, (int32_t)y1 + dy,
                (int32_t)x2, (int32_t)y2 + dy,
                color);
        }
    }
    void drawString(const char *text, int cx, int cy,
                    uint16_t color, int size) override {
        g_lcd.setTextColor(color);
        g_lcd.setTextSize(size);
        g_lcd.setTextDatum(middle_center);
        g_lcd.drawString(text, cx, cy);
    }
};

M5Canvas g_canvas;

} // namespace

namespace display {

void setup() {
    if (g_ready) return;

    if (!g_lcd.init()) {
        Serial.println(F("[display] M5GFX init failed — no LCD detected"));
        return;
    }

    // AtomS3R panel native orientation puts USB on the right when
    // viewed with rotation=1. We want USB at the bottom for typical
    // upright mounting / hand-held use — rotation=3 is the matching
    // 90°-counter-clockwise quarter turn.
    g_lcd.setRotation(3);
    g_lcd.setBrightness(140);  // ~55% — comfortable indoors
    g_ready = true;

    showLogo();
}

void showLogo() {
    if (!g_ready) return;
    drawLogo(g_canvas, g_lcd.width(), g_lcd.height());
}

void clear() {
    if (!g_ready) return;
    g_lcd.fillScreen(0x0000);
}

bool ready() { return g_ready; }
int  width()  { return g_ready ? g_lcd.width()  : 0; }
int  height() { return g_ready ? g_lcd.height() : 0; }

void fillScreen(uint16_t color565) {
    if (!g_ready) return;
    g_lcd.fillScreen(color565);
}

void drawCenteredText(const char *text, int cx, int cy,
                      uint16_t color565, int size) {
    if (!g_ready || !text) return;
    g_lcd.setTextColor(color565);
    g_lcd.setTextSize(size);
    g_lcd.setTextDatum(middle_center);
    g_lcd.drawString(text, cx, cy);
}

void drawText(const char *text, int x, int y,
              uint16_t color565, int size) {
    if (!g_ready || !text) return;
    g_lcd.setTextColor(color565);
    g_lcd.setTextSize(size);
    g_lcd.setTextDatum(top_left);
    g_lcd.drawString(text, x, y);
}

void fillRect(int x, int y, int w, int h, uint16_t color565) {
    if (!g_ready) return;
    g_lcd.fillRect(x, y, w, h, color565);
}

void setBrightness(uint8_t level) {
    if (!g_ready) return;
    g_lcd.setBrightness(level);
}

} // namespace display

#else  // HEATSYNC_HAS_DISPLAY

namespace display {
void setup()    {}
void showLogo() {}
void clear()    {}
bool ready()    { return false; }
int  width()    { return 0; }
int  height()   { return 0; }
void fillScreen(uint16_t)                            {}
void drawCenteredText(const char *, int, int, uint16_t, int) {}
void drawText(const char *, int, int, uint16_t, int) {}
void fillRect(int, int, int, int, uint16_t)          {}
void setBrightness(uint8_t)                          {}
} // namespace display

#endif
