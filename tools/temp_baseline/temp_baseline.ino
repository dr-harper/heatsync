// Minimal baseline thermal test for the M5 Atom Lite.
//
// Compiles as a standalone sketch — flash it instead of the HeatSync
// firmware to measure what THIS specific ESP32-PICO-D4 chip reads
// from its on-die temp sensor under a known, minimal workload.
//
// Goal: separate "hot because of HeatSync's workload" from "hot
// because this specific die's sensor reads high" from "hot because
// the WiFi PA is on".
//
// Three test phases, 5 min each, printed over Serial @ 115200:
//   Phase 1 — CPU @ 80 MHz, WiFi OFF       (absolute floor)
//   Phase 2 — CPU @ 80 MHz, WiFi STA on    (PA contribution)
//   Phase 3 — CPU @ 240 MHz, WiFi STA on   (full clock contribution)
//
// After 15 min the sketch prints a summary table.
//
// Flash:   ./build.sh tool temp_baseline
// Revert:  ./build.sh upload   (from the project root, reflashes HeatSync)
//
// Watch serial:  screen /dev/cu.usbserial-* 115200
//                (or `arduino-cli monitor -p <port> -c baudrate=115200`)
//
// Note: SSID/password are read from your saved WiFi creds in NVS so
// you don't need to type them — same store HeatSync uses. If the
// device has never been onboarded, WiFi phases will skip.

#include <WiFi.h>
#include <Preferences.h>

constexpr uint32_t PHASE_DURATION_MS = 5 * 60 * 1000;
constexpr uint32_t SAMPLE_INTERVAL_MS = 5 * 1000;

struct Phase {
    const char *name;
    uint32_t    cpuMhz;
    bool        wifi;
};

static const Phase phases[] = {
    {"P1 · CPU=80, WiFi=off",  80,  false},
    {"P2 · CPU=80, WiFi=on",   80,  true},
    {"P3 · CPU=240, WiFi=on",  240, true},
};

struct PhaseStats {
    float min = 999, max = -999, sum = 0;
    int   n = 0;
    void add(float t) {
        if (t < min) min = t;
        if (t > max) max = t;
        sum += t; n++;
    }
    float mean() const { return n ? sum / n : NAN; }
};

static PhaseStats stats[3];

static void loadWifiCreds(String &ssid, String &pass) {
    Preferences p;
    if (!p.begin("wifi", true)) return;
    ssid = p.getString("ssid", "");
    pass = p.getString("pass", "");
    p.end();
}

static void connectWifi() {
    String ssid, pass;
    loadWifiCreds(ssid, pass);
    if (ssid.isEmpty()) {
        Serial.println(F("[wifi] no saved creds — skipping WiFi phases"));
        return;
    }
    Serial.printf("[wifi] connecting to %s\n", ssid.c_str());
    WiFi.mode(WIFI_STA);
    WiFi.begin(ssid.c_str(), pass.c_str());
    uint32_t start = millis();
    while (WiFi.status() != WL_CONNECTED && millis() - start < 15000) {
        delay(200);
    }
    if (WiFi.status() == WL_CONNECTED) {
        Serial.printf("[wifi] up — %s · RSSI %d dBm\n",
                      WiFi.localIP().toString().c_str(),
                      WiFi.RSSI());
    } else {
        Serial.println(F("[wifi] failed to connect"));
    }
}

static void disconnectWifi() {
    WiFi.disconnect(true);
    WiFi.mode(WIFI_OFF);
    delay(200);
}

static void runPhase(int idx) {
    const Phase &ph = phases[idx];
    Serial.printf("\n=== %s ===\n", ph.name);

    setCpuFrequencyMhz(ph.cpuMhz);
    Serial.printf("[cpu] now %lu MHz\n", (unsigned long)getCpuFrequencyMhz());

    if (ph.wifi) connectWifi();
    else         disconnectWifi();

    // Settle for 10 s so the chip reaches phase-specific equilibrium
    // before we start logging.
    Serial.println(F("[settle] 10 s..."));
    delay(10000);

    uint32_t start = millis();
    uint32_t lastSample = 0;
    while (millis() - start < PHASE_DURATION_MS) {
        uint32_t now = millis();
        if (now - lastSample >= SAMPLE_INTERVAL_MS) {
            lastSample = now;
            float t = temperatureRead();
            int   r = ph.wifi ? WiFi.RSSI() : 0;
            stats[idx].add(t);
            Serial.printf("[%s] t=%4lus  chip=%5.1f C  rssi=%4d dBm  heap=%lu\n",
                          ph.name,
                          (unsigned long)((now - start) / 1000),
                          t, r,
                          (unsigned long)ESP.getFreeHeap());
        }
        delay(50);
    }

    const auto &s = stats[idx];
    Serial.printf("[%s] mean=%.1f  min=%.1f  max=%.1f  range=%.1f  (n=%d)\n",
                  ph.name, s.mean(), s.min, s.max, s.max - s.min, s.n);
}

void setup() {
    Serial.begin(115200);
    delay(500);
    Serial.println(F("\n=== temp baseline test ==="));
    Serial.println(F("Three 5-min phases. Total ~15 min + summary."));

    for (int i = 0; i < 3; i++) {
        runPhase(i);
    }

    Serial.println(F("\n=== SUMMARY ==="));
    Serial.println(F("phase                     mean    min    max  range"));
    for (int i = 0; i < 3; i++) {
        const auto &s = stats[i];
        Serial.printf("%-22s  %5.1f  %5.1f  %5.1f  %5.1f\n",
                      phases[i].name, s.mean(), s.min, s.max, s.max - s.min);
    }
    Serial.println(F("\nDone. Power-cycle to repeat, or flash HeatSync."));
}

void loop() {
    delay(60000);  // idle — summary already printed
}
