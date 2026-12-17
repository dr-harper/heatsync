#include "src/diag/boot_log.h"
#include "src/hw/event_log.h"

#include <Arduino.h>
#include <esp_heap_caps.h>
#include <esp_rom_sys.h>          // esp_rom_get_reset_reason
#include <Preferences.h>

namespace {

// RTC slow-memory checkpoint of last observed uptime. Survives software
// reset, watchdog reset, deep-sleep wake, AND a brownout that only
// resets the digital core. Does NOT survive chip-level reset (true
// power-on or a brownout deep enough to reset the analog block).
//
// MUST be RTC_NOINIT_ATTR, not RTC_DATA_ATTR. The latter gets re-loaded
// from the flash image on every boot (including soft reboots) by the
// ESP-IDF startup code's _init_rtc_data path, which defeats the entire
// "persists across resets" property. NOINIT leaves the values alone.
//
// Sentinel pair: write value + ~value so we can detect garbage on first
// boot or after corruption (RTC slow memory contains undefined data at
// chip power-on, not zero). If `s_lastUptimeMsRtc ^ s_lastUptimeMsRtc_inv`
// isn't 0xFFFFFFFF, treat it as no-prior-data.
RTC_NOINIT_ATTR uint32_t s_lastUptimeMsRtc;
RTC_NOINIT_ATTR uint32_t s_lastUptimeMsRtc_inv;

// Last loop tick where we wrote RTC slow memory. Rate-limit to 1 Hz —
// the write itself is RAM-cheap but the calls into loop() are at ~500 Hz
// and we don't need that resolution.
uint32_t s_lastRtcWriteMs = 0;
constexpr uint32_t RTC_WRITE_PERIOD_MS = 1000;

// Last loop tick where we wrote NVS uptime checkpoint. NVS writes are
// ~10 ms each and wear-leveled but we don't want to grind the partition,
// so 10 min cadence — enough to spot "device was up 30 min then died"
// without burning flash slots.
uint32_t s_lastNvsWriteMs = 0;
constexpr uint32_t NVS_WRITE_PERIOD_MS = 10UL * 60UL * 1000UL;

// NVS namespace for reset-reason histogram + persisted uptime. Separate
// from "heap" (heap_watch) so the data models stay independent — heap_watch
// can rewrite its slots without touching ours and vice versa.
constexpr const char *NVS_NS              = "rst";
constexpr const char *NVS_KEY_LAST_UPTIME = "lastUp";
constexpr const char *NVS_KEY_SUS_BROWN   = "susBrown";

// Convert a raw reset-reason code to the NVS key for its histogram slot.
// Static buffer is reused per call — caller must not retain the pointer
// across calls.
const char *histogramKey(int reason) {
    static char buf[6];
    snprintf(buf, sizeof(buf), "r%d", reason);
    return buf;
}

uint32_t readPrevUptimeRtc() {
    if ((s_lastUptimeMsRtc ^ s_lastUptimeMsRtc_inv) != 0xFFFFFFFFu) return 0;
    return s_lastUptimeMsRtc;
}

void writeUptimeRtc(uint32_t v) {
    s_lastUptimeMsRtc     = v;
    s_lastUptimeMsRtc_inv = ~v;
}

}   // namespace

const char *resetReasonStr(esp_reset_reason_t r) {
    switch (r) {
        case ESP_RST_POWERON:   return "power on";
        case ESP_RST_EXT:       return "external pin";
        case ESP_RST_SW:        return "software";
        case ESP_RST_PANIC:     return "panic (crash)";
        case ESP_RST_INT_WDT:   return "interrupt watchdog";
        case ESP_RST_TASK_WDT:  return "task watchdog";
        case ESP_RST_WDT:       return "other watchdog";
        case ESP_RST_DEEPSLEEP: return "deep sleep wake";
        case ESP_RST_BROWNOUT:  return "brownout";
        case ESP_RST_SDIO:      return "SDIO";
        // ESP-IDF v5.x added these — declared explicitly rather than
        // by name because Arduino-ESP32 3.3.x may not export the
        // enumerators in <esp_system.h> on every variant.
        case (esp_reset_reason_t)11: return "USB peripheral";
        case (esp_reset_reason_t)12: return "JTAG";
        case (esp_reset_reason_t)13: return "efuse error";
        case (esp_reset_reason_t)14: return "power glitch";
        case (esp_reset_reason_t)15: return "CPU lockup";
        default:                return "unknown";
    }
}

