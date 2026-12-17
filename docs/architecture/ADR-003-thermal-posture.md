# ADR-003: Thermal posture — loop yield, low-duty BLE (CPU clock reverted)
Status: accepted (CPU-clock cap reverted 2026-05-25 evening — see Consequences)
Date: 2026-05-25

## Context

The M5 Atom Lite enclosure is a 24 × 24 mm plastic case with no
airflow. Under the previous firmware posture (CPU @ 240 MHz, Arduino
loop spinning Core 1 at 100 % CPU, BLE scan at 50 % duty, WiFi
modem-sleep disabled), the on-die temp sensor read **~92 °C** and
the device occasionally went unresponsive — initially attributed to
thermal throttling, later identified as heap pressure (see ADR-001).

While diagnosing this we found and fixed four real efficiency
problems that, while not the cause of the unresponsiveness, are
clear wins regardless and were validated by the bare-metal baseline
test (see ADR-002).

## Decision

The firmware adopts the following posture by default, encoded in
`samsung_controller.ino` and `src/net/wifi_setup.cpp`:

### 1. ~~CPU @ 80 MHz cap~~ — **REVERTED**

Originally `setCpuFrequencyMhz(80)` in `setup()`, with the theory
that the digital cores running flat-out at 240 MHz were the heat
source. **Reverted on 2026-05-25** after two pieces of evidence:

1. The bare-metal baseline test (`tools/temp_baseline/`, see ADR-002)
   showed the chip-temp reading was **identical** at 80 MHz vs
   240 MHz (80.2 °C vs 80.9 °C — within sensor noise).
2. After the cap landed, the web UI became "noticeably slower" —
   JSON serialisation, mbedTLS handshakes, and HTTP response chunks
   are all genuinely ~3× slower at 80 MHz.

So we gave up real responsiveness for no thermal benefit. CPU clock
now stays at the Arduino-ESP32 default (240 MHz). The boot log
prints `[cpu] clock = 240 MHz (default)` so it's still visible.

### 2. `vTaskDelay(pdMS_TO_TICKS(2))` at end of `loop()`

The Arduino-ESP32 `loopTask` runs `while (1) { loop(); }` with no
implicit yield. Our `loop()` is a pipeline of poll-style calls
(`loopBus`, `mqtt::loop`, `loopWebServer`, `loopBle`, …) that all
return quickly when there's nothing to do. Without an explicit
yield, Core 1's IDLE task never runs, the WAITI instruction never
fires, and the digital cores burn dynamic power at full clock.

The 2-ms delay lets IDLE schedule on every loop iteration. Bus RX,
MQTT and HTTP all stay responsive because their work was already
non-blocking — the 2-ms cap on tick-to-tick is well under any
sensible deadline. CPU load on Core 1 dropped from ~100 % to ~0 %.

### 3. BLE scan: 2.5 % duty cycle

```cpp
scanInstance->setInterval(1600);  // 1000 ms interval
scanInstance->setWindow(40);      // 25 ms window
```

Previous values were 100 ms / 50 ms (50 % duty). BLE temperature
sensors (Xiaomi LYWSD, ATC, BTHome, Govee) all advertise every
1–10 s, so a 25 ms receive window per second still catches
multiple broadcasts per advertiser. The reduction is invisible in
practice but cuts the radio's on-time by 20 ×.

### 4. WiFi modem-sleep, gated on OTA

```cpp
#if HEATSYNC_OTA_ENABLED
    WiFi.setSleep(false);              // OTA needs continuous RX
#else
    WiFi.setSleep(WIFI_PS_MIN_MODEM);  // USB-only build can sleep
#endif
```

`WiFi.setSleep(false)` was added historically to make OTA reliable
(Arduino-ESP32's HTTP_MAX_DATA_WAIT trips if RX is batched into
power-save windows during `Update.write()`). The fix is correct for
OTA builds but pure overhead on USB-only builds where there's no
OTA path to protect. `WIFI_PS_MIN_MODEM` wakes the radio every
beacon (~100 ms), preserving latency for the 5-s polling loops
while dropping average current.

### CPU load instrumentation

`samsung_controller.ino` registers `esp_register_freertos_idle_hook_for_cpu()`
on both cores at boot, calibrates a 500-ms idle baseline before any
other tasks start, then samples the per-core load % every 5 s and
exposes it as `cpuLoad0` / `cpuLoad1` on `/api/system`. Surfaced
on the Device-info page so future regressions in this area are
visible.

## Consequences

- ~~The "CPU @ 80 MHz" choice **must not be reverted** for power-save
  reasons without revisiting this ADR.~~ — **Stale (2026-05-25).** The
  80 MHz cap *was* reverted, see Decision §1 above. The boot log now
  reads `[cpu] clock = 240 MHz (default)`. Treat this Consequence as
  superseded by §1's evidence (identical chip temp at 80 vs 240 MHz,
  measurably slower UI at 80).
- New main-loop code MUST NOT block. The `vTaskDelay(2)` at the
  bottom is the only sleep — any individual `loopX()` function that
  spins is a regression. Use the `cpuLoad1` reading on Device-info
  to spot this.
- BLE pairing of *new* sensors may take a few seconds longer than
  with the old 50 % duty scanner. Acceptable; it's a one-time event.
  If we add a "pair sensor" UI button, it can temporarily bump the
  duty cycle while the user is actively looking for sensors.
- On OTA-enabled builds, `setSleep(false)` still holds (because the
  OTA stream's `Update.write()` is genuinely sensitive). The flag
  default flipped from `0` to `1` in `src/core/features.h` when the
  Atom S3 Lite port re-enabled OTA — so on current hardware
  WiFi sleep is *off* and the gating in §4 documents the historical
  USB-only-build branch.
- The combined posture is what the **baseline-capture** mode (ADR-002)
  measures against. Future thermal-investigation work should re-run
  the bare-metal sketch in `tools/temp_baseline/` to confirm the
  baseline before changing anything in this stack.

## Status update (2026-05-29) — Atom S3 Lite migration

Hardware moved from M5 Atom Lite (ESP32-PICO-D4) to M5 Atom S3 Lite
(ESP32-S3FN8) — see ADR-001's status block. First on-device readings
post-migration:

- **Chip-temp at idle**: 53.7 → 54.7 °C drift over 7 min uptime, in
  a room at ~22 °C ambient. Reads ~30 °C above ambient (vs ~60 °C
  above ambient on the PICO-D4). The S3's on-die sensor looks much
  more plausible — see ADR-002 status update.
- **CPU clock**: 240 MHz default carried forward unchanged. No
  thermal reason to revisit on S3.
- **`vTaskDelay(2)` loop yield**: still in `loop()`. No reason to
  remove on S3; cheap and the IDLE-task power saving still applies.
- **BLE scan duty (2.5 %)**: still in place. Same reasoning — radio
  on-time savings are independent of MCU family.
- **WiFi modem-sleep**: default is now `setSleep(false)` on the
  S3 build because `HEATSYNC_OTA_ENABLED=1` is the default (the
  S3's 8 MB flash made the dual-OTA partition viable). The
  USB-only branch is exercised only when a developer explicitly
  flips the flag.

**Still to validate on S3**: thermal posture under sustained load
(MQTT publishes + carbon fetch + BLE scan + bus RX, all running for
≥1 h). The chip-temp idle delta vs ambient may not predict the
under-load behaviour.
