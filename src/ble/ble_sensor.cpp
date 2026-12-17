#include "src/ble/ble_sensor.h"
#include "config.h"

#if !HEATSYNC_BLE_ENABLED
// ──────────────────────────────────────────────────────────────────────────
// BLE disabled — stubs only. Avoids pulling NimBLE into the binary (~100 KB
// flash, ~50 KB RAM). Re-enable via HEATSYNC_BLE_ENABLED in config.h.
// The literal NimBLE include below must stay textually absent when 0 —
// arduino-cli's library scanner doesn't respect preprocessor conditionals.
// ──────────────────────────────────────────────────────────────────────────
void   setupBle()             {}
void   loopBle()              {}
std::vector<BleSensor> bleSensors() { return {}; }
bool   blePair  (const std::string &, const String &) { return false; }
bool   bleUnpair(const std::string &)                 { return false; }
size_t blePairedCount()       { return 0; }
BleFreshSensor bleFreshest()  { return BleFreshSensor{false, NAN, 0, "", ""}; }
void   blePauseScan()         {}
void   bleResumeScan()        {}
BleScannerState bleScannerState() { return BleScannerState{false, 0, 0}; }
#else
#include <NimBLEDevice.h>
#include <Preferences.h>
#include <map>
#include <cmath>
#include "src/hw/event_log.h"   // EVT_W for the scan-resume failure path