// Raw soc_reset_reason_t values, per esp32s3/rom/rtc.h:
//   1=CHIP_POWER_ON (also CHIP_BROWN_OUT, CHIP_SUPER_WDT — indistinguishable),
//   3=CORE_SW, 5=CORE_DEEP_SLEEP, 7=CORE_MWDT0, 8=CORE_MWDT1,
//   9=CORE_RTC_WDT, 11=CPU_MWDT0, 12=CPU_SW, 13=CPU_RTC_WDT,
//   15=SYS_BROWN_OUT, 16=SYS_RTC_WDT, 17=CPU_MWDT1, 18=SYS_SUPER_WDT,
//   19=SYS_CLK_GLITCH, 20=CORE_EFUSE_CRC, 21=CORE_USB_UART,
//   22=CORE_USB_JTAG, 23=CORE_PWR_GLITCH
const char *rawResetReasonStr(int r) {
    switch (r) {
        case 0:  return "no-reset";
        case 1:  return "power-on";    // also chip brownout, chip super-wdt — see comment above
        case 3:  return "core-sw";
        case 5:  return "deep-sleep";
        case 7:  return "core-mwdt0";
        case 8:  return "core-mwdt1";
        case 9:  return "core-rtc-wdt";
        case 11: return "cpu-mwdt0";
        case 12: return "cpu-sw";
        case 13: return "cpu-rtc-wdt";
        case 15: return "sys-brownout";
        case 16: return "sys-rtc-wdt";
        case 17: return "cpu-mwdt1";
        case 18: return "sys-super-wdt";
        case 19: return "sys-clk-glitch";
        case 20: return "core-efuse";
        case 21: return "core-usb-uart";
        case 22: return "core-usb-jtag";
        case 23: return "core-pwr-glitch";
        default: return "unknown";
    }
}

void logBootContext() {
    static bool emitted = false;
    if (emitted) return;
    emitted = true;

    // Both views of the reset cause. The IDF abstraction (esp_reset_reason)
    // is what other code asks for; the raw value (esp_rom_get_reset_reason)
    // is what the hardware actually saw and is more honest about ambiguity.
    const esp_reset_reason_t reasonIdf = esp_reset_reason();
    const int                reasonRaw = (int)esp_rom_get_reset_reason(0);

    const char *labelIdf = resetReasonStr(reasonIdf);
    const char *labelRaw = rawResetReasonStr(reasonRaw);

    // Recover persisted uptime checkpoints from before the reset. RTC
    // slow memory is fastest; NVS is the backstop for chip-level resets
    // that wipe RTC.
    const uint32_t lastRtcMs = readPrevUptimeRtc();
    uint32_t lastNvsMs = 0;
    {
        Preferences p;
        if (p.begin(NVS_NS, true)) {
            lastNvsMs = p.getUInt(NVS_KEY_LAST_UPTIME, 0);
            p.end();
        }
    }

    // Heuristic: device was running > 60 s, then rebooted with a reason
    // that looks clean (POWERON / unknown). Genuine operator power-cycles
    // on a 4-minute cadence aren't realistic — this is almost certainly
    // an unintended reset. Either a chip-level brownout that wiped RTC,
    // a transient that the hardware didn't classify, or an unobserved
    // crash. The "suspected brownout" tag captures the symptom; root
    // cause needs voltage telemetry or external supervision to confirm.
    const bool looksClean = (reasonIdf == ESP_RST_POWERON || reasonRaw == 1);
    const uint32_t bestPrevMs = lastRtcMs > lastNvsMs ? lastRtcMs : lastNvsMs;
    const bool suspectedBrownout = looksClean && bestPrevMs > 60000;

    // EVT level depends on whether the previous run ended cleanly.
    // Anything that maps to a panic / WDT / hardware-detected brownout
    // is dirty; so is a suspected (heuristic) brownout.
    const bool dirty =
        reasonIdf == ESP_RST_PANIC ||
        reasonIdf == ESP_RST_INT_WDT ||
        reasonIdf == ESP_RST_TASK_WDT ||
        reasonIdf == ESP_RST_WDT ||
        reasonIdf == ESP_RST_BROWNOUT ||
        reasonRaw == 15 ||   // SYS_BROWN_OUT
        reasonRaw == 19 ||   // SYS_CLK_GLITCH
        reasonRaw == 23 ||   // CORE_PWR_GLITCH
        suspectedBrownout;

    if (dirty) {
        EVT_W("boot · prev reset=%s (idf=%d) raw=%s (rtc=%d) prevUptime=%lus — investigate",
              labelIdf, (int)reasonIdf, labelRaw, reasonRaw,
              (unsigned long)(bestPrevMs / 1000));
    } else {
        EVT_I("boot · prev reset=%s (idf=%d) raw=%s (rtc=%d) prevUptime=%lus",
              labelIdf, (int)reasonIdf, labelRaw, reasonRaw,
              (unsigned long)(bestPrevMs / 1000));
    }

    if (suspectedBrownout) {
        EVT_W("boot · SUSPECTED BROWNOUT — was up %lus then reset with reason=%s. "
              "Chip-level brownouts look identical to power-on at this layer.",
              (unsigned long)(bestPrevMs / 1000), labelIdf);
    }

    // Heap snapshot at boot. minFree is == free here (it's the
    // running minimum since power-on), but recording it explicitly
    // gives us the baseline against which later minFree drops are
    // meaningful when reading the log back.
    const uint32_t freeNow   = (uint32_t)ESP.getFreeHeap();
    const uint32_t minFree   = (uint32_t)ESP.getMinFreeHeap();
    const uint32_t largest   = (uint32_t)ESP.getMaxAllocHeap();
    const uint32_t heapTotal = (uint32_t)ESP.getHeapSize();
    EVT_I("boot · heap free=%u min=%u largest=%u total=%u",
          (unsigned)freeNow, (unsigned)minFree,
          (unsigned)largest, (unsigned)heapTotal);

    // Bump the persistent histogram counters. Failure to open NVS is
    // non-fatal — we just lose this boot's slot. Try not to keep NVS
    // open for long; other code (heap_watch, config) wants it too.
    {
        Preferences p;
        if (!p.begin(NVS_NS, false)) {
            EVT_E("boot · histogram NVS begin('%s', RW) FAILED — counters not updated",
                  NVS_NS);
        } else {
            const char *key = histogramKey(reasonRaw);
            uint16_t before = p.getUShort(key, 0);
            size_t   wrote  = p.putUShort(key, before + 1);
            if (wrote == 0) {
                EVT_E("boot · histogram putUShort('%s', %u) returned 0 — write FAILED",
                      key, (unsigned)(before + 1));
            } else {
                EVT_I("boot · histogram[%s] %u→%u (wrote %u bytes)",
                      key, (unsigned)before, (unsigned)(before + 1), (unsigned)wrote);
            }
            if (suspectedBrownout) {
                uint16_t sb = p.getUShort(NVS_KEY_SUS_BROWN, 0);
                p.putUShort(NVS_KEY_SUS_BROWN, sb + 1);
            }
            // Reset the NVS uptime checkpoint — next time we hit
            // NVS_WRITE_PERIOD_MS in loop we'll write a fresh value.
            // Leaving the stale value would inflate the "was up Xs"
            // detection on a CLEAN reboot.
            p.putUInt(NVS_KEY_LAST_UPTIME, 0);
            p.end();
        }
    }

    // Clear the RTC slow-memory checkpoint so the next genuine reboot
    // starts from a known-zero baseline. If the next reset wipes RTC
    // anyway, the NVS backstop above still tells us what we need.
    writeUptimeRtc(0);
}

