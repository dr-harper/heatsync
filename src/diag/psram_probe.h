#pragma once
#include <stdint.h>

// 4 MB PSRAM integrity probe — validates that PSRAM stays bit-correct
// under HeatSync's WiFi + BLE + bus workload after the 2026-06-12
// wifi_malloc-to-internal fix. Disposable: delete the .h, .cpp, and the
// two call sites in samsung_controller.ino once we trust PSRAM.
//
// Allocates 4 MB at boot, fills with a deterministic per-offset LCG
// pattern. tick() scans 256 KB per call (≤ once per second) and logs
// any byte that doesn't match. Auto-repairs on mismatch so the same
// corruption isn't re-reported every sweep — but the total mismatch
// count tells you whether corruption keeps happening or was a one-off.
namespace psramProbe {
    void setup();
    void tick(uint32_t now_ms);
}
