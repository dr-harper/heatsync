#ifndef SECURITY_DEVICE_IDENTITY_H
#define SECURITY_DEVICE_IDENTITY_H

// Long-lived device identity — 32 bytes of random material minted at
// first provision and stored in NVS under the "heatsync" namespace,
// key "dev_hmac". Never transmitted; used as the HMAC-SHA256 key
// signing every archive emitted by GET /api/export/session (see
// src/backup/archive_writer.cpp).
//
// See ../../shared/schemas/archive-envelope-v1.json for the wire
// contract this signs.
//
// Semantic guarantees:
//   • Stable across reboots.
//   • Stable across firmware upgrades (NVS survives OTA — see build.sh
//     partitions.csv).
//   • Reset by an explicit factoryReset() only.
//   • 32 bytes of esp_random() output — never derived from MAC / serial
//     so a compromised device doesn't leak identity for its neighbours.

#include <stdint.h>
#include <stddef.h>

namespace security {

// The identity key length in bytes.
constexpr size_t DEVICE_KEY_LEN = 32;

// The HMAC-SHA256 output in bytes (raw) + hex-encoded chars.
constexpr size_t HMAC_LEN     = 32;
constexpr size_t HMAC_HEX_LEN = 64;

// Fetch (mint-on-first-use) the device identity key. Returns true on
// success; fills `out` with DEVICE_KEY_LEN bytes. Caller should treat
// the buffer as secret and not log it.
//
// On very first call: generates 32 bytes via esp_random(), persists
// to NVS, returns them. On subsequent calls: reads from NVS. If the
// NVS entry is present but wrong size (partially corrupted), mints a
// new one — no attempt to preserve a broken key.
bool getDeviceKey(uint8_t out[DEVICE_KEY_LEN]);

// Compute HMAC-SHA256 of `msg` (length `msg_len`) keyed by the
// device identity key. Fills `out_hex` with 64 lowercase-hex chars
// + '\0'. Returns true on success. Never allocates; entire routine
// runs on the stack.
bool signHex(const uint8_t *msg, size_t msg_len, char out_hex[HMAC_HEX_LEN + 1]);

// Lowercase-hex device identifier used in the archive envelope.
// Derives from the WiFi MAC — same identifier MQTT client_id +
// OTA update path use. NOT the identity key — this one IS public.
// Fills `out` with 12 lowercase-hex chars + '\0'.
void deviceIdHex(char out[13]);

// Deletes the stored key so the next getDeviceKey() call mints a
// fresh one. Called by factory-reset. Also useful in device
// provisioning if a batch of devices somehow shared a key.
void resetDeviceKey();

}  // namespace security

#endif   // SECURITY_DEVICE_IDENTITY_H
