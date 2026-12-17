/*
 * HeatSync — Your Samsung heat pump, talking to everything else.
 *
 * Standalone Arduino service for Samsung NASA-protocol heat pumps. Decodes
 * the F1/F2 bus, exposes the unit to Home Assistant via MQTT, can inject
 * BLE-sourced room temperatures, and runs local load compensation.
 *
 * A friendlier, self-contained alternative to the ESPHome-based
 * `omerfaruk-aran/esphome_samsung_hvac_bus`, whose NASA parser is vendored
 * here under `src/nasa/` (MIT, see UPSTREAM.md).
 *
 * Hardware:
 *   - M5Stack ATOM S3 Lite (ESP32-S3FN8, 8 MB flash, native USB-CDC)
 *   - M5Stack Atomic RS485 Base (F1/F2 to indoor unit terminal block)
 *
 * Build:
 *   - Arduino-ESP32 core (>= 3.0)
 *   - Board: M5AtomS3 (FQBN esp32:esp32:m5stack_atoms3)
 *   - Partition: min_spiffs (dual 1.87 MB OTA slots; the upper 4 MB of
 *     the 8 MB flash is unused until Phase 2 swaps in a custom CSV)
 *   - Libraries (Library Manager):
 *       Adafruit NeoPixel  >= 1.12.0
 *       PubSubClient       >= 2.8
 *       NimBLE-Arduino     >= 2.5.0
 *   (DNSServer, WebServer, ESPmDNS, Preferences ship with Arduino-ESP32.)
 *
 * First boot:
 *   1. Connect to "HeatSync-Setup" WiFi (pass: heatsync)
 *   2. Confirm bus is wired + pick your WiFi in the captive portal
 *   3. Visit http://heatsync.local (default password: heatsync)
 *   4. Walk through the setup wizard for MQTT + Home Assistant
 *
 * See PLAN.md for the full project plan and roadmap.
 */

#include <WiFi.h>
#include "config.h"
#include "esp_heap_caps.h"
#include "esp_chip_info.h"
#include "esp_efuse.h"
#include "esp_log.h"
#if HEATSYNC_BLE_ENABLED
#include <NimBLEDevice.h>
#endif
#include "src/core/persistence.h"
#include "src/hw/status_led.h"
#include "src/net/wifi_setup.h"
#include "src/net/net_resource.h"
#include "src/net/https_worker.h"
#include "src/diag/boot_log.h"
#include "src/diag/stack_watch.h"
#include "src/diag/safe_mode.h"
#include "src/diag/watchdog.h"
#include "src/diag/coredump.h"
#include "src/diag/heap_watch.h"
#include "src/diag/psram_probe.h"
#include "src/diag/core0_hog_sampler.h"
#include "src/diag/telemetry.h"
#include "src/diag/event_ring.h"
#include "src/core/ota_state.h"
#include "src/dhw/scheduler.h"
#include "src/model/heat_pump.h"
#include "src/heat/load_comp.h"
#include "src/heat/virtual_setpoint.h"
#include "src/energy/cost.h"
#include "src/web/web_server.h"
#include "src/bus/bus.h"
#include "src/bus/bus_f3f4.h"
#include "src/ha/ha_bridge.h"
#include "src/ha/mqtt_client.h"
#include "src/hw/button.h"
#include "src/ble/ble_sensor.h"
#include "src/ui/display.h"
#include "src/ui/display_state.h"
#include "src/ble/room_temp_injector.h"
#include "src/bus/bus_sniffer.h"
#include "src/hw/event_log.h"
#include "src/net/weather.h"
#include "src/net/updater.h"
#include "src/net/carbon.h"
#include "src/net/octopus_agile.h"
#include "src/security/tls_mem.h"
#include "src/analysis/heat_loss.h"
#include "src/analysis/baseline.h"
#include "src/analysis/dhw_model.h"
#include <esp_freertos_hooks.h>

HvacConfig hvacConfig;
HaBridge   haBridge;       // SerialBusTarget + MQTT/HA publisher

