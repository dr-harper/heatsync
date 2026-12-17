// MWE — ESP32-S3 OPI PSRAM + WiFi+BLE coex bug on AtomS3R
//
// Boots WiFi, then NimBLE, on a board with OPI PSRAM enabled. With the
// stock `CONFIG_SPIRAM_TRY_ALLOCATE_WIFI_LWIP=y` (mode A, see README)
// the BLE init triggers a TLSF heap corruption assertion inside the
// BT controller startup, within seconds. With `=n` (mode B, the
// current arduino-esp32-libs default) BLE init proceeds cleanly but
// WiFi/lwIP throughput is observably degraded.
//
// Edit the WIFI_SSID / WIFI_PSK below before flashing.
//
// Expected timeline on a healthy chip:
//   t=0.0  Serial up, PSRAM init report
//   t=0.5  WiFi associated, IP reported
//   t=1.0  NimBLEDevice::init() returns
//   t=1.5  NimBLE scanner started
//   t=2.0+ Loop runs, prints "alive heap_free=… spiram_free=…" once/sec
//
// Mode A crash signature is ESP_RST_PANIC with backtrace through
// `bt_controller_init` → `coex_init` → `heap_caps_malloc_base` →
// TLSF assertion. Coredump (if partition is sized for it) captures
// the panicking task on the BT init stack.

#include <Arduino.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <WebServer.h>          // Arduino-ESP32 listening HTTP server
#include <HardwareSerial.h>     // UART driver — triggers IWDT with PSRAM enabled
#include <NimBLEDevice.h>
#include <ESPmDNS.h>             // mDNS — background task that allocates
#include <vector>                // std::vector — for the rxBuf reserve test
#include <esp_heap_caps.h>
#include <esp_cache.h>           // esp_cache_msync — workaround for PSRAM cache writeback
#include <esp_freertos_hooks.h> // idle hook registration (matches HeatSync)
#include <esp_task_wdt.h>       // TWDT reconfigure
#include <HTTPClient.h>          // outbound HTTP for the periodic-fetch worker
#include <WiFiClientSecure.h>    // outbound HTTPS via mbedTLS
#include "web_assets_gz.h"       // HeatSync's 1.25 MB of gzipped PROGMEM
#include <M5GFX.h>                // HeatSync uses this for display (allocates framebuffer in PSRAM)
#include <Adafruit_NeoPixel.h>    // 2026-06-13: NeoPixel bit-bang corrupts OPI PSRAM cache

// Idle hooks counting ticks per core — same shape as HeatSync.
// Hypothesis: registering these BEFORE the UART driver allocation,
// combined with the UART init happening RIGHT AFTER WiFi (not 30s
// later), is what trips the FreeRTOS critical-section timeout that
// crashes HeatSync at ~9.7s with PSRAM=opi.
static volatile uint32_t idleTicks[2] = {0, 0};
static bool IRAM_ATTR idleHook0() { __atomic_fetch_add(&idleTicks[0], 1, __ATOMIC_RELAXED); return true; }
static bool IRAM_ATTR idleHook1() { __atomic_fetch_add(&idleTicks[1], 1, __ATOMIC_RELAXED); return true; }

// Second UART (UART2) for the RS485 bus, mirroring HeatSync's setupBus.
// HardwareSerial::begin() → uart_alloc_driver_obj → heap_caps_calloc →
// multi_heap_malloc → xPortEnterCriticalTimeout — observed to time out
// the spinlock acquisition on HeatSync with PSRAM=opi, causing Interrupt
// WDT panic on CPU1 at ~9.7s into boot, RIGHT after the watchdog arms.
static HardwareSerial busUart(2);
// BISECT 2026-06-12: add F3/F4-equivalent UART1. HeatSync sets up
// UART1 listening-only on GPIO1/GPIO2, and BLE-on crashes always
// hit UART1's rx_mux semaphore. Reproducing the F3/F4 setup here.
static HardwareSerial busUartF3F4(1);
// M5GFX display — same way HeatSync uses it. M5GFX::begin() allocates a
// framebuffer in PSRAM (~32 KB for 128x128 RGB565). Adding here so MWE's
// PSRAM layout includes the framebuffer like HeatSync's does.
static M5GFX g_display;

// PSRAM-resident blocks that get periodically written from the main
// loop. Mimics HeatSync's M5GFX framebuffer / sniffer history / event
// log — PSRAM allocations the app touches repeatedly during steady
// state. The crashed PSRAM block in HeatSync was at offset 1.83 MB,
// implying several such allocations had landed before it.
static uint8_t *g_psramBlocks[3] = { nullptr, nullptr, nullptr };

// Listening server — mirrors HeatSync's setup order where the
// WebServer is one of the last things initialised. With PSRAM=opi
// + WiFi + BLE all up, calling server.begin() crashes in
// NetworkServer::begin() → fcntl() with a StoreProhibited exception
// (EXCVADDR=0x4c — writing to offset 0x4c of a NULL pointer; almost
// certainly lwip_socket() returned -1 and fcntl(-1, ...) deref'd a
// NULL fd state). HeatSync's full app crashed exactly this way
// 2026-06-10. If THIS MWE crashes the same way, we have an isolated
// upstream-ready reproducer.
static WebServer server(80);

// ─── PSRAM integrity probe ────────────────────────────────────────────
// 2026-06-12: HeatSync's psramProbe found wholesale data corruption
// (~87% byte mismatches) when sweeping a 4 MB PSRAM buffer under
// WiFi+BLE+curl-flood load. Port the same probe into this MWE to see
// if the corruption reproduces without HeatSync's code base —
// would be a clean upstream-fileable reproducer.
namespace psramProbe {
    constexpr size_t PROBE_SIZE  = 4 * 1024 * 1024;
    constexpr size_t CHUNK_BYTES = 256 * 1024;
    constexpr uint32_t TICK_MS   = 1000;
    static uint8_t  *buf = nullptr;
    static size_t    cursor = 0;
    static uint32_t  lastTickMs = 0;
    static uint32_t  fullSweeps = 0;
    static uint32_t  mismatchesTotal = 0;
    static inline uint8_t expectedAt(size_t i) {
        uint32_t x = (uint32_t)i * 1664525u + 1013904223u;
        return (uint8_t)(x >> 16);
    }
    void setup() {
        buf = (uint8_t *)heap_caps_malloc(PROBE_SIZE, MALLOC_CAP_SPIRAM);
        if (!buf) {
            Serial.printf("[psram-probe] FAILED to allocate %u KB in PSRAM\n",
                          (unsigned)(PROBE_SIZE / 1024));
            return;
        }
        Serial.printf("[psram-probe] allocated %u KB at %p — writing 0xAA test pattern...\n",
                      (unsigned)(PROBE_SIZE / 1024), buf);
        for (size_t i = 0; i < PROBE_SIZE; i++) buf[i] = 0xAA;
        Serial.printf("[psram-probe] 0xAA readback: [0]=0x%02x [1]=0x%02x [4096]=0x%02x [65536]=0x%02x [%u]=0x%02x\n",
                      buf[0], buf[1], buf[4096], buf[65536],
                      (unsigned)(PROBE_SIZE - 1), buf[PROBE_SIZE - 1]);
        // Force cache eviction: allocate a separate 128 KB PSRAM buffer
        // and read it sequentially. Pulls cache lines for the new buffer
        // into the data cache, evicting our test buffer's lines.
        Serial.println("[psram-probe] flushing cache by reading another 128 KB PSRAM buffer...");
        uint8_t *flusher = (uint8_t*)heap_caps_malloc(PROBE_SIZE, MALLOC_CAP_SPIRAM);
        volatile uint32_t sink = 0;
        if (flusher) {
            for (size_t i = 0; i < PROBE_SIZE; i += 64) sink += flusher[i];
            heap_caps_free(flusher);
        }
        (void)sink;
        Serial.printf("[psram-probe] post-flush readback: [0]=0x%02x [1]=0x%02x [4096]=0x%02x [65536]=0x%02x [%u]=0x%02x\n",
                      buf[0], buf[1], buf[4096], buf[65536],
                      (unsigned)(PROBE_SIZE - 1), buf[PROBE_SIZE - 1]);
        uint32_t t0 = millis();
        for (size_t i = 0; i < PROBE_SIZE; i++) buf[i] = expectedAt(i);
        Serial.printf("[psram-probe] fill complete in %u ms — sweep starting (256 KB / tick)\n",
                      (unsigned)(millis() - t0));
        cursor = 0;
        lastTickMs = 0;
    }
    void tick(uint32_t now_ms) {
        if (!buf) return;
        if (lastTickMs != 0 && now_ms - lastTickMs < TICK_MS) return;
        lastTickMs = now_ms;
        const size_t end = (cursor + CHUNK_BYTES > PROBE_SIZE) ? PROBE_SIZE : (cursor + CHUNK_BYTES);
        uint32_t mismatches = 0;
        size_t firstBadIdx = 0;
        uint8_t firstBadGot = 0, firstBadExpected = 0;
        for (size_t i = cursor; i < end; i++) {
            const uint8_t got  = buf[i];
            const uint8_t want = expectedAt(i);
            if (got != want) {
                if (mismatches == 0) { firstBadIdx = i; firstBadGot = got; firstBadExpected = want; }
                mismatches++;
                buf[i] = want;
            }
        }
        if (mismatches > 0) {
            mismatchesTotal += mismatches;
            Serial.printf("[psram-probe] !!! %u mismatches in [+%u, +%u): "
                          "first @ +%u (addr %p) expected=0x%02x got=0x%02x; total=%u\n",
                          (unsigned)mismatches, (unsigned)cursor, (unsigned)end,
                          (unsigned)firstBadIdx, (void*)(buf + firstBadIdx),
                          firstBadExpected, firstBadGot, (unsigned)mismatchesTotal);
        }
        cursor = end;
        if (cursor >= PROBE_SIZE) {
            cursor = 0;
            fullSweeps++;
            if (fullSweeps % 10 == 0) {
                Serial.printf("[psram-probe] OK · sweeps=%u  total_mismatches=%u  uptime=%lus\n",
                              (unsigned)fullSweeps, (unsigned)mismatchesTotal,
                              (unsigned long)(now_ms / 1000));
            }
        }
    }
}

