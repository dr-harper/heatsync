#ifndef BLE_SENSOR_H
#define BLE_SENSOR_H

#include <Arduino.h>
#include <string>
#include <vector>

// BLE sensor module — passive scan for broadcast-only thermometers.
//
// Sensor support:
//   • Xiaomi LYWSD03MMC with ATC1441 custom firmware
//     (service data UUID 0x181A, fixed 13-byte payload)
//   • BTHome v2 — open IoT sensor format used by Home Assistant,
//     Theengs, ESPHome, modern ATC/PVVX firmware defaults
//     (service data UUID 0xFCD2, type-length-value object stream)
//   • Govee H5075 (manufacturer data 0xEC88)
//
// All three broadcast temperature continuously without needing to
// pair, so we stay scan-only — no GATT connections, no battery
// drain on the sensor.
//
// Sensors flagged `paired` survive reboots and are considered
// "trusted" by downstream consumers (room-temp injection). Unpaired
// sensors are observed-only and drop off after 5 minutes of silence.

enum class BleSensorKind : uint8_t {
    Unknown = 0,
    Xiaomi_ATC,
    Govee_H5075,
    BTHome_v2,
};

struct BleSensor {
    std::string  mac;            // lower-case "aa:bb:cc:dd:ee:ff"
    std::string  name;           // friendly name, empty for unpaired
    BleSensorKind kind;
    float        temperatureC;
    float        humidity;       // 0-100, NaN if unsupported
    float        battery;        // 0-100, NaN if unsupported
    int8_t       rssi;
    uint32_t     lastSeenMs;
    bool         paired;
};

void setupBle();
void loopBle();                  // Maintenance: drops stale unpaired entries

std::vector<BleSensor> bleSensors();   // Snapshot, sorted by RSSI desc

bool blePair  (const std::string &mac, const String &name);
bool bleUnpair(const std::string &mac);
size_t blePairedCount();

// Pause / resume the passive scanner. Outbound HTTPS calls (updater
// manifest poll, weather, carbon-intensity) compete with NimBLE for
// the shared radio AND for heap — mbedTLS handshake buffers need
// ~16-24 KB contiguous which fragmented heap can't always satisfy
// while BLE is hot. Pausing the scan around an HTTPS call gives WiFi
// the airtime + reduces heap pressure enough that TLS handshakes
// succeed reliably. The BleScanPause RAII helper below auto-resumes
// on any exit path. No-op when HEATSYNC_BLE_ENABLED=0.
//
// bleResumeScan retries internally because scanInstance->start(0,
// false) can return false if the BT host is still in a transient
// "stopping" state — observed in v0.8.13 leaving the scanner
// silently off until the next reboot.
void blePauseScan();
void bleResumeScan();

struct BleScanPause {
    BleScanPause()  { blePauseScan(); }
    ~BleScanPause() { bleResumeScan(); }
};

// Diagnostics — exposed via /api/diagnose so we can verify the
// scanner is alive without USB serial. rawAdvCount increments on
// every onResult callback (decoded or not), so a non-zero +
// rising value confirms the radio is hearing BLE traffic.
struct BleScannerState {
    bool     scanning;        // scanInstance->isScanning() at query time
    uint32_t rawAdvCount;     // packets seen since boot, any source
    uint32_t lastAdvMs;       // millis() of most recent onResult
};
BleScannerState bleScannerState();

// Returns the most recently-heard reading for a paired sensor, with age.
// Used by phase 9 (room-temp injection) to decide if the value is fresh.
struct BleFreshSensor {
    bool        found;
    float       temperatureC;
    uint32_t    ageMs;
    std::string mac;
    std::string name;
};
BleFreshSensor bleFreshest();    // Across all paired sensors

#endif // BLE_SENSOR_H