// ─── Per-core CPU load via idle-task hooks ────────────────────────────
// The ESP32's FreeRTOS IDLE task runs on each core whenever no other
// task is runnable. Registering a hook lets us count how often IDLE
// gets to run — high count = lots of idle = low CPU load. The hook
// must be a non-blocking `bool` return (true = call again next time).
//
// Why this matters here: the main Arduino loopTask used to spin on
// Core 1 without yielding, pegging that core at 100% load. We added
// vTaskDelay() at the bottom of loop() (see below) to fix that; this
// counter lets us prove it worked — `cpuLoad1` should drop from ~100
// to whatever the real workload demands.
//
// Calibration: at boot, before WiFi/BLE start, we sample the idle
// rate over a fixed window. That sets the 100%-idle baseline. Once
// running, we sample the delta every 5 s and derive load% from the
// ratio.
static volatile uint32_t idleTicks[2]    = {0, 0};
static uint32_t          idleBaseline[2] = {0, 0};   // ticks per 5 s @ 100% idle
static uint32_t          idleSampleAt    = 0;
static uint32_t          idleSamplePrev[2] = {0, 0};
volatile float           cpuLoad[2]      = {0.0f, 0.0f};

// volatile-T++ is deprecated in C++20 (the IDF 5.5 toolchain on
// Arduino-ESP32 3.3.x is stricter than 3.0.x's gnu++17). Use the
// atomic builtin with relaxed ordering — these are pure statistics
// counters read on a much slower cadence than they're incremented,
// so we don't need any memory-ordering guarantees.
static bool IRAM_ATTR idleHook0() { __atomic_fetch_add(&idleTicks[0], 1, __ATOMIC_RELAXED); return true; }
static bool IRAM_ATTR idleHook1() { __atomic_fetch_add(&idleTicks[1], 1, __ATOMIC_RELAXED); return true; }

static void calibrateIdleBaseline() {
    // 500 ms window with nothing else running yet. Scaled ×10 to get
    // per-5-second baseline that matches our normal sampling cadence.
    uint32_t before0 = idleTicks[0], before1 = idleTicks[1];
    delay(500);
    idleBaseline[0] = (idleTicks[0] - before0) * 10;
    idleBaseline[1] = (idleTicks[1] - before1) * 10;
    Serial.printf("[cpu] idle baseline: core0=%lu, core1=%lu ticks/5s\n",
                  (unsigned long)idleBaseline[0], (unsigned long)idleBaseline[1]);
}

static void sampleCpuLoad(uint32_t now) {
    if (now - idleSampleAt < 5000) return;
    idleSampleAt = now;
    uint32_t cur0 = idleTicks[0], cur1 = idleTicks[1];
    uint32_t d0 = cur0 - idleSamplePrev[0];
    uint32_t d1 = cur1 - idleSamplePrev[1];
    idleSamplePrev[0] = cur0;
    idleSamplePrev[1] = cur1;
    // load% = 100 * (1 - idle_rate / max_idle_rate). Clamp to [0,100].
    auto compute = [](uint32_t delta, uint32_t baseline) {
        if (baseline == 0) return 0.0f;
        float r = 1.0f - ((float)delta / (float)baseline);
        if (r < 0.0f) r = 0.0f;
        if (r > 1.0f) r = 1.0f;
        return r * 100.0f;
    };
    cpuLoad[0] = compute(d0, idleBaseline[0]);
    cpuLoad[1] = compute(d1, idleBaseline[1]);
}

// Main-loop heartbeat. Incremented at the top of loop(); read by
// /api/system. If this stops advancing while the device is still
// responsive at the network layer (ICMP) the main loop is stalled.
volatile uint32_t loopCounter = 0;
volatile uint32_t loopLastMs  = 0;

// Longest gap between consecutive loop iterations since the last
// diagnostic publish. Reset to 0 by HaBridge::publishDiagnostics()
// after each emit, so it's a rolling per-window max. A high value
// (>1000 ms) means SOMETHING in the loop blocked for that long —
// usually mbedTLS, MQTT publish-during-disconnect, or a stuck
// WebServer client read.
volatile uint32_t longestLoopBlockMs = 0;

