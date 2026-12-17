#include "src/diag/safe_mode.h"
#include "src/diag/boot_log.h"
#include "src/hw/event_log.h"

#include <esp_attr.h>
#include <esp_system.h>

namespace safeMode {

namespace {

// RTC slow-memory variable. RTC_NOINIT_ATTR places it in a region of
// SRAM that's powered by RTC_PERIPH during deep sleep and across
// software resets — but is NOT zero-initialised on power-on like
// regular bss. The value after power-on is undefined.
//
// We use a 32-bit magic-prefixed counter to distinguish power-on
// (random value, no magic) from software reset (our value, magic
// present): the high 16 bits hold the magic; low 16 hold the count.
RTC_NOINIT_ATTR uint32_t s_rtcMagicCounter;

constexpr uint32_t MAGIC = 0xCAFE0000;
constexpr uint32_t MAGIC_MASK = 0xFFFF0000;
constexpr uint32_t COUNT_MASK = 0x0000FFFF;

bool     s_active           = false;
bool     s_initDone         = false;
uint32_t s_observedCounter  = 0;
bool     s_clearedThisBoot  = false;
uint32_t s_initMs           = 0;

uint32_t readCounter() {
    if ((s_rtcMagicCounter & MAGIC_MASK) != MAGIC) {
        // First boot since power-on (or RTC SRAM was corrupted).
        // Initialise to zero with the magic so subsequent reads work.
        s_rtcMagicCounter = MAGIC;
        return 0;
    }
    return s_rtcMagicCounter & COUNT_MASK;
}

void writeCounter(uint32_t count) {
    s_rtcMagicCounter = MAGIC | (count & COUNT_MASK);
}

}   // namespace

void init() {
    if (s_initDone) return;
    s_initDone = true;
    s_initMs   = millis();

    uint32_t count = readCounter();
    s_observedCounter = count;

    // Increment for this boot attempt. We persist the *attempted*
    // count, not the post-success count, because the whole point is
    // to catch crashes that prevent us from reaching "healthy".
    writeCounter(count + 1);

    if (count + 1 >= SAFE_MODE_THRESHOLD) {
        s_active = true;
        EVT_W("safeMode · ENTERED (boot %u/%u — crash loop suspected, "
              "last reset=%s)",
              (unsigned)(count + 1),
              (unsigned)SAFE_MODE_THRESHOLD,
              resetReasonStr(esp_reset_reason()));
    } else if (count > 0) {
        EVT_W("safeMode · boot %u/%u — previous boot reset=%s",
              (unsigned)(count + 1),
              (unsigned)SAFE_MODE_THRESHOLD,
              resetReasonStr(esp_reset_reason()));
    }
    // count == 0 → first boot since clear, no need to log
}

bool active() {
    return s_active;
}

uint32_t bootCounter() {
    return s_observedCounter;
}

void tick() {
    if (s_clearedThisBoot)      return;
    if (!s_initDone)            return;
    if (millis() - s_initMs < SAFE_MODE_CLEAR_MS) return;

    // We've been healthy for the clear window. Reset the counter.
    // Even if we entered safe mode this boot, we still clear —
    // because that means the operator either rolled back, fixed the
    // config, or it was a transient issue, and the next boot should
    // try the full stack again.
    writeCounter(0);
    s_clearedThisBoot = true;
    EVT_I("safeMode · counter cleared (healthy uptime ≥ %u s)",
          (unsigned)(SAFE_MODE_CLEAR_MS / 1000));
}

}   // namespace safeMode
