#include "src/security/device_identity.h"

#include <Arduino.h>
#include <Preferences.h>
#include <WiFi.h>
#include <esp_random.h>
#include <mbedtls/md.h>

#include "src/hw/event_log.h"

namespace security {

// NVS namespace + key. Matches src/core/persistence.cpp's namespace so
// factoryReset() there can wipe our key alongside the other config
// state without a separate namespace-clear call.
static constexpr const char *NVS_NS  = "heatsync";
static constexpr const char *NVS_KEY = "dev_hmac";

bool getDeviceKey(uint8_t out[DEVICE_KEY_LEN]) {
    Preferences p;
    if (!p.begin(NVS_NS, false /*rw*/)) {
        EVT_E("device_identity · NVS begin failed");
        return false;
    }
    size_t existing = p.getBytesLength(NVS_KEY);
    if (existing == DEVICE_KEY_LEN) {
        size_t got = p.getBytes(NVS_KEY, out, DEVICE_KEY_LEN);
        p.end();
        return got == DEVICE_KEY_LEN;
    }
    // Mint fresh key on first-use (or if the stored entry was the
    // wrong size — no point trying to preserve a corrupted value).
    // esp_random() is documented safe (crypto-strong) once the WiFi
    // stack is up; if this runs before WiFi is initialised the
    // fallback still delivers reasonable entropy from the on-die
    // hardware RNG.
    for (size_t i = 0; i < DEVICE_KEY_LEN; i += 4) {
        uint32_t r = esp_random();
        out[i + 0] = (uint8_t)(r);
        out[i + 1] = (uint8_t)(r >> 8);
        out[i + 2] = (uint8_t)(r >> 16);
        out[i + 3] = (uint8_t)(r >> 24);
    }
    size_t wrote = p.putBytes(NVS_KEY, out, DEVICE_KEY_LEN);
    p.end();
    if (wrote != DEVICE_KEY_LEN) {
        EVT_E("device_identity · NVS write failed (%u bytes)", (unsigned)wrote);
        return false;
    }
    EVT_I("device_identity · minted fresh 32-byte identity key (first-use)");
    return true;
}

bool signHex(const uint8_t *msg, size_t msg_len,
             char out_hex[HMAC_HEX_LEN + 1]) {
    uint8_t key[DEVICE_KEY_LEN];
    if (!getDeviceKey(key)) return false;

    const mbedtls_md_info_t *info =
        mbedtls_md_info_from_type(MBEDTLS_MD_SHA256);
    if (!info) return false;

    uint8_t raw[HMAC_LEN];
    int rc = mbedtls_md_hmac(info, key, DEVICE_KEY_LEN,
                             msg, msg_len, raw);
    // Wipe the copy of the key on the stack — cheap defence against
    // heap-dump / stack-scanning attacks.
    memset(key, 0, sizeof(key));
    if (rc != 0) return false;

    static const char HEXCHR[] = "0123456789abcdef";
    for (size_t i = 0; i < HMAC_LEN; i++) {
        out_hex[i * 2 + 0] = HEXCHR[(raw[i] >> 4) & 0xF];
        out_hex[i * 2 + 1] = HEXCHR[raw[i] & 0xF];
    }
    out_hex[HMAC_HEX_LEN] = '\0';
    return true;
}

void deviceIdHex(char out[13]) {
    uint8_t mac[6];
    WiFi.macAddress(mac);
    snprintf(out, 13, "%02x%02x%02x%02x%02x%02x",
             mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
}

void resetDeviceKey() {
    Preferences p;
    if (!p.begin(NVS_NS, false)) return;
    p.remove(NVS_KEY);
    p.end();
    EVT_W("device_identity · key wiped by explicit reset");
}

}  // namespace security