// ─── HeatSync NASA decoder (link-test) ────────────────────────────────
// Copy of HeatSync's protocol_nasa.cpp + deps lives in src/nasa/. We
// reference Packet::encode + try_decode_nasa_packet from loop() so the
// linker pulls the same code in that HeatSync has. If MWE crashes
// with this active, runtime allocation pattern matters.
#include "src/nasa/protocol.h"
#include "src/nasa/protocol_nasa.h"
// MessageTarget stub — all 30+ virtual methods no-op. Needed for
// process_data() to link, which we call below to exercise decoder.
class StubTarget : public esphome::samsung_ac::MessageTarget {
public:
    uint32_t get_miliseconds() override { return (uint32_t)millis(); }
    void publish_data(uint8_t, std::vector<uint8_t>&&) override {}
    void ack_data(uint8_t) override {}
    void register_address(const std::string) override {}
    void set_power(const std::string, bool) override {}
    void set_automatic_cleaning(const std::string, bool) override {}
    void set_water_heater_power(const std::string, bool) override {}
    void set_room_temperature(const std::string, float) override {}
    void set_target_temperature(const std::string, float) override {}
    void set_water_outlet_target(const std::string, float) override {}
    void set_outdoor_temperature(const std::string, float) override {}
    void set_indoor_eva_in_temperature(const std::string, float) override {}
    void set_indoor_eva_out_temperature(const std::string, float) override {}
    void set_target_water_temperature(const std::string, float) override {}
    void set_mode(const std::string, esphome::samsung_ac::Mode) override {}
    void set_water_heater_mode(const std::string, esphome::samsung_ac::WaterHeaterMode) override {}
    void set_fanmode(const std::string, esphome::samsung_ac::FanMode) override {}
    void set_altmode(const std::string, esphome::samsung_ac::AltMode) override {}
    void set_swing_vertical(const std::string, bool) override {}
    void set_swing_horizontal(const std::string, bool) override {}
    void set_custom_sensor(const std::string, uint16_t, float) override {}
    void set_error_code(const std::string, int) override {}
    void set_outdoor_instantaneous_power(const std::string&, float) override {}
    void set_outdoor_cumulative_energy(const std::string&, float) override {}
    void set_outdoor_current(const std::string&, float) override {}
    void set_outdoor_voltage(const std::string&, float) override {}
    void set_outdoor_operation_odu_mode_text_sensor(const std::string&, int) override {}
    void set_outdoor_operation_heatcool_text_sensor(const std::string&, int) override {}
};
static StubTarget g_stub_target;

// ─── EDIT BEFORE FLASHING ─────────────────────────────────────────────
#define WIFI_SSID "your-ssid"
#define WIFI_PSK  "your-password"
// ──────────────────────────────────────────────────────────────────────