namespace {

constexpr const char *NVS_NS = "ble_pairs";
constexpr uint32_t    STALE_UNPAIRED_MS = 5 * 60 * 1000;   // 5 min

struct Entry {
    BleSensor sensor;
};

std::map<std::string, Entry> sensors;     // keyed by MAC
NimBLEScan *scanInstance = nullptr;

// ─── MAC formatting helpers ───────────────────────────────────────────────

std::string formatMac(const NimBLEAddress &addr) {
    std::string s = addr.toString();
    // NimBLE returns lower-case already, but be defensive.
    for (auto &c : s) c = tolower((unsigned char)c);
    return s;
}

// NVS keys are capped at 15 chars. MAC strings are 17. Use the last 12 chars
// (no colons) as the key.
String nvsKeyForMac(const std::string &mac) {
    String k;
    for (char c : mac) if (c != ':') k += c;
    if (k.length() > 15) k.remove(0, k.length() - 15);
    return k;
}

// ─── Advertising packet decoders ─────────────────────────────────────────

// Xiaomi LYWSD03MMC with ATC1441 firmware:
//   Service data UUID 0x181A, payload (13 bytes):
//     [0..5]  MAC (BE)
//     [6..7]  temp     int16 BE, scale 0.1 °C
//     [8]     humidity uint8 (%)
//     [9]     battery  uint8 (%)
//     [10..11] battery mV uint16 BE
//     [12]    advertising counter
bool decodeXiaomiAtc(const std::string &svcData, BleSensor &out) {
    if (svcData.size() < 13) return false;
    const uint8_t *p = reinterpret_cast<const uint8_t *>(svcData.data());

    int16_t temp = (int16_t)((p[6] << 8) | p[7]);
    out.temperatureC = temp * 0.1f;
    out.humidity     = (float)p[8];
    out.battery      = (float)p[9];
    out.kind         = BleSensorKind::Xiaomi_ATC;
    return true;
}

// BTHome v2 — open IoT-sensor BLE format. Service data UUID 0xFCD2.
//
// Packet layout:
//   [0]    Info byte: bit 0 = encryption flag (only 0/unencrypted
//          supported here; encrypted needs a bind key), bits 5-7 =
//          version (must be 2).
//   [1..]  Sequence of (objectID, value) entries. Value LENGTH is
//          implicit per object ID — see bthomeObjLen below for the
//          subset we recognise. Multi-byte values are little-endian.
//
// Object IDs in our table cover the common sensor catalogue; unknown
// IDs abort the walk (we can't safely skip without knowing the size).
// Reference: https://bthome.io/format/
static int bthomeObjLen(uint8_t id) {
    switch (id) {
        case 0x00: return 1;  // packet ID
        case 0x01: return 1;  // battery %
        case 0x02: return 2;  // temperature sint16 / 100
        case 0x03: return 2;  // humidity uint16 / 100
        case 0x04: return 3;  // pressure
        case 0x05: return 3;  // illuminance
        case 0x06: return 2;  // mass kg
        case 0x07: return 2;  // mass lb
        case 0x08: return 2;  // dewpoint
        case 0x09: return 1;  // count
        case 0x0A: return 3;  // energy
        case 0x0B: return 3;  // power
        case 0x0C: return 2;  // voltage
        case 0x0D: return 2;  // pm2.5
        case 0x0E: return 2;  // pm10
        case 0x0F: return 1;  // generic boolean
        case 0x10: return 1;  // power on/off
        case 0x11: return 1;  // opening
        case 0x12: return 2;  // CO2
        case 0x13: return 2;  // TVOC
        case 0x14: return 2;  // moisture
        case 0x2D: return 1;  // button
        case 0x2E: return 1;  // humidity uint8 (alt simpler encoding)
        case 0x3A: return 1;  // button (alt)
        default:   return -1; // unknown — caller bails
    }
}

bool decodeBthomeV2(const std::string &svcData, BleSensor &out) {
    if (svcData.size() < 1) return false;
    const uint8_t *p = reinterpret_cast<const uint8_t *>(svcData.data());

    uint8_t info = p[0];
    if (info & 0x01) return false;                  // encrypted — no bind key
    if (((info >> 5) & 0x07) != 2) return false;    // not v2

    size_t i = 1;
    bool gotTempOrHum = false;
    while (i < svcData.size()) {
        uint8_t id = p[i++];
        int len = bthomeObjLen(id);
        if (len < 0) break;                          // unknown ID — bail
        if (i + (size_t)len > svcData.size()) break; // truncated

        if (id == 0x01) {
            out.battery = (float)p[i];
        } else if (id == 0x02) {
            int16_t raw = (int16_t)((uint16_t)p[i] | ((uint16_t)p[i + 1] << 8));
            out.temperatureC = raw / 100.0f;
            gotTempOrHum = true;
        } else if (id == 0x03) {
            uint16_t raw = (uint16_t)p[i] | ((uint16_t)p[i + 1] << 8);
            out.humidity = raw / 100.0f;
            gotTempOrHum = true;
        } else if (id == 0x2E) {
            out.humidity = (float)p[i];
            gotTempOrHum = true;
        }
        // Other IDs: skip past their value bytes without surfacing.

        i += (size_t)len;
    }

    if (!gotTempOrHum) return false;
    out.kind = BleSensorKind::BTHome_v2;
    return true;
}

// Govee H5075:
//   Manufacturer data starts with 0xEC 0x88 (BE) followed by:
//     [2]    0x00
//     [3..5] packed temp + humidity (24-bit)
//     [6]    battery (%)
// Sign bit of the 24-bit value indicates negative temperature.
// temp = (raw / 10000.0) deg; humidity = (raw % 1000) / 10
bool decodeGoveeH5075(const std::string &mfgData, BleSensor &out) {
    if (mfgData.size() < 7) return false;
    const uint8_t *p = reinterpret_cast<const uint8_t *>(mfgData.data());
    // ManufID can appear as 0xEC88 or 0x88EC depending on endian — both work.
    bool ok = (p[0] == 0x88 && p[1] == 0xEC) ||
              (p[0] == 0xEC && p[1] == 0x88);
    if (!ok) return false;

    uint32_t raw = ((uint32_t)p[3] << 16) | ((uint32_t)p[4] << 8) | p[5];
    bool neg = (raw & 0x800000) != 0;
    if (neg) raw &= 0x7FFFFF;
    float t = (float)raw / 10000.0f;
    if (neg) t = -t;
    float h = (raw % 1000) / 10.0f;
    if (t < -40 || t > 100) return false;        // sanity

    out.temperatureC = t;
    out.humidity     = h;
    out.battery      = (float)p[6];
    out.kind         = BleSensorKind::Govee_H5075;
    return true;
}

// ─── Scan callback ───────────────────────────────────────────────────────

// Raw advertising-packet counter. Increments on every onResult call,
// regardless of whether the packet decodes as one of our supported
// sensors. Surfaced via bleScannerState() → /api/diagnose so we can
// confirm remotely whether the scanner is alive without USB serial.
// Caught a bug in v0.8.13 where BleScanPause's resume left the
// scanner silently stopped — counter stayed flat at zero.
uint32_t rawAdvCount = 0;
uint32_t lastAdvMs   = 0;

class ScanCallbacks : public NimBLEScanCallbacks {
public:
    void onResult(const NimBLEAdvertisedDevice *dev) override {
        rawAdvCount++;
        lastAdvMs = millis();

        BleSensor s{};
        s.temperatureC = NAN;
        s.humidity     = NAN;
        s.battery      = NAN;
        s.rssi         = dev->getRSSI();

        // Match service-data UUIDs first: ATC1441 (0x181A) and BTHome
        // v2 (0xFCD2). Order is intent — try ATC1441 first because its
        // fixed 13-byte layout is unambiguous; BTHome packets can be
        // shorter and the type walk needs to abort cleanly on unknown IDs.
        bool decoded = false;
        if (dev->haveServiceData()) {
            for (int i = 0; i < dev->getServiceDataCount() && !decoded; i++) {
                NimBLEUUID uuid = dev->getServiceDataUUID(i);
                if (uuid.equals(NimBLEUUID((uint16_t)0x181A))) {
                    decoded = decodeXiaomiAtc(dev->getServiceData(i), s);
                } else if (uuid.equals(NimBLEUUID((uint16_t)0xFCD2))) {
                    decoded = decodeBthomeV2(dev->getServiceData(i), s);
                }
            }
        }

        // Try Govee — manufacturer-data path, separate from service-data.
        if (!decoded && dev->haveManufacturerData()) {
            if (decodeGoveeH5075(dev->getManufacturerData(), s)) {
                decoded = true;
            }
        }

        if (!decoded) return;   // ignore everything else

        s.mac = formatMac(dev->getAddress());
        s.lastSeenMs = millis();

        auto it = sensors.find(s.mac);
        if (it == sensors.end()) {
            // First sight — fresh entry, unpaired
            sensors[s.mac].sensor = s;
        } else {
            // Update reading, preserve name/paired state
            BleSensor &existing = it->second.sensor;
            float te = s.temperatureC, hu = s.humidity, ba = s.battery;
            std::string name = existing.name;
            bool paired = existing.paired;
            existing = s;
            existing.temperatureC = te;
            existing.humidity     = hu;
            existing.battery      = ba;
            existing.name         = name;
            existing.paired       = paired;
        }
    }
};

ScanCallbacks scanCallbacks;

// ─── Persistence ─────────────────────────────────────────────────────────

void loadPairs() {
    Preferences p;
    if (!p.begin(NVS_NS, true)) return;
    // Preferences doesn't expose key iteration; we keep pairings discoverable
    // by walking the in-memory sensor map and probing NVS by suffix. Pairing
    // events also save the MAC to a CSV-style index key.
    String idx = p.getString("_index", "");
    p.end();

    int start = 0;
    while (start < (int)idx.length()) {
        int comma = idx.indexOf(',', start);
        if (comma < 0) comma = idx.length();
        String mac = idx.substring(start, comma);
        if (mac.length() == 17) {     // sanity
            Preferences p2;
            p2.begin(NVS_NS, true);
            String name = p2.getString(nvsKeyForMac(mac.c_str()).c_str(), "");
            p2.end();
            std::string macStr = mac.c_str();
            Entry &e = sensors[macStr];
            e.sensor.mac    = macStr;
            e.sensor.name   = name.c_str();
            e.sensor.paired = true;
            e.sensor.kind   = BleSensorKind::Unknown;
            e.sensor.temperatureC = NAN;
            e.sensor.humidity     = NAN;
            e.sensor.battery      = NAN;
        }
        start = comma + 1;
    }
    Serial.printf("[ble] loaded %u paired sensors\n", (unsigned)sensors.size());
}

void writeIndex() {
    String idx;
    for (auto &kv : sensors) {
        if (!kv.second.sensor.paired) continue;
        if (idx.length()) idx += ',';
        idx += kv.first.c_str();
    }
    Preferences p;
    p.begin(NVS_NS, false);
    p.putString("_index", idx);
    p.end();
}

} // anonymous namespace

