#include "src/hw/status_led.h"
#include "config.h"
#include <Adafruit_NeoPixel.h>

static Adafruit_NeoPixel led(STATUS_LED_COUNT, STATUS_LED_PIN, NEO_GRB + NEO_KHZ800);
static LedState currentState = LED_BOOT;

static inline uint32_t scale(uint32_t c, uint8_t s) {
    uint8_t r = ((c >> 16) & 0xFF) * s / 255;
    uint8_t g = ((c >>  8) & 0xFF) * s / 255;
    uint8_t b = ( c        & 0xFF) * s / 255;
    return Adafruit_NeoPixel::Color(r, g, b);
}

// Cheap H→RGB at full S/V, then dimmed by caller.
static uint32_t hueToRgb(uint8_t h) {
    uint8_t r, g, b;
    if (h < 85)        { r = 255 - h * 3;  g = h * 3;        b = 0; }
    else if (h < 170)  { h -= 85;  r = 0;  g = 255 - h * 3;  b = h * 3; }
    else               { h -= 170; r = h * 3; g = 0;         b = 255 - h * 3; }
    return Adafruit_NeoPixel::Color(r, g, b);
}

void initStatusLed() {
    led.begin();
    led.setBrightness(255);
    led.clear();
    led.show();
}

void setLedState(LedState state) {
    currentState = state;
}

void setLedFault(const char *reason) {
    Serial.printf("[fault] %s\n", reason ? reason : "(unspecified)");
    currentState = LED_FAULT;
}

void blinkLed(uint32_t rgb, uint8_t count, uint16_t periodMs) {
    for (uint8_t i = 0; i < count; i++) {
        led.setPixelColor(0, rgb);
        led.show();
        delay(periodMs / 2);
        led.clear();
        led.show();
        delay(periodMs / 2);
    }
}

void updateStatusLed() {
    // 2026-06-12: disabled — RMT spinlock contention with WiFi/BLE on
    // the AtomS3R was causing IWDT crashes under sustained load. The
    // LED is informational only and HeatSync's typical install is
    // hidden inside a cupboard, so the loss is small.
    return;
    static uint32_t lastFrameMs = 0;
    uint32_t now = millis();
    if (now - lastFrameMs < 33) return;   // ~30 fps cap
    lastFrameMs = now;

    static uint8_t phase = 0;
    phase++;

    switch (currentState) {
        case LED_BOOT:
            // Setup() handles the boot flash directly via blinkLed().
            led.setPixelColor(0, 0);
            break;

        case LED_WIFI_CONFIG: {
            uint32_t c = hueToRgb(phase * 2);
            led.setPixelColor(0, scale(c, 60));
            break;
        }

        case LED_WIFI_OK: {
            // Gentle green heartbeat — sin-ish via triangle wave
            uint8_t t = phase;
            uint8_t v = t < 128 ? t : 255 - t;
            led.setPixelColor(0, scale(Adafruit_NeoPixel::Color(0, 255, 0), v / 4 + 8));
            break;
        }

        case LED_MQTT_CONNECTING: {
            // Blue breath
            uint8_t t = phase;
            uint8_t v = t < 128 ? t : 255 - t;
            led.setPixelColor(0, scale(Adafruit_NeoPixel::Color(0, 60, 255), v / 2 + 24));
            break;
        }

        case LED_MQTT_OK: {
            // Steady dim cyan — distinct from WIFI_OK heartbeat
            led.setPixelColor(0, Adafruit_NeoPixel::Color(0, 16, 28));
            break;
        }

        case LED_BUS_WARN: {
            // Slow amber pulse
            uint8_t t = phase;
            uint8_t v = t < 128 ? t : 255 - t;
            led.setPixelColor(0, scale(Adafruit_NeoPixel::Color(255, 140, 0), v / 2 + 24));
            break;
        }

        case LED_BLE_FRESH: {
            // Gentle purple breath — BLE temp coming through, injection live
            uint8_t t = phase;
            uint8_t v = t < 128 ? t : 255 - t;
            led.setPixelColor(0, scale(Adafruit_NeoPixel::Color(180, 60, 220), v / 3 + 18));
            break;
        }

        case LED_BLE_STALE: {
            // Slow amber — paired BLE sensor went silent, injection paused
            uint8_t t = phase;
            uint8_t v = t < 128 ? t : 255 - t;
            led.setPixelColor(0, scale(Adafruit_NeoPixel::Color(255, 180, 30), v / 3 + 16));
            break;
        }

        case LED_HOLD_AP: {
            // Fast blue blink — synchronised on/off
            led.setPixelColor(0, (phase / 4) & 1 ? Adafruit_NeoPixel::Color(0, 0, 200) : 0);
            break;
        }

        case LED_HOLD_RESET: {
            // Fast red blink
            led.setPixelColor(0, (phase / 4) & 1 ? Adafruit_NeoPixel::Color(200, 0, 0) : 0);
            break;
        }

        case LED_FAULT: {
            // Steady red breath
            uint8_t t = phase;
            uint8_t v = t < 128 ? t : 255 - t;
            led.setPixelColor(0, scale(Adafruit_NeoPixel::Color(255, 0, 0), v / 2 + 32));
            break;
        }
    }
    led.show();
}