static constexpr uint32_t BUS_WARN_AGE_MS = 60000;

static void driveLed() {
    // Button-hold feedback takes priority — the user is mid-gesture.
    uint32_t held = buttonHoldMs();
    if (held >= 10000) { setLedState(LED_HOLD_RESET); return; }
    if (held >= 3000)  { setLedState(LED_HOLD_AP);    return; }

    if (WiFi.status() != WL_CONNECTED) { setLedState(LED_WIFI_CONFIG); return; }
    if (mqtt::getState() == mqtt::Disabled) { setLedState(LED_WIFI_OK); return; }
    if (!mqtt::isConnected()) { setLedState(LED_MQTT_CONNECTING); return; }

    const BusStats &bs = getBusStats();
    if (bs.packetsOk > 0 && (millis() - bs.lastPacketMs) > BUS_WARN_AGE_MS) {
        setLedState(LED_BUS_WARN);
        return;
    }

    // BLE injection state takes precedence over the resting cyan once enabled.
    const InjectStatus &is = getInjectStatus();
    if (is.state == InjectState::Stale)  { setLedState(LED_BLE_STALE); return; }
    if (is.state == InjectState::Active) { setLedState(LED_BLE_FRESH); return; }

    setLedState(LED_MQTT_OK);
}


static void onButtonGesture(ButtonEvent e) {
    switch (e) {
        case BTN_SHORT_PRESS:
            Serial.println(F("[btn] short press"));
            display::state::onButtonShortPress();   // cycle display page (ADR-009)
            break;
        case BTN_LONG_PRESS:
            Serial.println(F("[btn] long press — re-entering WiFi config"));
            requestApMode();   // reboots
            break;
        case BTN_VERY_LONG_PRESS:
            Serial.println(F("[btn] very long press — FACTORY RESET"));
            factoryReset();    // reboots
            break;
    }
}