static void dump_heap(const char *label) {
    Serial.printf("[heap] %s\n", label);
    Serial.printf("  internal SRAM total : %u\n",
                  (unsigned)heap_caps_get_total_size(MALLOC_CAP_INTERNAL));
    Serial.printf("  internal SRAM free  : %u\n",
                  (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
    Serial.printf("  SPIRAM total        : %u\n",
                  (unsigned)heap_caps_get_total_size(MALLOC_CAP_SPIRAM));
    Serial.printf("  SPIRAM free         : %u\n",
                  (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
    Serial.printf("  largest contig DRAM : %u\n",
                  (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_8BIT));
}

void setup() {
    Serial.begin(115200);
    delay(500);
    Serial.println();
    Serial.println(F("=== MWE: AtomS3R OPI PSRAM + WiFi + BLE coex ==="));
    Serial.printf("[chip] model=%s rev=%d flash=%uKB\n",
                  ESP.getChipModel(), ESP.getChipRevision(),
                  (unsigned)(ESP.getFlashChipSize() / 1024));

    // ─── REPRO 1: NeoPixel boot-time PSRAM corruption ──────────────────
    // 2026-06-13. AtomS3R has a built-in WS2812 NeoPixel on GPIO35. A
    // single led.begin() + led.show() at boot corrupts OPI PSRAM cache
    // such that the next PSRAM allocation reads back bit-6 stuck high
    // (0xAA → 0xEA). The corruption hits BEFORE any subsequent PSRAM
    // user — including heap metadata — yielding TLSF asserts or
    // LoadProhibited crashes with EXCVADDR starting "0xea..." (a real
    // pointer with bit-6 flipped). To repro:
    //   1. Probe-A here BEFORE NeoPixel → CLEAN.
    //   2. Run NeoPixel begin+show.
    //   3. Probe-B AFTER NeoPixel → CORRUPT (got=0xEA, expected=0xAA).
    {
        constexpr size_t REPRO_SIZE = 128 * 1024;
        Serial.println(F("[repro-neopixel] probe-A: alloc 128 KB PSRAM, write 0xAA"));
        volatile uint8_t *bufA = (volatile uint8_t*)heap_caps_aligned_alloc(
            64, REPRO_SIZE, MALLOC_CAP_SPIRAM);
        if (bufA) {
            for (size_t i = 0; i < REPRO_SIZE; i++) bufA[i] = 0xAA;
            esp_cache_msync((void*)bufA, REPRO_SIZE,
                            ESP_CACHE_MSYNC_FLAG_DIR_C2M | ESP_CACHE_MSYNC_FLAG_TYPE_DATA);
            esp_cache_msync((void*)bufA, REPRO_SIZE,
                            ESP_CACHE_MSYNC_FLAG_DIR_M2C | ESP_CACHE_MSYNC_FLAG_TYPE_DATA);
            Serial.printf("[repro-neopixel] probe-A readback: [0]=0x%02x [mid]=0x%02x → %s\n",
                          bufA[0], bufA[REPRO_SIZE/2],
                          (bufA[0] == 0xAA && bufA[REPRO_SIZE/2] == 0xAA) ? "CLEAN" : "CORRUPT");
            heap_caps_free((void*)bufA);
        }

        Serial.println(F("[repro-neopixel] running NeoPixel begin + show on GPIO35 (1 px)"));
        Adafruit_NeoPixel led(1, 35, NEO_GRB + NEO_KHZ800);
        led.begin();
        led.clear();
        led.show();   // Single show() with all-zero pixel is enough to corrupt OPI PSRAM.

        Serial.println(F("[repro-neopixel] probe-B: alloc 128 KB PSRAM, write 0xAA"));
        volatile uint8_t *bufB = (volatile uint8_t*)heap_caps_aligned_alloc(
            64, REPRO_SIZE, MALLOC_CAP_SPIRAM);
        if (bufB) {
            for (size_t i = 0; i < REPRO_SIZE; i++) bufB[i] = 0xAA;
            esp_cache_msync((void*)bufB, REPRO_SIZE,
                            ESP_CACHE_MSYNC_FLAG_DIR_C2M | ESP_CACHE_MSYNC_FLAG_TYPE_DATA);
            esp_cache_msync((void*)bufB, REPRO_SIZE,
                            ESP_CACHE_MSYNC_FLAG_DIR_M2C | ESP_CACHE_MSYNC_FLAG_TYPE_DATA);
            Serial.printf("[repro-neopixel] probe-B readback: [0]=0x%02x [mid]=0x%02x → %s\n",
                          bufB[0], bufB[REPRO_SIZE/2],
                          (bufB[0] == 0xAA && bufB[REPRO_SIZE/2] == 0xAA) ? "CLEAN" : "CORRUPT (bit-6 stuck high)");
            heap_caps_free((void*)bufB);
        }
    }

    // Match HeatSync's psramInit + integrity check to isolate whether
    // the integrity check is unreliable on OPI PSRAM (false positive
    // FAIL even when PSRAM heap is healthy).
    bool psram_ok = psramInit();
    Serial.printf("[psram] init=%s found=%s size=%uKB\n",
                  psram_ok ? "ok" : "FAIL",
                  psramFound() ? "yes" : "no",
                  (unsigned)(ESP.getPsramSize() / 1024));
    Serial.printf("[bughunt] post-psramInit SPIRAM=%s\n",
                  heap_caps_check_integrity(MALLOC_CAP_SPIRAM, false) ? "OK" : "FAIL");
    Serial.printf("[bughunt] post-psramInit INTERNAL=%s\n",
                  heap_caps_check_integrity(MALLOC_CAP_INTERNAL, false) ? "OK" : "FAIL");
    Serial.printf("[bughunt] post-psramInit DMA=%s\n",
                  heap_caps_check_integrity(MALLOC_CAP_DMA, false) ? "OK" : "FAIL");

    // ── Register idle hooks BEFORE anything else (matches HeatSync) ──
    esp_register_freertos_idle_hook_for_cpu(idleHook0, 0);
    esp_register_freertos_idle_hook_for_cpu(idleHook1, 1);
    delay(500);  // calibrate-baseline equivalent
    Serial.printf("[cpu] idle ticks: core0=%lu core1=%lu\n",
                  (unsigned long)idleTicks[0], (unsigned long)idleTicks[1]);

    dump_heap("post-boot");

    // ── WiFi ──────────────────────────────────────────────────────────
    Serial.println(F("[wifi] starting STA..."));
    // Match HeatSync's setupWiFi: persistent=true writes WiFi state to
    // NVS on connect (extra NVS write activity post-WiFi), setHostname
    // for mDNS. Adding these is the next hypothesis-test for what makes
    // HeatSync's post-WiFi UART init trip the heap spinlock with
    // PSRAM=opi while the MWE survives it.
    WiFi.persistent(true);
    WiFi.mode(WIFI_STA);
    WiFi.setHostname("mwe");
    WiFi.begin(WIFI_SSID, WIFI_PSK);
    uint32_t t0 = millis();
    while (WiFi.status() != WL_CONNECTED && millis() - t0 < 15000) {
        delay(250);
        Serial.print('.');
    }
    Serial.println();
    if (WiFi.status() == WL_CONNECTED) {
        Serial.printf("[wifi] OK ip=%s rssi=%d\n",
                      WiFi.localIP().toString().c_str(), WiFi.RSSI());
    } else {
        Serial.printf("[wifi] FAILED status=%d — continuing anyway "
                      "to provoke the BLE init bug\n", WiFi.status());
    }
    dump_heap("post-wifi");

    // ── NTP + mDNS + watchdog reconfigure (HeatSync's exact sequence) ─
    // These all happen in HeatSync between wifi-connect and setupBus
    // within ~60ms. Hypothesis: mDNS background task or watchdog
    // reconfigure is what's holding the heap spinlock when setupBus's
    // UART driver allocation tries to take it.
    Serial.println(F("[ntp] configTzTime..."));
    configTzTime("GMT0BST,M3.5.0/1,M10.5.0", "pool.ntp.org", "time.google.com");
    Serial.println(F("[mdns] MDNS.begin..."));
    if (MDNS.begin("mwe")) {
        MDNS.addService("http", "tcp", 80);
        Serial.println(F("[mdns] OK"));
    } else {
        Serial.println(F("[mdns] FAILED"));
    }
    Serial.println(F("[watchdog] esp_task_wdt_reconfigure..."));
    esp_task_wdt_config_t cfg = {
        .timeout_ms     = 30 * 1000,
        .idle_core_mask = (1 << 0) | (1 << 1),
        .trigger_panic  = true,
    };
    esp_err_t err = esp_task_wdt_reconfigure(&cfg);
    if (err != ESP_OK) err = esp_task_wdt_init(&cfg);
    esp_task_wdt_add(NULL);
    Serial.printf("[watchdog] reconfigure err=%d\n", (int)err);

    // ── UART init RIGHT AFTER WiFi (matches HeatSync's setupBus order) ──
    // HeatSync calls busUart.begin() at uptime ~9.7s, immediately after
    // setupWiFi + watchdogSetup + setupBusSniffer. The exact place
    // where IWDT fires on CPU 1 with PSRAM=opi.
    Serial.println(F("\n=== Calling HardwareSerial::begin + rxBuf.reserve (HeatSync setupBus) ==="));
    Serial.printf("[heap pre-uart] free=%u largest=%u\n",
                  (unsigned)ESP.getFreeHeap(),
                  (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_8BIT));
    busUart.begin(9600, SERIAL_8E1, /*RX*/5, /*TX*/6);
    Serial.println(F("[bus] busUart.begin returned"));
    // F3/F4-equivalent UART1 — matches HeatSync setupBusF3F4
    busUartF3F4.begin(9600, SERIAL_8E1, /*RX*/1, /*TX*/2);
    Serial.println(F("[bus] busUartF3F4.begin returned (UART1)"));
    // HeatSync's setupBus ALSO does rxBuf.reserve(RX_BUF_HARD_CAP=1024)
    // immediately after busUart.begin. Reproduce that here.
    Serial.println(F("[bus] reserving 1024-byte rxBuf via std::vector..."));
    static std::vector<uint8_t> rxBuf;
    rxBuf.reserve(1024);
    Serial.println(F("[bus] rxBuf.reserve returned — survived BOTH"));
    Serial.printf("[heap post-uart] free=%u largest=%u\n",
                  (unsigned)ESP.getFreeHeap(),
                  (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_8BIT));

    // ── BLE ───────────────────────────────────────────────────────────
    // 2026-06-11: gated by REPRO_BLE_ENABLED so we can match HeatSync's
    // crash-time config (BLE off). HeatSync's 5-cycle reproducible
    // corruption was observed with BLE off; the MWE has been running
    // with BLE on, which might be why it doesn't crash. This flag lets
    // us test that hypothesis.
#define REPRO_BLE_ENABLED 1  // BISECT 2026-06-11: verify MWE crashes match HeatSync
#if REPRO_BLE_ENABLED
    Serial.println(F("[ble] NimBLEDevice::init... (mode A crashes here)"));
    NimBLEDevice::init("psram-coex-mwe");
    Serial.println(F("[ble] NimBLEDevice::init returned"));
    dump_heap("post-ble-init");

    // Match HeatSync's exact scan config: passive + low duty + onResult
    // callback with map-update work. Tests whether the per-advertisement
    // callback path is what triggers the BLE-induced corruption.
    NimBLEScan *scan = NimBLEDevice::getScan();
    scan->setActiveScan(false);     // matches HeatSync
    scan->setInterval(1600);        // matches HeatSync (1000 ms)
    scan->setWindow(40);            // matches HeatSync (25 ms)
    scan->setMaxResults(0);         // call onResult immediately

    static struct MWECallbacks : public NimBLEScanCallbacks {
        std::map<std::string, uint32_t> seen;  // simulates HeatSync's `sensors` map
        uint32_t advCount = 0;
        void onResult(const NimBLEAdvertisedDevice *dev) override {
            advCount++;
            std::string mac = dev->getAddress().toString();
            seen[mac] = millis();   // map insertion / update like HeatSync
        }
    } cbs;
    scan->setScanCallbacks(&cbs, false);

    Serial.println(F("[ble] starting scanner (passive, continuous + callbacks)..."));
    scan->start(0, false);
    Serial.println(F("[ble] scanner started"));
    dump_heap("post-ble-scan");
#else
    Serial.println(F("[ble] DISABLED (REPRO_BLE_ENABLED=0) — matching HeatSync's crash config"));
#endif

    // M5GFX init — allocates display framebuffer in PSRAM (HeatSync's
    // display module does this via M5.Display in display::setup()).
    Serial.println(F("[m5gfx] g_display.begin()..."));
    g_display.begin();
    g_display.setColorDepth(16);
    g_display.fillScreen(0x0000);
    g_display.setTextColor(0xFFFF);
    g_display.setCursor(0, 0);
    g_display.print("MWE-PSRAM-test");
    Serial.printf("[m5gfx] init returned, screen %dx%d\n",
                  g_display.width(), g_display.height());

    Serial.println(F("=== setup() complete — if you see this, you're not "
                     "in mode A ==="));

    // PSRAM integrity probe (see header above).
    psramProbe::setup();

    // PSRAM-resident allocation that gets written to from the main
    // loop on a timer. Mimics HeatSync's M5GFX framebuffer + sniffer
    // history + event log — three big PSRAM blocks that get touched
    // repeatedly. The corrupted block in HeatSync was at PSRAM offset
    // 1.83 MB, suggesting it was somewhere AFTER several such blocks.
    // Allocate a few here and exercise them.
    g_psramBlocks[0] = (uint8_t *)heap_caps_malloc(128 * 1024, MALLOC_CAP_SPIRAM);
    g_psramBlocks[1] = (uint8_t *)heap_caps_malloc( 64 * 1024, MALLOC_CAP_SPIRAM);
    g_psramBlocks[2] = (uint8_t *)heap_caps_malloc( 32 * 1024, MALLOC_CAP_SPIRAM);
    Serial.printf("[psram-blocks] 128K=%p 64K=%p 32K=%p\n",
                  g_psramBlocks[0], g_psramBlocks[1], g_psramBlocks[2]);
    // Initialise with a deterministic pattern so any corruption shows up
    for (int i = 0; i < 3; i++) {
        if (g_psramBlocks[i]) {
            size_t sz = (i == 0) ? 128*1024 : (i == 1 ? 64*1024 : 32*1024);
            for (size_t j = 0; j < sz; j++) g_psramBlocks[i][j] = (uint8_t)(j ^ i);
        }
    }

    // ── PSRAM verification suite ──────────────────────────────────────
    // Goes well beyond "does the chip boot" to test what we'd actually
    // do with 8 MB of PSRAM in a real workload: allocate, write, read
    // back, check integrity, measure raw throughput, find the max
    // contiguous block, then exercise the HTTPS path at sizes that
    // matter (small body = handshake-dominated, ~30 KB = simulates
    // carbon-intensity, the heaviest HeatSync HTTPS workload).
    // Skip the 100-second benchmark suite when chasing the loopBus
    // IWDT — we want to enter the steady-state loop within seconds of
    // WiFi connecting, matching HeatSync's timeline (crash B fires at
    // ~1.25 s after ready).
#define REPRO_SKIP_BENCHES 1
#if !REPRO_SKIP_BENCHES
    bench_psram_allocations();
    bench_psram_max();
    bench_psram_vs_sram_throughput();
    bench_https("https://example.com/",      "small (~0.5 KB)", 5);
    bench_https("https://httpbin.org/bytes/10000", "medium (~10 KB)", 5);
    bench_https("https://httpbin.org/bytes/30000", "large (~30 KB)",  5);
    Serial.println(F("\n=== ALL BENCHES DONE ==="));
#else
    Serial.println(F("\n=== BENCHES SKIPPED (REPRO_SKIP_BENCHES=1) ==="));
#endif

    // ── HardwareSerial::begin on UART2 — HeatSync's setupBus path ─────
    // This is the call that timed out the FreeRTOS critical-section
    // spinlock on HeatSync with PSRAM=opi → Interrupt WDT panic on
    // CPU 1 at uptime 9.7s. Same baud and parity as HeatSync's bus.
    Serial.println(F("\n=== Calling HardwareSerial::begin (HeatSync setupBus) ==="));
    Serial.printf("[heap pre-uart] free=%u largest=%u\n",
                  (unsigned)ESP.getFreeHeap(),
                  (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_8BIT));
    busUart.begin(9600, SERIAL_8E1, /*RX*/5, /*TX*/6);
    Serial.println(F("[bus] busUart.begin returned — we survived!"));
    Serial.printf("[heap post-uart] free=%u largest=%u\n",
                  (unsigned)ESP.getFreeHeap(),
                  (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_8BIT));

    // ── Spawn a 12 KB FreeRTOS task on Core 0 ─────────────────────────
    // HeatSync starts an https-worker task with a 12 KB stack via
    // xTaskCreatePinnedToCore() before WebServer init. With PSRAM
    // enabled, the IDF default is that malloc() may return PSRAM for
    // allocations > CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL (4 KB), so a
    // 12 KB stack would land in PSRAM. ISR code + some IDF internals
    // can't safely access PSRAM in time → various failure modes.
    //
    // If THIS is what's tripping HeatSync's WebServer init crash,
    // adding this task here should reproduce the same panic.
    Serial.println(F("\n=== Spawning 12 KB worker task on Core 0 ==="));
    Serial.printf("[heap pre-task] free=%u largest=%u\n",
                  (unsigned)ESP.getFreeHeap(),
                  (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_8BIT));
    auto workerTask = [](void *) {
        // Active heap pressure on Core 0 to provoke heap-spinlock
        // contention with the main loop on Core 1. HeatSync has
        // https-worker, mqtt, heat_pump and other tasks doing real
        // allocations on Core 0; the original "vTaskDelay forever"
        // version of this worker didn't contend with anything.
        //
        // Pattern: bursty malloc + free of mixed-size blocks, some
        // forced into PSRAM (slow → holds spinlock longer). Yields
        // between bursts so TWDT doesn't fire.
        std::vector<void *> live;
        live.reserve(64);
        for (;;) {
            // Burst: ~20 allocations of mixed sizes
            for (int i = 0; i < 20; i++) {
                size_t sz = 64 + (esp_random() & 0x3FF);  // 64-1087 bytes
                void *p = (esp_random() & 1)
                    ? heap_caps_malloc(sz, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)
                    : malloc(sz);
                if (p) {
                    memset(p, 0xA5, sz);
                    live.push_back(p);
                }
            }
            // Free half
            while (live.size() > 32) {
                free(live.back());
                live.pop_back();
            }
            // Yield so IDLE0 still runs (avoid TWDT)
            vTaskDelay(pdMS_TO_TICKS(5));
        }
    };
    TaskHandle_t hTask = nullptr;
    BaseType_t taskRc = xTaskCreatePinnedToCore(
        workerTask, "fake-https-worker",
        /*stackSize*/ 12288,
        /*params*/ nullptr,
        /*priority*/ 1,
        &hTask,
        /*core*/ 0);
    Serial.printf("[task] xTaskCreatePinnedToCore returned %ld, handle=%p\n",
                  (long)taskRc, hTask);

    // Spawn the REAL httpsWorker — pinned to Core 0 with HeatSync's stack
    // size (12 KB). This is the workload that actually fetches external
    // URLs periodically. HeatSync's bg fetchers (weather/carbon/octopus)
    // run from a similar pinned task.
    TaskHandle_t hHttpsTask = nullptr;
    BaseType_t httpsRc = xTaskCreatePinnedToCore(
        httpsWorkerLoop, "real-https-worker",
        /*stackSize*/ 12288, nullptr, /*priority*/ 1, &hHttpsTask, /*core*/ 0);
    Serial.printf("[task] real-https-worker rc=%ld handle=%p\n",
                  (long)httpsRc, hHttpsTask);

    Serial.printf("[heap post-task] free=%u largest=%u\n",
                  (unsigned)ESP.getFreeHeap(),
                  (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_8BIT));
    delay(500);   // let the task settle

    // ── WebServer init (this is what crashed HeatSync) ────────────────
    // server.begin() opens a TCP listening socket via lwip_socket() and
    // configures it via fcntl(). With PSRAM=opi + WiFi associated + BLE
    // running, HeatSync crashed exactly here with EXCVADDR=0x4c. If
    // this MWE crashes the same way, we have an isolated reproducer
    // suitable for filing upstream.
    Serial.println(F("\n=== Attempting server.begin() — HeatSync crashed here ==="));
    Serial.printf("[heap pre-server] free=%u largest=%u spiram_free=%u\n",
                  (unsigned)ESP.getFreeHeap(),
                  (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_8BIT),
                  (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
    server.on("/", []() {
        server.send(200, "text/plain", "mwe ok");
    });
    // Large PROGMEM body served via send_P — this is what HeatSync's
    // handleStyle() does at web_server.cpp:358 and is the call chain
    // where HeatSync crashed with IllegalInstruction at PC 0x424c19b1.
    // The send_P path uses NetworkClient::write_P which has different
    // allocation behavior to small send(). 50 KB matches HeatSync's
    // compressed CSS body size.
    static const char k_bigBody[] PROGMEM =
        // 60 lines of ~80 bytes = ~4.8 KB. Repeated 10x via the loop
        // below would balloon flash. Instead embed a long string here
        // (~5 KB) and serve it 10x concatenated.
        "/* HeatSync CSS reproducer — pretend this is a 50KB stylesheet."
        " A real one has hundreds of declarations; this is just bulk to"
        " make the send_P path exercise the same allocation pattern."
        " Each request triggers WebServer::sendContent_P → write_P →"
        " Print::write → NetworkClient::write → esp_vfs_select →"
        " heap_caps_calloc. Under PSRAM=opi with concurrent HTTPS"
        " handshakes + UART reads + curl-driven inbound polls this is"
        " where HeatSync crashed in our 5-cycle test (Mode A) and the"
        " more recent IllegalInstruction-at-PC-0x424c19b1 test.   "
        "/* repeat to inflate to ~50 KB equivalent body */ "
        ;
    server.on("/style.css", []() {
        // Serve HeatSync's REAL gzipped CSS via send_P — same exact
        // code path as HeatSync's handleStyle(). 1.25 MB of PROGMEM
        // is now linked into this binary by web_assets_gz.cpp.
        server.sendHeader("Cache-Control", "public, max-age=30");
        server.sendHeader("Content-Encoding", "gzip");
        server.send_P(200, "text/css",
                      reinterpret_cast<PGM_P>(UI_BASE_CSS_GZ), UI_BASE_CSS_GZ_LEN);
    });
    server.on("/dashboard", []() {
        server.sendHeader("Content-Encoding", "gzip");
        server.send_P(200, "text/html",
                      reinterpret_cast<PGM_P>(DASHBOARD_PAGE_JS_GZ), DASHBOARD_PAGE_JS_GZ_LEN);
    });
    // Force linker to keep ALL 43 HeatSync PROGMEM blobs (~1.25 MB)
    // by referencing each one. Without this the linker strips most.
    volatile uintptr_t keepAll = 0;
    keepAll |= (uintptr_t)BLE_HTML_GZ;
    keepAll |= (uintptr_t)BLE_PAGE_JS_GZ;
    keepAll |= (uintptr_t)CONFIG_API_HTML_GZ;
    keepAll |= (uintptr_t)CONFIG_DATA_SOURCES_HTML_GZ;
    keepAll |= (uintptr_t)CONFIG_DATA_SOURCES_PAGE_JS_GZ;
    keepAll |= (uintptr_t)CONFIG_DEVICE_HTML_GZ;
    keepAll |= (uintptr_t)CONFIG_DEVICE_PAGE_JS_GZ;
    keepAll |= (uintptr_t)CONFIG_ENERGY_HTML_GZ;
    keepAll |= (uintptr_t)CONFIG_ENERGY_PAGE_JS_GZ;
    keepAll |= (uintptr_t)CONFIG_HOME_ASSISTANT_HTML_GZ;
    keepAll |= (uintptr_t)CONFIG_HOME_ASSISTANT_PAGE_JS_GZ;
    keepAll |= (uintptr_t)CONFIG_LANDING_HTML_GZ;
    keepAll |= (uintptr_t)CONFIG_LANDING_PAGE_JS_GZ;
    keepAll |= (uintptr_t)DASHBOARD_HTML_GZ;
    keepAll |= (uintptr_t)DASHBOARD_PAGE_JS_GZ;
    keepAll |= (uintptr_t)DIAGNOSTICS_HTML_GZ;
    keepAll |= (uintptr_t)DIAGNOSTICS_PAGE_JS_GZ;
    keepAll |= (uintptr_t)FAULTS_HTML_GZ;
    keepAll |= (uintptr_t)FAULTS_PAGE_JS_GZ;
    keepAll |= (uintptr_t)HEATING_DETAIL_HTML_GZ;
    keepAll |= (uintptr_t)HEATING_PAGE_JS_GZ;
    keepAll |= (uintptr_t)HOT_WATER_DETAIL_HTML_GZ;
    keepAll |= (uintptr_t)HOT_WATER_PAGE_JS_GZ;
    keepAll |= (uintptr_t)ICON_SPRITE_SVG_GZ;
    keepAll |= (uintptr_t)INSIGHTS_HTML_GZ;
    keepAll |= (uintptr_t)INSIGHTS_PAGE_JS_GZ;
    keepAll |= (uintptr_t)LOGIN_HTML_GZ;
    keepAll |= (uintptr_t)PORTAL_HTML_GZ;
    keepAll |= (uintptr_t)SCHEDULE_HTML_GZ;
    keepAll |= (uintptr_t)SCHEDULE_PAGE_JS_GZ;
    keepAll |= (uintptr_t)SNIFFER_HTML_GZ;
    keepAll |= (uintptr_t)SNIFFER_PAGE_JS_GZ;
    keepAll |= (uintptr_t)SYSTEM_CHECK_HTML_GZ;
    keepAll |= (uintptr_t)SYSTEM_CHECK_PAGE_JS_GZ;
    keepAll |= (uintptr_t)SYSTEM_HTML_GZ;
    keepAll |= (uintptr_t)SYSTEM_PAGE_JS_GZ;
    keepAll |= (uintptr_t)UI_BASE_CSS_GZ;
    keepAll |= (uintptr_t)UI_DEMO_JS_GZ;
    keepAll |= (uintptr_t)UI_HELPERS_JS_GZ;
    keepAll |= (uintptr_t)UPDATE_HTML_GZ;
    keepAll |= (uintptr_t)UPDATE_PAGE_JS_GZ;
    keepAll |= (uintptr_t)WIZARD_HTML_GZ;
    keepAll |= (uintptr_t)WIZARD_PAGE_JS_GZ;
    // BISECT 2026-06-11: noise_filler removed — confirmed size alone
    // doesn't reproduce. Next step: link HeatSync's actual NASA decoder
    // and run Packet::encode on every loop iteration. If MWE crashes
    // with this active, the trigger is the decoder's runtime allocation
    // pattern, not pure binary size.
    // Removed MWE_PADDING_GZ reference 2026-06-11 — testing if smaller
    // binary pushes PSRAM heap base DOWN to match HeatSync's 0x3c1b0000.
    Serial.printf("[keep-all] sum-of-pointers = 0x%08x (forces linker to keep all PROGMEM)\n",
                  (unsigned)keepAll);
    // String += growth pattern — HeatSync's handlers do this 243 times
    // across web_server.cpp. Starts with body.reserve(2048), then many
    // += pushes that may grow body past 4 KB, forcing the realloc to
    // go to PSRAM (CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL=4096 threshold).
    server.on("/api/state", []() {
        String body;
        body.reserve(2048);
        for (int i = 0; i < 200; i++) {
            body += "{\"key\":\"value-";
            body += i;
            body += "\",\"data\":\"";
            for (int j = 0; j < 30; j++) body += 'x';
            body += "\"}";
            if (i < 199) body += ',';
        }
        server.send(200, "application/json", body);
    });
    server.on("/heap", []() {
        char buf[160];
        snprintf(buf, sizeof(buf),
                 "{\"free\":%u,\"largest\":%u,\"spiram_free\":%u}",
                 (unsigned)ESP.getFreeHeap(),
                 (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_8BIT),
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
        server.send(200, "application/json", buf);
    });
    // Register many additional route handlers to mirror HeatSync's
    // 104-route footprint. If the crash is per-route allocation
    // related (each server.on stores a RequestHandler in a linked
    // list, allocating on each call), this should trigger it.
    Serial.println(F("[web] registering 110 extra routes..."));
    char route[16];
    for (int i = 0; i < 110; i++) {
        snprintf(route, sizeof(route), "/r/%d", i);
        // ESP32 WebServer copies the path internally so the static buf
        // gets re-used safely between iterations.
        server.on(route, []() { server.send(200, "text/plain", "x"); });
    }
    Serial.printf("[heap pre-begin] free=%u largest=%u\n",
                  (unsigned)ESP.getFreeHeap(),
                  (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_8BIT));
    Serial.println(F("[web] now calling server.begin()..."));
    server.begin();
    Serial.println(F("[web] server.begin() returned — we survived!"));
    Serial.printf("[heap post-server] free=%u largest=%u spiram_free=%u\n",
                  (unsigned)ESP.getFreeHeap(),
                  (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_8BIT),
                  (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
    Serial.printf("[web] try: curl http://%s/heap\n",
                  WiFi.localIP().toString().c_str());

    // ── Heap fragmentation pass ───────────────────────────────────────
    // HeatSync runs MQTT, haBridge, BLE, roomTempInj, netResource,
    // httpsWorker, weather, updater, carbon, heatPump, dhwSched,
    // loadComp, energyCost, heatLoss, dhwModel + baseline_load between
    // WiFi-connect and loopBus's first iteration. Each subsystem
    // allocates several small-to-medium chunks that DON'T all get
    // freed, so the heap at loopBus time has holes the allocator must
    // traverse on each malloc. Free-list traversal in PSRAM is slow,
    // and if WiFi-ISR allocations also need to traverse it while
    // holding the heap spinlock, that's where the IWDT comes from.
    //
    // Simulate that fragmentation here with ~200 random allocations
    // of mixed sizes, keeping ~half permanently and freeing the rest.
    // 2026-06-11: previously this kept 100 allocations live and
    // crushed free heap to <1 KB, which then starved the httpsWorker's
    // ~45 KB TLS handshake budget. Dropped to a much lighter touch —
    // just enough to introduce some fragmentation without exhausting
    // SRAM. The bug we're chasing isn't fragmentation-gated anyway.
    Serial.println(F("\n=== Light heap fragmentation pass ==="));
    Serial.printf("[heap pre-frag] free=%u largest=%u\n",
                  (unsigned)ESP.getFreeHeap(),
                  (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_8BIT));
    {
        constexpr int kAllocs = 60;
        static void *keep[20];
        int kept = 0;
        for (int i = 0; i < kAllocs; i++) {
            size_t sz = 32 + (i * 73) % 600;
            void *p = malloc(sz);
            if (!p) continue;
            memset(p, (uint8_t)i, sz);
            if ((i % 3 == 0) && kept < (int)(sizeof(keep)/sizeof(keep[0]))) {
                keep[kept++] = p;
            } else {
                free(p);
            }
        }
        Serial.printf("[heap post-frag] free=%u largest=%u (kept=%d allocs live)\n",
                      (unsigned)ESP.getFreeHeap(),
                      (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_8BIT),
                      kept);
    }
    Serial.println(F("[psram-dump] === heap_caps_print_heap_info(MALLOC_CAP_SPIRAM) ==="));
    heap_caps_print_heap_info(MALLOC_CAP_SPIRAM);
    Serial.println(F("[psram-dump] === end ==="));

    Serial.println(F("=== entering loop with fragmented heap ==="));
}

// ─── PSRAM allocation sweep ───────────────────────────────────────────
// Allocate increasing-size blocks from MALLOC_CAP_SPIRAM, write a
// pattern, read it back, free. Verifies (a) PSRAM is reachable from
// app via heap_caps_*, (b) writes/reads actually hit physical memory
// (no silent failures), (c) measures raw r/w throughput per size.
static void bench_psram_allocations() {
    Serial.println(F("\n=== BENCH: PSRAM alloc + integrity per size ==="));
    if (heap_caps_get_total_size(MALLOC_CAP_SPIRAM) == 0) {
        Serial.println(F("  skipping — no PSRAM"));
        return;
    }
    struct Test { const char *label; size_t bytes; };
    Test tests[] = {
        {"1 KB",    1024},
        {"16 KB",   16 * 1024},
        {"64 KB",   64 * 1024},
        {"256 KB",  256 * 1024},
        {"1 MB",    1024 * 1024},
        {"4 MB",    4 * 1024 * 1024},
    };
    for (auto &t : tests) {
        uint32_t t0 = micros();
        uint8_t *p = (uint8_t *)heap_caps_malloc(t.bytes, MALLOC_CAP_SPIRAM);
        uint32_t t_alloc = micros() - t0;
        if (!p) {
            Serial.printf("  %-8s alloc FAILED\n", t.label);
            continue;
        }
        // Verify pointer is in PSRAM address range (ESP32-S3: 0x3C000000-0x3E000000).
        bool in_psram = ((uintptr_t)p >= 0x3C000000 && (uintptr_t)p < 0x3E000000);

        // Write pattern.
        t0 = micros();
        for (size_t j = 0; j < t.bytes; j++) p[j] = (uint8_t)(j ^ 0xA5);
        uint32_t t_write = micros() - t0;

        // Read + verify.
        t0 = micros();
        size_t errors = 0;
        for (size_t j = 0; j < t.bytes; j++) {
            if (p[j] != (uint8_t)(j ^ 0xA5)) errors++;
        }
        uint32_t t_read = micros() - t0;

        free(p);

        double mb = (double)t.bytes / (1024.0 * 1024.0);
        Serial.printf("  %-8s alloc=%4lu us  write=%6lu us (%5.1f MB/s)  read=%6lu us (%5.1f MB/s)  errors=%u  inPSRAM=%s\n",
                      t.label,
                      (unsigned long)t_alloc,
                      (unsigned long)t_write,
                      t_write ? mb * 1e6 / t_write : 0.0,
                      (unsigned long)t_read,
                      t_read ? mb * 1e6 / t_read : 0.0,
                      (unsigned)errors,
                      in_psram ? "yes" : "NO");
    }
}

// ─── Find the largest contiguous PSRAM allocation possible ────────────
// Binary search down from 8 MB until alloc succeeds. Gives the upper
// bound on what an app can hand a long-lived data structure.
static void bench_psram_max() {
    Serial.println(F("\n=== BENCH: PSRAM max contiguous alloc ==="));
    if (heap_caps_get_total_size(MALLOC_CAP_SPIRAM) == 0) {
        Serial.println(F("  skipping — no PSRAM"));
        return;
    }
    size_t lo = 64 * 1024;
    size_t hi = 8 * 1024 * 1024;
    size_t best = 0;
    while (lo <= hi) {
        size_t mid = (lo + hi) / 2;
        uint8_t *p = (uint8_t *)heap_caps_malloc(mid, MALLOC_CAP_SPIRAM);
        if (p) {
            free(p);
            best = mid;
            lo = mid + 65536;
        } else {
            hi = mid - 65536;
            if (hi < lo) break;
        }
    }
    Serial.printf("  max single contiguous alloc: %u bytes (%.2f MB)\n",
                  (unsigned)best, (double)best / (1024.0 * 1024.0));
}

// ─── Raw memcpy throughput PSRAM vs internal SRAM ─────────────────────
// One 64 KB block in each pool, copy back and forth, measure. Tells us
// the raw memory-bandwidth cost of putting hot data in PSRAM. ESP32-S3
// OPI at 80 MHz with the right cache geometry is documented at
// ~30-40 MB/s; SRAM should be many times faster.
static void bench_psram_vs_sram_throughput() {
    Serial.println(F("\n=== BENCH: PSRAM vs SRAM memcpy throughput (64 KB) ==="));
    constexpr size_t N = 64 * 1024;
    uint8_t *sram = (uint8_t *)heap_caps_malloc(N, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (!sram) {
        Serial.println(F("  skipping — couldn't allocate SRAM block"));
        return;
    }
    uint8_t *psram = (uint8_t *)heap_caps_malloc(N, MALLOC_CAP_SPIRAM);
    if (!psram) {
        Serial.println(F("  skipping — couldn't allocate PSRAM block"));
        free(sram);
        return;
    }
    memset(sram, 0xA5, N);

    // SRAM → SRAM
    uint8_t *sram2 = (uint8_t *)heap_caps_malloc(N, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (sram2) {
        uint32_t t0 = micros();
        memcpy(sram2, sram, N);
        uint32_t dt = micros() - t0;
        Serial.printf("  SRAM  → SRAM  : %6lu us (%5.1f MB/s)\n",
                      (unsigned long)dt, dt ? (N / (1024.0 * 1024.0)) * 1e6 / dt : 0.0);
        free(sram2);
    }

    // SRAM → PSRAM (write)
    uint32_t t0 = micros();
    memcpy(psram, sram, N);
    uint32_t dt = micros() - t0;
    Serial.printf("  SRAM  → PSRAM : %6lu us (%5.1f MB/s)  [PSRAM write]\n",
                  (unsigned long)dt, dt ? (N / (1024.0 * 1024.0)) * 1e6 / dt : 0.0);

    // PSRAM → SRAM (read)
    t0 = micros();
    memcpy(sram, psram, N);
    dt = micros() - t0;
    Serial.printf("  PSRAM → SRAM  : %6lu us (%5.1f MB/s)  [PSRAM read]\n",
                  (unsigned long)dt, dt ? (N / (1024.0 * 1024.0)) * 1e6 / dt : 0.0);

    // PSRAM → PSRAM
    uint8_t *psram2 = (uint8_t *)heap_caps_malloc(N, MALLOC_CAP_SPIRAM);
    if (psram2) {
        t0 = micros();
        memcpy(psram2, psram, N);
        dt = micros() - t0;
        Serial.printf("  PSRAM → PSRAM : %6lu us (%5.1f MB/s)\n",
                      (unsigned long)dt, dt ? (N / (1024.0 * 1024.0)) * 1e6 / dt : 0.0);
        free(psram2);
    }

    free(psram);
    free(sram);
}

// ─── HTTPS throughput benchmark ──────────────────────────────────────
// Times N GETs of a parameterised URL. The setup+handshake time
// captures TLS work (allocation-sensitive — mbedTLS record buffers
// and certificate chain live here). The body time captures bulk
// download speed where lwIP buffer locality matters.
static void bench_https(const char *url, const char *label, int iterations) {
    Serial.printf("\n=== BENCH: HTTPS GET %s ===\n", label);
    Serial.printf("  url: %s  iterations: %d\n", url, iterations);
    if (WiFi.status() != WL_CONNECTED) {
        Serial.println(F("  skipping — WiFi not connected"));
        return;
    }

    uint32_t total_setup_ms = 0;
    uint32_t total_body_ms  = 0;
    int      success        = 0;
    size_t   total_bytes    = 0;

    for (int i = 0; i < iterations; i++) {
        WiFiClientSecure client;
        client.setInsecure();
        client.setHandshakeTimeout(12);
        HTTPClient https;

        uint32_t t0 = millis();
        if (!https.begin(client, url)) {
            Serial.printf("  [%2d] begin failed\n", i);
            delay(500); continue;
        }
        int code = https.GET();
        uint32_t t1 = millis();
        if (code != 200) {
            Serial.printf("  [%2d] HTTP %d (setup=%lums)\n",
                          i, code, (unsigned long)(t1 - t0));
            https.end();
            delay(500); continue;
        }
        String body = https.getString();
        uint32_t t2 = millis();
        Serial.printf("  [%2d] setup+handshake=%4lums body=%5lums bytes=%6u\n",
                      i, (unsigned long)(t1 - t0), (unsigned long)(t2 - t1),
                      (unsigned)body.length());
        total_setup_ms += (t1 - t0);
        total_body_ms  += (t2 - t1);
        total_bytes    += body.length();
        success++;
        https.end();
        delay(500);
    }

    Serial.printf("  ── %s SUMMARY (%d/%d ok) ──\n", label, success, iterations);
    if (success > 0) {
        Serial.printf("    avg setup+handshake: %5lu ms\n",
                      (unsigned long)(total_setup_ms / success));
        Serial.printf("    avg body download:   %5lu ms\n",
                      (unsigned long)(total_body_ms / success));
        Serial.printf("    avg total:           %5lu ms\n",
                      (unsigned long)((total_setup_ms + total_body_ms) / success));
        Serial.printf("    avg bytes:           %5u\n",
                      (unsigned)(total_bytes / success));
        if (total_body_ms > 0) {
            double avg_kb_per_sec = (total_bytes / 1024.0) / (total_body_ms / 1000.0);
            Serial.printf("    avg body throughput: %5.1f KB/s\n", avg_kb_per_sec);
        }
    } else {
        Serial.println(F("    NO REQUESTS SUCCEEDED"));
    }
}

// ─── HeatSync NASA decoder allocation-pattern reproducer ──────────────
// Goal: make this MWE faithfully reproduce HeatSync's Crash B (IWDT in
// loopBus → Packet::decode → vector::push_back → operator new → malloc →
// multi_heap_internal_lock TIMEOUT). Earlier reproducer attempts failed
// because they hit TWDT (sustained CPU hog) instead of IWDT (spinlock
// contention). The correct pattern is BURSTY allocations rate-limited
// to the Samsung NASA bus rate (~30 Hz), so the main loop yields between
// bursts but the heap is hit hard enough to contend with WiFi/lwIP
// ISR allocations on Core 0.
//
// Switch between BUG and FIX with REPRO_USE_FIX below, reflash, and
// observe whether the IWDT goes away.

#define REPRO_USE_FIX 0   // 0 = HeatSync's old buggy code, 1 = the fix

// Mirror HeatSync's MessageSet size exactly — the union with a 256-byte
// Buffer dominates, so each element is ~264 bytes. Matching size matters
// for the allocator (it picks a free block based on size).
struct MessageSetMock {
    uint16_t messageNumber;
    uint8_t  type;
    union {
        long value;
        struct { uint8_t size; uint8_t data[255]; } structure;
    };
    uint16_t size;
};

// File-static, just like HeatSync's `Packet packet_;` — the `messages`
// vector inside `packet_` is what gets push_back'd into every decode.
static std::vector<MessageSetMock> g_messages;

// Identical allocation pattern to esphome::samsung_ac::Packet::decode
// from src/nasa/protocol_nasa.cpp:
//   - line 378 (buggy):  std::vector<uint8_t> pkt(begin, end)   — fresh vec per call
//   - line 415-421 (buggy):  messages.clear(); for(N) push_back  — log2(N) reallocs
// The fix replaces these with a static buffer + reserve(capacity).
static void simulateNasaDecode(const uint8_t *fakeBuffer, size_t total_len, int capacity) {
#if REPRO_USE_FIX
    // ── FIX: static buffer + reserve up-front ──────────────────────
    static std::vector<uint8_t> pkt;
    pkt.assign(fakeBuffer, fakeBuffer + total_len);
    g_messages.clear();
    g_messages.reserve(capacity);
#else
    // ── BUG: fresh vector + unreserved push_back loop ─────────────
    std::vector<uint8_t> pkt(fakeBuffer, fakeBuffer + total_len);
    g_messages.clear();
#endif
    for (int i = 0; i < capacity; i++) {
        MessageSetMock m{};
        m.messageNumber = (uint16_t)(pkt[i % total_len] | (pkt[(i + 1) % total_len] << 8));
        m.type          = pkt[(i + 2) % total_len] & 0x07;
        m.value         = pkt[(i + 3) % total_len];
        m.size          = 3;
        g_messages.push_back(m);
    }
}

// Periodic HTTPS worker — matches HeatSync's httpsWorkerSetup() which
// fetches weather/carbon/octopus URLs on a periodic timer. Crucially
// this runs on a separate task pinned to Core 0 with its own stack,
// matching HeatSync's threading model. The TLS handshake + body fetch
// is the workload that's load-bearing in HeatSync's crash — we have
// to do it the same way to get the same allocation pattern.
static void httpsWorkerLoop(void *) {
    // Stagger first fetch so it lands after WiFi is solid and other
    // setup has settled, like HeatSync's "boot stabilisation" window.
    vTaskDelay(pdMS_TO_TICKS(45000));
    for (;;) {
        WiFiClientSecure client;
        client.setInsecure();   // skip cert validation for the test
        HTTPClient http;
        Serial.println(F("[https-worker] GET https://api.open-meteo.com/v1/forecast?latitude=51.5&longitude=-0.1&hourly=temperature_2m"));
        const uint32_t hb = (uint32_t)ESP.getFreeHeap();
        if (http.begin(client, "https://api.open-meteo.com/v1/forecast?latitude=51.5&longitude=-0.1&hourly=temperature_2m")) {
            int code = http.GET();
            int len = http.getSize();
            Serial.printf("[https-worker] code=%d size=%d heap_before=%u after=%u\n",
                          code, len, (unsigned)hb, (unsigned)ESP.getFreeHeap());
            http.end();
        } else {
            Serial.println(F("[https-worker] http.begin failed"));
        }
        // 30s between fetches — same cadence band as HeatSync's bg fetchers
        vTaskDelay(pdMS_TO_TICKS(30000));
    }
}

void loop() {
    // Pet the task watchdog every iteration so TWDT doesn't fire from
    // our own neglect. HeatSync does this via watchdogPetLoop(). Without
    // this, the previous "TWDT after 30s" observations were just us
    // forgetting to pet, not actual heap-spinlock contention.
    esp_task_wdt_reset();

    psramProbe::tick(millis());

    // BISECT 2026-06-12: poll UART1 (F3/F4-equivalent) every loop, same
    // hot path as HeatSync's loopBusF3F4. The crash hits exactly
    // .available() / .read() → xQueueSemaphoreTake on this UART's rx_mux.
    while (busUartF3F4.available()) {
        (void)busUartF3F4.read();
    }

    // Continuous UART2 read drain — HeatSync's loopBus polls busUart.read()
    // on every loop iteration regardless of whether bytes are present.
    // The hot path is `while (busUart.available()) { ... }`. Even with
    // nothing connected to the pins, the iteration through the UART
    // driver's RX semaphore happens every loop. This is the Mode B
    // crash site in HeatSync.
    // Read real Samsung NASA bus bytes into a vector — and FEED them to
    // simulateNasaDecode when we have a plausible frame. This is the
    // closest we can get to HeatSync's loopBus → Packet::decode path
    // without copying the whole NASA protocol code in. Heat pump is
    // physically connected on UART2 GPIO5/6.
    static std::vector<uint8_t> rxBuf;
    static bool rxBufReserved = false;
    if (!rxBufReserved) { rxBuf.reserve(1024); rxBufReserved = true; }
    static uint32_t totalBytes = 0;
    while (busUart.available()) {
        uint8_t b = (uint8_t)busUart.read();
        rxBuf.push_back(b);
        totalBytes++;
    }
    // Periodic log of bytes-received so we can confirm bus is alive
    static uint32_t lastBusLog = 0;
    if (millis() - lastBusLog >= 10000) {
        lastBusLog = millis();
        Serial.printf("[bus] %lu bytes received total · rxBuf=%u\n",
                      (unsigned long)totalBytes, (unsigned)rxBuf.size());
    }
    // If buffer has a plausible NASA frame (>14 bytes starting with 0x32),
    // drain via decoder pattern. NASA frames are 0x32 size_hi size_lo ...
    while (rxBuf.size() >= 16 && rxBuf[0] == 0x32) {
        uint16_t size = ((uint16_t)rxBuf[1] << 8) | rxBuf[2];
        uint16_t total_len = size + 2;
        if (size < 14 || size > 1500 || total_len > rxBuf.size()) {
            // Not enough data yet, or invalid — discard 1 byte and resync
            if (size < 14 || size > 1500) {
                rxBuf.erase(rxBuf.begin());
            } else {
                break;  // wait for more bytes
            }
            continue;
        }
        // Got a complete frame — exercise the decoder pattern with REAL bytes
        const int capacity = (int)rxBuf[12];  // NASA capacity field
        simulateNasaDecode(rxBuf.data(), total_len, capacity);
        rxBuf.erase(rxBuf.begin(), rxBuf.begin() + total_len);
    }
    if (rxBuf.size() > 900) rxBuf.clear();   // hard cap
    if (rxBuf.size() > 0 && rxBuf[0] != 0x32) {
        // Skip noise bytes
        auto it = std::find(rxBuf.begin(), rxBuf.end(), 0x32);
        if (it == rxBuf.end()) rxBuf.clear();
        else rxBuf.erase(rxBuf.begin(), it);
    }

    // BISECT 2026-06-11: actively call HeatSync's NASA decoder +
    // encoder every loop iteration. process_data feeds the byte
    // buffer into try_decode_nasa_packet + process_nasa_packet;
    // packet.encode() builds a synthetic frame so the encode path
    // is exercised too. This is the runtime path the bisect implicated.
    if (!rxBuf.empty()) {
        esphome::samsung_ac::process_data(rxBuf, &g_stub_target);
    }
    static uint32_t lastEncodeMs = 0;
    if (millis() - lastEncodeMs > 50) {  // 20 Hz, similar to bus rate
        lastEncodeMs = millis();
        esphome::samsung_ac::Packet pkt;
        // Fill a minimal address + command so encode has work to do.
        pkt.sa.klass = esphome::samsung_ac::AddressClass::Indoor;
        pkt.sa.channel = 0;
        pkt.sa.address = 0;
        pkt.da.klass = esphome::samsung_ac::AddressClass::Outdoor;
        pkt.da.channel = 0;
        pkt.da.address = 0xc8;
        pkt.command.packetType = esphome::samsung_ac::PacketType::Normal;
        pkt.command.dataType = esphome::samsung_ac::DataType::Request;
        pkt.command.packetNumber = (uint8_t)(millis() & 0xff);
        // A single small message — same shape HeatSync sends frequently.
        esphome::samsung_ac::MessageSet ms(esphome::samsung_ac::MessageNumber::VAR_in_temp_room_f);
        ms.value = 235;  // 23.5 °C
        pkt.messages.push_back(ms);
        auto __bytes = pkt.encode();
        (void)__bytes;
    }

    // Periodically write to PSRAM blocks to keep them "hot" — mirrors
    // M5GFX framebuffer refresh (~30 Hz tearing) and HeatSync's sniffer
    // history / event log writes. Each refresh writes ~64 KB to PSRAM,
    // exercising the cache writeback path that #12480's bug was about.
    static uint32_t lastPsramWrite = 0;
    if (millis() - lastPsramWrite >= 33 && g_psramBlocks[0]) {
        lastPsramWrite = millis();
        const uint32_t t = millis();
        // Refresh half of block 0 with a moving pattern (mimics partial
        // framebuffer update — common in M5GFX with dirty-rect rendering).
        uint32_t off = (t * 1024) % (64 * 1024);
        for (size_t i = 0; i < 8 * 1024; i++) {
            g_psramBlocks[0][off + i] = (uint8_t)(i ^ t);
        }
        // Append-style write to block 1 (mimics sniffer history ring)
        if (g_psramBlocks[1]) {
            uint32_t off1 = (t * 32) % (60 * 1024);
            for (size_t i = 0; i < 256; i++) g_psramBlocks[1][off1 + i] = (uint8_t)t;
        }
    }

    server.handleClient();

    // Drive simulateNasaDecode at ~30 Hz to match the Samsung NASA bus
    // rate (9600 baud · ~30-byte typical packets ≈ 32 packets/sec).
    // This gives bursty allocation pressure that yields between bursts —
    // exactly what HeatSync's loopBus produces under real bus traffic.
    static uint32_t lastPacket = 0;
    if (millis() - lastPacket >= 33) {
        lastPacket = millis();
        static uint8_t fakeData[256];
        // Mutate the buffer so PSRAM cache lines aren't trivially reused.
        for (size_t i = 0; i < sizeof(fakeData); i++) {
            fakeData[i] = (uint8_t)(i ^ millis());
        }
        // Typical NASA packet: 80 bytes payload, 5-12 message sets.
        const int capacity = 5 + (int)(millis() & 0x07);
        simulateNasaDecode(fakeData, 80, capacity);
    }

    static uint32_t last = 0;
    if (millis() - last >= 1000) {
        last = millis();
        Serial.printf("[%lus] alive heap_free=%u largest=%u spiram_free=%u use_fix=%d\n",
                      (unsigned long)(millis() / 1000),
                      (unsigned)ESP.getFreeHeap(),
                      (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_8BIT),
                      (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
                      REPRO_USE_FIX);
    }
    delay(10);
}