void bootLogUpdateUptime(uint32_t nowMs) {
    // RTC slow memory — cheap, frequent (1 Hz).
    if (nowMs - s_lastRtcWriteMs >= RTC_WRITE_PERIOD_MS) {
        s_lastRtcWriteMs = nowMs;
        writeUptimeRtc(nowMs);
    }

    // NVS — expensive (~10 ms write), infrequent (10 min). Acts as the
    // backstop when a chip-level reset wipes RTC. Once-per-10-minutes
    // is ~144 writes/day per slot — well within NVS wear-leveling
    // tolerance over the device's expected lifetime.
    if (nowMs - s_lastNvsWriteMs >= NVS_WRITE_PERIOD_MS) {
        s_lastNvsWriteMs = nowMs;
        Preferences p;
        if (p.begin(NVS_NS, false)) {
            p.putUInt(NVS_KEY_LAST_UPTIME, nowMs);
            p.end();
        }
    }
}

size_t resetHistogramAppendJson(char *buf, size_t bufSize) {
    if (!buf || bufSize < 3) return 0;

    Preferences p;
    if (!p.begin(NVS_NS, true)) {
        // Namespace doesn't exist yet → empty histogram.
        int n = snprintf(buf, bufSize, "{}");
        return (n < 0 || (size_t)n >= bufSize) ? 0 : (size_t)n;
    }

    size_t pos = 0;
    int    written = snprintf(buf + pos, bufSize - pos, "{");
    if (written < 0 || (size_t)written >= bufSize - pos) { p.end(); return 0; }
    pos += written;

    bool first = true;
    auto emit = [&](const char *label, uint16_t value) -> bool {
        if (value == 0) return true;
        const char *sep = first ? "" : ",";
        int n = snprintf(buf + pos, bufSize - pos, "%s\"%s\":%u", sep, label, value);
        if (n < 0 || (size_t)n >= bufSize - pos) return false;
        pos += n;
        first = false;
        return true;
    };

    // Walk every raw reset-reason code that the ESP32-S3 documents. Most
    // will be zero and skipped. Listing them explicitly (rather than
    // iterating NVS keys) keeps the JSON shape stable and avoids the
    // raw esp_nvs_iterator_t dance.
    const int knownReasons[] = {
        1, 3, 5, 7, 8, 9, 11, 12, 13, 15, 16, 17, 18, 19, 20, 21, 22, 23
    };
    for (int r : knownReasons) {
        uint16_t count = p.getUShort(histogramKey(r), 0);
        if (!emit(rawResetReasonStr(r), count)) { p.end(); return 0; }
    }

    // Heuristic-detected suspected-brownout counter. Independent of
    // hardware-reported reset reason — increments when the device
    // rebooted after running >60s with a reason that looks like
    // clean power-on.
    uint16_t sb = p.getUShort(NVS_KEY_SUS_BROWN, 0);
    if (sb && !emit("susBrown", sb)) { p.end(); return 0; }

    p.end();

    int n = snprintf(buf + pos, bufSize - pos, "}");
    if (n < 0 || (size_t)n >= bufSize - pos) return 0;
    pos += n;
    return pos;
}
