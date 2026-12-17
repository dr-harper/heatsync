# sdkconfig overrides — selecting Mode A vs Mode B

The two failure modes documented in [README.md](README.md) are
selected by a single sdkconfig knob in `esp32-arduino-libs`
(the prebuilt IDF artefact bundled with Arduino-ESP32).

This file documents which knobs matter, what the current upstream
defaults are, and what needs to change to reproduce each mode.

## The knob that splits the bug

```
CONFIG_SPIRAM_TRY_ALLOCATE_WIFI_LWIP
```

| Value | What it does | Outcome on AtomS3R |
|---|---|---|
| `y` | WiFi + lwIP buffers prefer SPIRAM, fall back to internal | **Mode A** — TLSF heap-corruption assert during `coex_init` inside `esp_bt_controller_init`. Crash within seconds of `NimBLEDevice::init()` |
| `n` | WiFi + lwIP buffers stay in internal SRAM | **Mode B** — boots cleanly, BLE runs, but WiFi/lwIP throughput is observably degraded vs. PSRAM-disabled builds |

## Current upstream state

As of 2026-06-05 (the date this MWE was created):

- **`espressif/esp32-arduino-lib-builder`** ships
  `configs/defconfig.esp32s3` with `CONFIG_SPIRAM_TRY_ALLOCATE_WIFI_LWIP=n`
  (commit `43a8f6df` on 2026-06-02 — the explicit `=n` override).
- **`espressif/arduino-esp32` 3.3.9** bundles
  `esp32-arduino-libs` built from that defconfig, so a stock 3.3.9
  build reproduces **Mode B** out of the box.
- To reproduce **Mode A**, the `esp32-arduino-libs` artefacts have
  to be rebuilt with `=y` (or the override removed). HeatSync's
  `scripts/build-custom-libs.sh` does this — adapt or read it for
  the lib-builder invocation.

## Other knobs that interact

These have been tried as workarounds. None of them resolve Mode A
on their own:

```
CONFIG_ESP32S3_DATA_CACHE_LINE_64B=y       # required for OPI PSRAM
CONFIG_ESP32S3_DATA_CACHE_64KB=y           # required for OPI PSRAM
CONFIG_ESP32S3_INSTRUCTION_CACHE_32KB=y    # paired with the above
CONFIG_SPIRAM_MODE_OCT=y                   # OPI PSRAM, vs QSPI
CONFIG_SPIRAM_SPEED_80M=y                  # default 80 MHz
CONFIG_SPIRAM_USE_MALLOC=y                 # default
CONFIG_SPIRAM_MEMTEST=n                    # default, no impact
```

The cache geometry knobs are necessary just to BOOT with OPI PSRAM
correctly — without them the chip resets in early IDF startup before
even reaching `app_main`. They were the "fix" attempted in the
2026-06-04 third-pass of ADR-008 phase 3b (custom-built libs work,
device boots, PSRAM heap reports correctly). But they don't address
the coex allocation path, so Mode A still fires under `SPIRAM_TRY=y`.

## Rebuilding `esp32-arduino-libs` with `SPIRAM_TRY=y`

For anyone wanting to reproduce Mode A from scratch:

```sh
# Inside espressif/esp32-arduino-lib-builder, on a tag matching
# arduino-esp32 3.3.9 (commit hash from arduino-esp32's idf_libs_version)
git clone https://github.com/espressif/esp32-arduino-lib-builder
cd esp32-arduino-lib-builder
git checkout <hash matching arduino-esp32 3.3.9>

# Modify configs/defconfig.esp32s3:
#   CONFIG_SPIRAM_TRY_ALLOCATE_WIFI_LWIP=y
# (Currently has =n on commit 43a8f6df; remove the explicit override.)

# Build the S3 variant only:
./build.sh -t esp32s3
```

The output `out/tools/esp32-arduino-libs/esp32s3` then replaces
`~/.arduino15/packages/esp32/tools/esp32-arduino-libs/3.3.9/esp32s3`
in your arduino-cli install. Re-compile the MWE — Mode A reproduces
on first BLE init.

## Why we think this is fixable upstream

The split is artificial. `=y` is the desired state (WiFi/lwIP buffers
in PSRAM = throughput win on hardware bought for that throughput); the
fact that the same flag also tries to put coex/BT structures in PSRAM,
and that those allocations corrupt the heap, is the bug. Separating
"WiFi+lwIP buffers go to PSRAM" from "BT/coex structures go to PSRAM"
in the SOC layer would let `=y` be safe for WiFi+BLE devices, which
is the dominant Arduino-ESP32 deployment pattern.

That separation is what we'd ideally see fixed — not just a doc note
that `=y` is unsafe.