// ─── Public API ───────────────────────────────────────────────────────────

void setupBle() {
    Serial.println(F("[ble] starting NimBLE scanner"));
    NimBLEDevice::init("heatsync");

    // Tame radio coexistence with WiFi: low TX power for scanning is fine.
    NimBLEDevice::setPower(3);

    scanInstance = NimBLEDevice::getScan();
    scanInstance->setScanCallbacks(&scanCallbacks, false);
    scanInstance->setActiveScan(false);   // passive — won't send scan requests
    // Duty cycle deliberately low. BLE temp sensors (Xiaomi LYWSD,
    // ATC custom firmware, Govee) advertise every 1-10 s, so we don't
    // need to be receiving every 50 ms — that just keeps the radio
    // hot. 1600 / 40 = 1000 ms interval / 25 ms window = 2.5 % radio
    // duty. We still catch ~5+ broadcast windows per second of wall
    // time per advertiser, and the chip runs noticeably cooler.
    scanInstance->setInterval(1600);      // units of 0.625 ms → 1000 ms
    scanInstance->setWindow(40);          // 25 ms window → 2.5 % duty
    scanInstance->setMaxResults(0);       // call callbacks immediately

    loadPairs();
    scanInstance->start(0, false);        // duration 0 = continuous
    Serial.println(F("[ble] scan started (passive, continuous)"));
}