void setup() {
    Serial.begin(115200);
    delay(300);
    Serial.println(F("\n=== HeatSync starting ==="));
    Serial.printf("[fw] v%s\n", FW_VERSION);

    // Install PSRAM-backed mbedtls heap hook FIRST, before any WiFi
    // / mbedtls activity. Routes large TLS allocations (record
    // buffers, cert chain) to PSRAM, keeping AES contexts + bignum
    // scratch in internal RAM. Retires the 35 KB largest-contiguous-
    // block gate every HTTPS caller had to skip. See
    // src/security/tls_mem.h + workflow output wpy1glghv.
    // One-line revert: comment this call out.
    security::tls_mem::install();

    // 2026-06-14: silence mDNS error logs to prevent a NASTY abort()
    // cascade observed multiple times today on v12/v13/v14. mDNS receive
    // callback fails to allocate (internal SRAM tight under load), then
    // fires its HOOK_MALLOC_FAILED macro which logs via ESP_LOGE. The
    // ESP_LOGE path goes through newlib stdio → uart_write →
    // _lock_acquire_recursive → lock_init_generic → xSemaphoreCreateMutex
    // — and THAT allocation also fails, hitting an abort() inside
    // newlib's locks.c. The error-log call literally crashes the chip
    // because the OOM that triggered it is still active when the log
    // path tries to allocate its own mutex. v14 attempted to suppress
    // "mdns" tag but the offending file uses "mdns_networking" — each
    // mDNS .c file declares its own TAG. Suppress every one. Harmless,
    // we don't read mDNS logs anyway.
    esp_log_level_set("mdns_networking", ESP_LOG_NONE);
    esp_log_level_set("mdns_receive",    ESP_LOG_NONE);
    esp_log_level_set("mdns_service",    ESP_LOG_NONE);
    esp_log_level_set("mdns_responder",  ESP_LOG_NONE);
    esp_log_level_set("mdns_pcb",        ESP_LOG_NONE);
    esp_log_level_set("mdns_utils",      ESP_LOG_NONE);
    esp_log_level_set("mdns_querier",    ESP_LOG_NONE);
    esp_log_level_set("mdns_netif",      ESP_LOG_NONE);
    esp_log_level_set("mdns_networking_socket", ESP_LOG_NONE);
    esp_log_level_set("mdns",            ESP_LOG_NONE);

    // CPU clock left at the Arduino-ESP32 default (240 MHz).
    //
    // v0.8.21 dropped this to 80 MHz on the theory that the digital
    // cores running flat-out were the heat source. The bare-metal
    // baseline test (tools/temp_baseline/, see ADR-002) disproved
    // that — temp sensor reads ~80 °C with NO firmware running, the
    // remaining ~9 °C is WiFi PA + sensor self-bias on this specific
    // die. Meanwhile, JSON serialisation and HTTP response throughput
    // were ~3× slower at 80 MHz, making the web UI feel sluggish.
    // Reverted to default for the throughput win.
    Serial.printf("[cpu] clock = %lu MHz (default)\n",
                  (unsigned long)getCpuFrequencyMhz());

    // Register idle hooks BEFORE other tasks start, then calibrate
    // the baseline tick rate. Done here while only the Arduino
    // loopTask + IDLE tasks exist, so the baseline reflects pure
    // idle (no WiFi/BLE/MQTT taking cycles).
    esp_register_freertos_idle_hook_for_cpu(idleHook0, 0);
    esp_register_freertos_idle_hook_for_cpu(idleHook1, 1);
    calibrateIdleBaseline();

    // 2026-06-13: initStatusLed() corrupts OPI PSRAM (bit-6 stuck high
    // on writeback). Confirmed via bisect — probe before this call =
    // CLEAN, probe after = CORRUPT. updateStatusLed() is already a no-op
    // since 2026-06-12 (RMT spinlock crashes), so the LED is unused.
    // Skipping init+blinkLed avoids the corruption entirely.
    // initStatusLed();
    initButton(onButtonGesture);
    // blinkLed(0x202020, 3, 200);   // White boot flash — same trigger

    eventLogInit();
    EVT_I("boot · HeatSync v%s", FW_VERSION);
    logBootContext();              // reset reason + heap snapshot — see src/diag/boot_log.h
    coredumpLogPresenceAtBoot();   // surface "dump waiting to be pulled" warnings
    safeMode::init();              // crash-loop detection (must run before any risky init)
    // NOTE: watchdogSetup() is intentionally deferred to AFTER
    // setupWiFi() — setupWiFi blocks waiting for STA + DHCP, which on
    // a cold-boot association can exceed the 30s TWDT timeout and
    // erroneously panic before we ever reach loop(). v0.9.1-67 hit
    // this exact failure mode on first flash. The few seconds between
    // boot and watchdog-arm are acceptable: the IDF default WDT still
    // monitors the IDLE tasks, and if we wedge in setup we'd be stuck
    // either way.

    // Mark this OTA image valid immediately — bypasses the normal 5-30 s
    // rollback-safety delay. Done here during the ADR-008 phase 3
    // bring-up where rapid dev-iteration OTAs were silently rolling
    // back. TODO: remove once we're shipping stable AtomS3R builds and
    // can restore the rollback safety net.
    markOtaValidImmediately();

    // Chip + PSRAM diagnostics. ADR-008 phase 3 needs to nail down
    // whether the AtomS3R's PSRAM is being detected, and if not, why.
    {
        esp_chip_info_t info;
        esp_chip_info(&info);
        // efuse package version. AtomS3R should report 1 (LGA56-PICO)
        // per the M5GFX board-detection logic. Anything else means
        // we've got a different package — probably a regular AtomS3.
        uint32_t pkg_ver = esp_efuse_get_pkg_ver();
        EVT_I("chip · model=%s rev=%d cores=%d pkg_ver=%u flash=%uKB",
              ESP.getChipModel(), ESP.getChipRevision(),
              (int)info.cores, (unsigned)pkg_ver,
              (unsigned)(ESP.getFlashChipSize() / 1024));

        bool psram_ok = psramInit();
        EVT_I("psram · init=%s found=%s size=%uKB heapCapsSpiramFree=%uKB",
              psram_ok ? "ok" : "FAIL",
              psramFound() ? "yes" : "no",
              (unsigned)(ESP.getPsramSize() / 1024),
              (unsigned)(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024));
    }

    // (ADR-008 phase 3b: a "drain PSRAM over WiFi+BT init" workaround
    // was attempted here and reverted — the heap_caps_malloc walk
    // itself corrupted PSRAM metadata. The right fix is at the IDF
    // sdkconfig layer, not in app code. See ADR-008 phase 3b status.)

    // LCD splash — appears within ~100 ms so the user sees something
    // immediate while WiFi / BLE / bus init continues underneath.
    // No-op on builds without HEATSYNC_HAS_DISPLAY.
    display::setup();

    loadHvacConfig(hvacConfig);
    Serial.printf("[cfg] device name: %s\n", hvacConfig.deviceName);

    // loadHvacConfig opens Preferences/NVS — anything that depends on
    // NVS must run AFTER it. heap_watch's all-time record load reads
    // its own NVS namespace; it has to come after loadHvacConfig or
    // the first read returns sentinels.
    heapWatch::loadAllTimeFromNvs();

    // Bind the display state machine to the loaded config (ADR-009).
    // Applies the user's brightness + enabled-pages immediately so
    // first paint matches preferences. Re-call from the /api/display
    // POST handler whenever config changes.
    display::state::bindConfig(hvacConfig);

    { heapWatch::Phase _p("setup::wifi");        setupWiFi(haBridge); }
    watchdogSetup();

    // Safe-mode gate. If we're booting after >= 3 crashes, skip every
    // subsystem that could be the cause: bus / BLE / MQTT / HTTPS /
    // domain models. Keep WiFi + WebServer so the operator can
    // diagnose and roll back. See src/diag/safe_mode.h.
    if (!safeMode::active()) {
        // Phase markers around each setup step — catches the
        // catastrophic boot-time heap dip (heap_watch saw 96 B / 2.7 KB
        // free with phase=(idle) because no tick was running yet).
        { heapWatch::Phase _p("setup::busSniffer");   setupBusSniffer();    }
        { heapWatch::Phase _p("setup::bus");          setupBus(&haBridge);  }
        { heapWatch::Phase _p("setup::busF3F4");      setupBusF3F4();       }
        setWritesEnabled(hvacConfig.writesEnabled);
        { heapWatch::Phase _p("setup::mqtt");         mqtt::setup(hvacConfig); }
        { heapWatch::Phase _p("setup::haBridge");     haBridge.setup(hvacConfig); }
        mqtt::onConnect([] { haBridge.onMqttConnected(); });
        { heapWatch::Phase _p("setup::ble");          setupBle();            }
        { heapWatch::Phase _p("setup::roomTempInj");  setupRoomTempInjector(haBridge, hvacConfig); }
        { heapWatch::Phase _p("setup::netResource");  net_resource::setup(); }
        { heapWatch::Phase _p("setup::httpsWorker");  httpsWorkerSetup();    }
        { heapWatch::Phase _p("setup::weather");      setupWeather(hvacConfig); }
        { heapWatch::Phase _p("setup::updater");      setupUpdater(hvacConfig); }
        { heapWatch::Phase _p("setup::carbon");       setupCarbon(hvacConfig); }
        { heapWatch::Phase _p("setup::heatPump");     heat_pump::setup(haBridge); }
        { heapWatch::Phase _p("setup::dhwSched");     dhw_scheduler::setup(hvacConfig, haBridge); }
        { heapWatch::Phase _p("setup::loadComp");     load_comp::setup(hvacConfig, haBridge); }
        { heapWatch::Phase _p("setup::virtualSp");    virtual_setpoint::setup(hvacConfig, haBridge); }
        { heapWatch::Phase _p("setup::energyCost");   energy_cost::setup(hvacConfig, haBridge); }
        { heapWatch::Phase _p("setup::heatLoss");     setupHeatLoss();       }
        { heapWatch::Phase _p("setup::dhwModel");     dhw_model::setup();
                                                       dhw_model::loadFromNvs(); }
        { heapWatch::Phase _p("setup::baseline");     baseline::loadFromNvs(); }
    }
    { heapWatch::Phase _p("setup::webServer");        setupWebServer(hvacConfig, haBridge); }

    // PSRAM integrity probe — disposable diagnostic. Skipped when
    // PSRAM is disabled (HEATSYNC_DISABLE_PSRAM=1 build) — the probe
    // would just fail to allocate 128 KB SPIRAM and log an error.
    if (psramFound()) {
        heapWatch::Phase _p("setup::psramProbe");
        psramProbe::setup();
    }

    // 2026-06-15: Core-0 hog sampler — disposable diagnostic. Spawns a
    // priority-19 task pinned to core 1 that records which task is
    // RUNNING on core 0 every 200 ms, and emits a histogram of the
    // last ~6 s every 5 s. When the recurring idle-task TWDT panics,
    // the serial log right before the crash will identify the hogger.
    // Remove once root cause is found (task #160).
    core0HogSampler::start();

    // 2026-06-16: PSRAM-backed event ring + time-series telemetry.
    // Allocates ~2 MB of PSRAM total: 1.13 MB for the event ring
    // (8192 records × 144 B) + ~1 MB for tiered telemetry (20 metrics
    // × {sec/min/hr} rings). Both volatile — NVS continues to mirror
    // WARN/ERROR events for cross-boot survival.
    if (psramFound()) {
        heapWatch::Phase _p("setup::psramRings");
        eventRing::setup();
        telemetry::setup();
    }

    if (!hvacConfig.onboarded) {
        Serial.println(F("[setup] first-boot wizard pending at /wizard"));
    }

    Serial.println(F("=== HeatSync ready ==="));
    if (safeMode::active()) {
        EVT_W("ready · SAFE MODE — WiFi %s · go to /system to roll back",
              WiFi.localIP().toString().c_str());
    } else {
        EVT_I("ready · WiFi %s · MQTT %s · writes %s",
              WiFi.localIP().toString().c_str(),
              mqtt::getState() == mqtt::Disabled ? "off" : "configured",
              hvacConfig.writesEnabled ? "on" : "off");
    }
}

