#include "src/diag/core0_hog_sampler.h"

#include <Arduino.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <string.h>

namespace core0HogSampler {

namespace {

// 2026-06-15: bumped ring from 6.4s to 32s to cover the full
// 30-second TWDT countdown. The earlier 6.4s window kept showing
// IDLE0=30-32 right before each panic — which contradicts the
// "idle task starved" interpretation. The hog happens earlier than
// 6.4s, OR not at all (in which case the WDT reset itself is
// blocked on a spinlock). A 32s window will distinguish those.
constexpr uint32_t SAMPLE_PERIOD_MS = 200;        // ~5 samples/s
constexpr uint32_t REPORT_PERIOD_MS = 5000;       // emit summary every 5 s
constexpr uint16_t RING_SIZE        = 160;        // 160 × 200ms = 32s window

// Ring buffer per core. 2026-06-15: split into core0/core1 because
// the loopTask runs on core 1, and IDLE0 sampling kept showing
// IDLE0=30/32 right before every panic. That meant we were looking
// at the WRONG core. TWDT requires IDLE0, IDLE1, AND loopTask all
// to reset in 30s; the panic just shows whichever task was running
// on the core where the ISR fired (usually core 0).
struct Sample {
    char     name0[configMAX_TASK_NAME_LEN];   // task on core 0
    char     name1[configMAX_TASK_NAME_LEN];   // task on core 1
    uint32_t ms;
};

Sample   s_ring[RING_SIZE];
uint16_t s_ringHead     = 0;
uint32_t s_lastReportMs = 0;

// Snapshot eTaskGetState across all tasks; return the name of the one
// that is currently eRunning on `targetCore`. Returns "(none)" if no
// task reports as running there at this exact moment (rare — usually
// IDLEx fills the gap).
//
// We use uxTaskGetSystemState which gives us a snapshot in one call;
// per-task xTaskGetState would let us iterate but doesn't tell us
// which core a task is *currently* on. The snapshot's eCurrentState
// already reflects "running" only for the task literally executing
// at sample time, but it doesn't expose core affinity directly. We
// rely on the FreeRTOS extension to read pxCurrentTCB[core] — that's
// what xTaskGetCurrentTaskHandleForCore() does.
const char *whichTaskOnCore(BaseType_t core) {
    TaskHandle_t h = xTaskGetCurrentTaskHandleForCore(core);
    if (!h) return "(none)";
    const char *n = pcTaskGetName(h);
    return n ? n : "(?)";
}

// Build histogram of which task ran on `core` over the ring buffer.
struct Hist { char name[configMAX_TASK_NAME_LEN]; uint16_t count; };

static void buildHist(int core, Hist *hist, uint8_t *histCount) {
    *histCount = 0;
    for (uint16_t i = 0; i < RING_SIZE; i++) {
        const char *n = (core == 0) ? s_ring[i].name0 : s_ring[i].name1;
        if (n[0] == 0) continue;
        bool found = false;
        for (uint8_t h = 0; h < *histCount; h++) {
            if (strcmp(hist[h].name, n) == 0) {
                hist[h].count++;
                found = true;
                break;
            }
        }
        if (!found && *histCount < 8) {
            strncpy(hist[*histCount].name, n, configMAX_TASK_NAME_LEN);
            hist[*histCount].name[configMAX_TASK_NAME_LEN - 1] = 0;
            hist[*histCount].count = 1;
            (*histCount)++;
        }
    }
    // Sort descending by count.
    for (uint8_t i = 1; i < *histCount; i++) {
        Hist key = hist[i];
        int8_t j = i - 1;
        while (j >= 0 && hist[j].count < key.count) {
            hist[j + 1] = hist[j];
            j--;
        }
        hist[j + 1] = key;
    }
}

void IRAM_ATTR samplerTask(void *) {
    TickType_t lastWake = xTaskGetTickCount();
    for (;;) {
        const char *running0 = whichTaskOnCore(0);
        const char *running1 = whichTaskOnCore(1);
        const uint32_t now = millis();
        strncpy(s_ring[s_ringHead].name0, running0, configMAX_TASK_NAME_LEN);
        s_ring[s_ringHead].name0[configMAX_TASK_NAME_LEN - 1] = 0;
        strncpy(s_ring[s_ringHead].name1, running1, configMAX_TASK_NAME_LEN);
        s_ring[s_ringHead].name1[configMAX_TASK_NAME_LEN - 1] = 0;
        s_ring[s_ringHead].ms = now;
        s_ringHead = (s_ringHead + 1) % RING_SIZE;

        if (now - s_lastReportMs >= REPORT_PERIOD_MS) {
            s_lastReportMs = now;
            Hist hist0[8] = {}, hist1[8] = {};
            uint8_t hc0 = 0, hc1 = 0;
            buildHist(0, hist0, &hc0);
            buildHist(1, hist1, &hc1);

            char line[384];
            const unsigned secs = (unsigned)(RING_SIZE * SAMPLE_PERIOD_MS / 1000);
            int off = snprintf(line, sizeof(line),
                               "[core-hog] last_%us(N=%u) core0:", secs, (unsigned)RING_SIZE);
            for (uint8_t h = 0; h < hc0 && off < (int)sizeof(line) - 32; h++) {
                off += snprintf(line + off, sizeof(line) - off,
                                " %s=%u", hist0[h].name, (unsigned)hist0[h].count);
            }
            off += snprintf(line + off, sizeof(line) - off, " | core1:");
            for (uint8_t h = 0; h < hc1 && off < (int)sizeof(line) - 32; h++) {
                off += snprintf(line + off, sizeof(line) - off,
                                " %s=%u", hist1[h].name, (unsigned)hist1[h].count);
            }
            Serial.println(line);
        }

        vTaskDelayUntil(&lastWake, pdMS_TO_TICKS(SAMPLE_PERIOD_MS));
    }
}

}  // namespace

void start() {
    // 2026-06-15: re-pinned sampler to CORE 0. The earlier core-1
    // pinning was a mistake — when sampling core 1 from a task running
    // ON core 1, xTaskGetCurrentTaskHandleForCore(1) returns the
    // sampler itself. Sampling from the OPPOSITE core lets us catch
    // whoever is hogging core 1 (where loopTask + many heavy tasks
    // live). Priority 19 keeps us out of wifi (23) / nimble (21) /
    // esp_timer (22) so we don't starve them, but above tcpip (18).
    BaseType_t r = xTaskCreatePinnedToCore(
        samplerTask,
        "hog-sampler",
        3072,
        nullptr,
        19,
        nullptr,
        0);   // pinned to core 0
    if (r != pdPASS) {
        Serial.println(F("[core-hog] FAILED to start sampler task"));
    } else {
        Serial.printf("[core-hog] started — sampling cores 0 AND 1 every %u ms, "
                      "reporting every %u ms (window=%u s)\n",
                      (unsigned)SAMPLE_PERIOD_MS,
                      (unsigned)REPORT_PERIOD_MS,
                      (unsigned)(RING_SIZE * SAMPLE_PERIOD_MS / 1000));
    }
}

}  // namespace core0HogSampler