void blePauseScan() {
    if (scanInstance && scanInstance->isScanning()) {
        scanInstance->stop();
    }
}

void bleResumeScan() {
    if (!scanInstance) return;
    // start(0, false) = continuous passive, same flags setupBle uses.
    // It returns false when the BT host is still in a transient state
    // (e.g. the just-prior stop() hasn't fully unwound). v0.8.13 ignored
    // the return value and left the scanner silently stopped for the
    // rest of the boot — leading to the "no readings for hours" bug
    // the user hit minutes after install. Retry with small increasing
    // delays usually unblocks within 50-150 ms.
    for (int attempt = 1; attempt <= 5; ++attempt) {
        if (scanInstance->start(0, false)) return;
        delay(50 * attempt);    // 50, 100, 150, 200, 250 ms
    }
    EVT_W("ble · scan resume failed after 5 attempts (heap=%u largest=%u) — radio may be stuck",
          (unsigned)ESP.getFreeHeap(), (unsigned)ESP.getMaxAllocHeap());
}

BleScannerState bleScannerState() {
    BleScannerState st{};
    st.scanning    = scanInstance && scanInstance->isScanning();
    st.rawAdvCount = rawAdvCount;
    st.lastAdvMs   = lastAdvMs;
    return st;
}

void loopBle() {
    // Expire stale unpaired entries to keep the table tidy.
    uint32_t now = millis();
    for (auto it = sensors.begin(); it != sensors.end(); ) {
        if (!it->second.sensor.paired &&
            (now - it->second.sensor.lastSeenMs) > STALE_UNPAIRED_MS) {
            it = sensors.erase(it);
        } else {
            ++it;
        }
    }
}

std::vector<BleSensor> bleSensors() {
    std::vector<BleSensor> out;
    out.reserve(sensors.size());
    for (auto &kv : sensors) out.push_back(kv.second.sensor);
    std::sort(out.begin(), out.end(),
              [](const BleSensor &a, const BleSensor &b) { return a.rssi > b.rssi; });
    return out;
}

bool blePair(const std::string &mac, const String &name) {
    Entry &e = sensors[mac];
    e.sensor.mac    = mac;
    e.sensor.name   = name.c_str();
    e.sensor.paired = true;
    Preferences p;
    if (!p.begin(NVS_NS, false)) return false;
    p.putString(nvsKeyForMac(mac).c_str(), name);
    p.end();
    writeIndex();
    Serial.printf("[ble] paired %s as '%s'\n", mac.c_str(), name.c_str());
    return true;
}

bool bleUnpair(const std::string &mac) {
    auto it = sensors.find(mac);
    if (it == sensors.end()) return false;
    it->second.sensor.paired = false;
    it->second.sensor.name.clear();
    Preferences p;
    if (!p.begin(NVS_NS, false)) return false;
    p.remove(nvsKeyForMac(mac).c_str());
    p.end();
    writeIndex();
    Serial.printf("[ble] unpaired %s\n", mac.c_str());
    return true;
}

size_t blePairedCount() {
    size_t n = 0;
    for (auto &kv : sensors) if (kv.second.sensor.paired) n++;
    return n;
}

BleFreshSensor bleFreshest() {
    BleFreshSensor r{false, NAN, 0, "", ""};
    uint32_t now = millis();
    uint32_t best = UINT32_MAX;
    for (auto &kv : sensors) {
        const BleSensor &s = kv.second.sensor;
        if (!s.paired) continue;
        if (std::isnan(s.temperatureC)) continue;
        uint32_t age = now - s.lastSeenMs;
        if (age < best) {
            best = age;
            r.found = true;
            r.temperatureC = s.temperatureC;
            r.ageMs = age;
            r.mac = s.mac;
            r.name = s.name;
        }
    }
    return r;
}
#endif // HEATSYNC_BLE_ENABLED