void loop() {
    uint32_t now = millis();
    if (loopLastMs > 0) {
        uint32_t delta = now - loopLastMs;
        if (delta > longestLoopBlockMs) longestLoopBlockMs = delta;
    }
    __atomic_fetch_add(&loopCounter, 1, __ATOMIC_RELAXED);   // C++20: volatile T++ deprecated
    loopLastMs = now;

    // Always-on tick block: input/output that's safe even if the
    // dangerous subsystems didn't initialise. WebServer's own internal
    // safe-mode gate keeps its tick body trimmed too.
    { heapWatch::Phase _p("loopWebServer"); loopWebServer(); }
    updateButton();
    driveLed();
    updateStatusLed();   // no-op since 2026-06-12 (see status_led.cpp)
    sampleCpuLoad(now);
    // Display state machine — must run on every iteration (it
    // internally rate-limits renders to 1 Hz). Stays outside the
    // safeMode guard because the safe-mode override page is itself
    // part of what this renders. See ADR-009.
    { heapWatch::Phase _p("display::tick"); display::state::tick(now); }

    if (!safeMode::active()) {
        // Per-tick phase markers — short-lived scopes so the heap
        // watcher can attribute any dip to the tick function that
        // was active. See src/diag/heap_watch.h. RAII overhead is
        // ~3 ns per construct/destruct; negligible at loop speeds.
        { heapWatch::Phase _p("loopBus");              loopBus();              }
        { heapWatch::Phase _p("loopBusF3F4");          loopBusF3F4();          }
        { heapWatch::Phase _p("mqtt::loop");           mqtt::loop();           }
        { heapWatch::Phase _p("loopBle");              loopBle();              }
        { heapWatch::Phase _p("loopRoomTempInjector"); loopRoomTempInjector(); }
        { heapWatch::Phase _p("virtualSetpoint");      virtual_setpoint::tick(); }

        // Republish BLE sensor state to MQTT every 30 s. Discovery payloads are
        // emitted once per sensor (the bridge dedups on MAC); state values
        // refresh every tick so HA gets new temp/humidity readings even when
        // the sensor's own broadcast cadence is slower. Diagnostics ride the
        // same tick — heap, loop rate, http req count to /_diag/* topics so
        // we can post-mortem a hang after-the-fact even if HTTP is dead.
        static uint32_t lastBleHaMs = 0;
        if (millis() - lastBleHaMs > 30000 && !ota_state::inProgress()) {
            lastBleHaMs = millis();
            heapWatch::Phase _hp("mqtt::burst-publish");
            haBridge.publishBleSensors();
            haBridge.publishDiagnostics();
            haBridge.publishDhwModelSensors();
        }

        // Drive the baseline-capture state machine (settle → sample → persist).
        baseline::tick(now);

        // DHW model — observe heat-up + cool-down events, learn cylinder
        // volume and standing-loss. Idempotent + cheap; once per 5 s.
        dhw_model::tick(now);

        // Octopus Agile / Tracker price cache. Self-throttled to ~30 min
        // when healthy, 5 min after a fetch failure. No-op when the user
        // isn't on a half-hourly tariff.
        extern HvacConfig hvacConfig;
        octopus_agile::tick(&hvacConfig);

        // PSRAM integrity probe — disposable, only ticks if PSRAM was
        // detected at boot. No-op on HEATSYNC_DISABLE_PSRAM=1 builds.
        if (psramFound()) psramProbe::tick(now);

        // 2026-06-16: telemetry sampler — pushes ~20 metrics to PSRAM
        // rings at 1 Hz, downsamples to min/hr on boundary crossings.
        // Internally rate-limited to 1 Hz; safe to call every loop.
        telemetry::tick(now);
    }

    // Per-task stack high-water-mark sampler. Internally rate-limited
    // to once per minute — calling every loop is free (just a millis()
    // diff). See src/diag/stack_watch.h for what it tracks and why.
    stackWatchTick();

    // Heap-pressure sampler with phase attribution. Catches the moment
    // free-heap dips and records what was running. See src/diag/heap_watch.h.
    heapWatch::tick();

    // Uptime checkpoint to RTC slow memory (every 1 s) and NVS (every
    // 10 min). On next boot, lets us tell "device was up Xs then died"
    // even when the hardware reports POWERON. See src/diag/boot_log.h.
    bootLogUpdateUptime(now);

    // Safe-mode counter: once we've been up for SAFE_MODE_CLEAR_MS
    // with no crash, reset the RTC counter so the next boot starts
    // fresh. Self-rate-limited; idempotent after the first clear.
    safeMode::tick();

    // Task watchdog pet — see src/diag/watchdog.h. Must be called
    // before any blocking yield in the same loop iteration; the
    // vTaskDelay below blocks for 2 ms which is well inside the
    // 30 s TWDT budget.
    watchdogPetLoop();

    // Yield to FreeRTOS IDLE. Without this the Arduino loopTask spins
    // Core 1 at 100% CPU continuously — even with every tick function
    // returning immediately, the *constant re-entry* through this
    // function keeps the digital cores running flat-out. 2 ms is
    // enough for IDLE to schedule and call WAITI, which is what
    // actually lowers chip power. Bus RX, MQTT and HTTP all stay
    // responsive because their work was already non-blocking — the
    // 2 ms cap on tick-to-tick is well under any sensible deadline.
    vTaskDelay(pdMS_TO_TICKS(2));
}
