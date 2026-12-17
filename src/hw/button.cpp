#include "src/hw/button.h"
#include "config.h"

static ButtonHandler handler_;
static bool      pressed_      = false;
static uint32_t  pressStartMs_ = 0;
static uint32_t  lastChangeMs_ = 0;
static uint32_t  shortCount_   = 0;
static uint32_t  longCount_    = 0;
static uint32_t  veryLongCount_= 0;
static constexpr uint32_t DEBOUNCE_MS         = 30;
static constexpr uint32_t LONG_PRESS_MS       = 3000;
static constexpr uint32_t VERY_LONG_PRESS_MS  = 10000;

void initButton(ButtonHandler handler) {
    pinMode(BUTTON_PIN, INPUT);   // ATOM has hardware pull-up
    handler_ = std::move(handler);
}

uint32_t buttonHoldMs() {
    return pressed_ ? (millis() - pressStartMs_) : 0;
}

void updateButton() {
    uint32_t now = millis();
    bool raw = digitalRead(BUTTON_PIN) == LOW;   // Active low

    if (raw != pressed_) {
        if (now - lastChangeMs_ < DEBOUNCE_MS) return;
        lastChangeMs_ = now;

        if (raw) {
            // Newly pressed
            pressed_ = true;
            pressStartMs_ = now;
        } else {
            // Newly released — classify the gesture
            uint32_t held = now - pressStartMs_;
            pressed_ = false;
            if (!handler_) return;

            if (held >= VERY_LONG_PRESS_MS) {
                veryLongCount_++;
                handler_(BTN_VERY_LONG_PRESS);
            } else if (held >= LONG_PRESS_MS) {
                longCount_++;
                handler_(BTN_LONG_PRESS);
            } else if (held >= DEBOUNCE_MS) {
                shortCount_++;
                handler_(BTN_SHORT_PRESS);
            }
        }
    }
}

bool     buttonRawPressed()         { return digitalRead(BUTTON_PIN) == LOW; }
uint32_t buttonShortPressCount()    { return shortCount_; }
uint32_t buttonLongPressCount()     { return longCount_; }
uint32_t buttonVeryLongPressCount() { return veryLongCount_; }
uint32_t buttonLastEdgeMs()         { return lastChangeMs_; }
