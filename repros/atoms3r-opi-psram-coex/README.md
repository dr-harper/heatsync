# MWE — ESP32-S3 OPI PSRAM + WiFi/BLE coex crashes on AtomS3R

**Superseded (2026-11-08): the "unviable" conclusion below is wrong.**
This MWE correctly reproduces Mode A and Mode B as described, but the
production crash it was built to explain (Crash A) turned out NOT to
be caused by the `SPIRAM_TRY_ALLOCATE_WIFI_LWIP` interaction either
mode exercises — the real cause was the status LED's NeoPixel driver
corrupting the PSRAM cache, fixed 2026-06-13 (and refined further
2026-06-14/16), unrelated to anything upstream. See
[ADR-008's "2026-06-16, fourth pass" status block](../../docs/architecture/ADR-008-atoms3r-migration.md#status-update-2026-06-16-fourth-pass--phase-3b-actually-resolved-this-adr-just-never-caught-up)
for the actual resolution. Kept as-is below rather than rewritten —
the Mode A/B bisect was real, correct work, it just answered a
question that wasn't the actual bug. Don't use the "what we'd want
from upstream" section as a live ask; nothing here is still waiting
on Espressif.

A self-contained reproducer for the failure mode that blocks PSRAM use
on the M5Stack AtomS3R (ESP32-S3-PICO-1-N8R8, 8 MB OPI PSRAM) under
Arduino-ESP32 3.3.9. Built against ESP-IDF v5.5.4 via the bundled
`arduino-esp32-libs` from the same release.

## Why this matters

OPI PSRAM is the line-item difference between the AtomS3R and the
cheaper AtomS3 Lite, and the reason most products that pick the S3R do
so. With WiFi+BLE both running — by far the most common arrangement
for a smart-home gateway — the chip's PSRAM is *not actually usable*
on Arduino-ESP32 3.3.x: every safe-looking configuration either
corrupts the heap during BT-coex init or strands lwIP in internal SRAM
and tanks WiFi throughput. Net: 8 MB of installed silicon that the
mainstream Arduino path cannot reach.

See the parent project's
[ADR-008 phase 3b status block](../../docs/architecture/ADR-008-atoms3r-migration.md#status-update-2026-06-05--psram-reverted-real-fix-was-elsewhere)
for the detailed bisect that led to declaring this unviable.

## Environment

| Component | Version |
|---|---|
| Chip | ESP32-S3-PICO-1-N8R8 (M5Stack AtomS3R) |
| Flash | 8 MB QIO @ 80 MHz |
| PSRAM | 8 MB OPI (HSPI mode, on-package) |
| Arduino-ESP32 | 3.3.9 (`tagName=3.3.9`, published 2026-06-04) |
| ESP-IDF (bundled via `arduino-esp32-libs`) | v5.5.4 |
| NimBLE-Arduino | master HEAD `51d99b37` (the 2.5.0 release also reproduces this) |
| Host build | macOS 26.2, arduino-cli 1.x, esp-x32 toolchain `esp-14.2.0_20260121` |
| Board FQBN | `esp32:esp32:m5stack_atoms3` |

## Failure modes

The bug splits into two configurations, BOTH of which prevent PSRAM
from being usable in practice.

### Mode A — `CONFIG_SPIRAM_TRY_ALLOCATE_WIFI_LWIP=y`

This is the IDF default and the "intended" config: WiFi + lwIP buffers
*try* PSRAM first, fall back to internal SRAM. With BLE present, this
**asserts inside the TLSF allocator on the first BT-coex init call**.

Observed assertion:

```
assert failed: tlsf_check_block ... in components/heap/multi_heap.c
Backtrace: ... heap_caps_malloc_base → spi_bus_main_set_lock →
           coex_init → bt_controller_init → NimBLEDevice::init
```

The crash chain is `bt_controller_init` → `coex_init` → PSRAM
allocation → TLSF corruption. The chip resets immediately; coredump
captures the assertion on the controller-init stack.

Reproducible **every boot**, within seconds of `NimBLEDevice::init()`.

### Mode B — `CONFIG_SPIRAM_TRY_ALLOCATE_WIFI_LWIP=n`

This is the upstream `arduino-esp32-libs` ship config since June 2026
(commit `43a8f6df` in `espressif/esp32-arduino-lib-builder`,
`configs/defconfig.esp32s3`).

With this flag flipped, BLE init no longer corrupts the heap — but
WiFi and lwIP are confined to internal SRAM. The result is functional
but operationally crippled: HTTPS handshakes and high-throughput TCP
both observably slower than the same hardware running with PSRAM
disabled entirely (because IDF still pays the cache-config tax for
PSRAM presence without gaining the throughput benefit).

The practical result: the AtomS3R running this config is **slower
than the same board with PSRAM disabled at build time**. Hardware that
was bought for the PSRAM is performing worse with it enabled.

## Reproducing

### Mode A reproducer

```sh
arduino-cli compile \
  -b esp32:esp32:m5stack_atoms3 \
  --build-property "build.partitions=default_8MB" \
  --build-property "compiler.cpp.extra_flags=-DCONFIG_SPIRAM_TRY_ALLOCATE_WIFI_LWIP=1" \
  --build-property "build.psram_type=opi" \
  atoms3r-opi-psram-coex.ino
```

(For a clean repro of Mode A you also need a custom-built
`arduino-esp32-libs` with `SPIRAM_TRY=y` in the defconfig — the
shipped 3.3.9 libs have it set to `n`. See
`../../scripts/build-custom-libs.sh` in the parent project for the
lib-builder invocation we used.)

Boot the binary on an AtomS3R with WiFi credentials set in `atoms3r-opi-psram-coex.ino`.
Within 2–5 seconds of `[ble] NimBLEDevice::init...` appearing on the
USB-CDC serial console, expect the TLSF assertion + reset.

### Mode B reproducer

```sh
arduino-cli compile \
  -b esp32:esp32:m5stack_atoms3 \
  --build-property "build.partitions=default_8MB" \
  --build-property "build.psram_type=opi" \
  atoms3r-opi-psram-coex.ino
```

(No extra flags — uses the stock 3.3.9 `arduino-esp32-libs` which
already has `SPIRAM_TRY=n`.)

Boot. The serial loop will report `alive  heap_free=X  spiram_free=Y`
every second. The PSRAM is initialised (`spiram_free` is non-zero) but
WiFi performance is degraded vs. the same board with PSRAM disabled —
side-by-side benchmark in `bench/` if you want to verify.

## What we'd want from upstream

The desirable end-state is **`SPIRAM_TRY=y` working safely with WiFi +
BT coex enabled** on ESP32-S3 OPI PSRAM. The two relevant closed
issues describe parts of the picture but neither resolution covers
this combination on current Arduino-ESP32 3.3.x:

- [espressif/arduino-esp32#12480](https://github.com/espressif/arduino-esp32/issues/12480) (CLOSED) — earlier OPI PSRAM cache geometry work
- [espressif/esp-idf#13906](https://github.com/espressif/esp-idf/issues/13906) (CLOSED) — broader WiFi+PSRAM allocation discussion

If those were sufficient, this MWE wouldn't crash. We'd like to either
(a) reopen one of those with this repro attached, or (b) file a fresh
issue specifically targeting "Arduino-ESP32 3.3.9 + AtomS3R + WiFi +
BLE = unviable PSRAM" so it's not lost as a duplicate of the closed
items.

## Files in this folder

- `README.md` — this file
- `atoms3r-opi-psram-coex.ino` — minimal sketch
- `partitions.csv` — same layout as the parent project, included so
  the binary can boot OTA-style (you can substitute `default_8MB`
  if not testing OTA)
- `expected_serial.txt` — what a clean boot looks like (target state)
- `actual_mode_a_serial.txt` — captured crash log from mode A
- `actual_mode_b_serial.txt` — operational log from mode B showing
  WiFi throughput numbers vs PSRAM-disabled baseline
- `sdkconfig_overrides.md` — the specific sdkconfig knobs that select
  each mode

## Maintainer notes (for HeatSync upstream-psram-watch)

This MWE is the artefact to attach to any new issue filed against
`espressif/arduino-esp32` or `espressif/esp-idf` while the parent
project's
[upstream-psram-watch](../../docs/architecture/upstream-psram-watch.md)
runs weekly. If/when a fix lands upstream (any of the six watched
signals moves), the unblocked path is:

1. Re-run mode A reproducer on the new libs — does the assertion
   still fire?
2. Re-run mode B reproducer — does WiFi throughput recover?
3. If both pass, re-enable `HEATSYNC_BLE_ENABLED=1` + `PSRAM=opi` on
   the parent device's build and re-run ADR-008 phase 3b's hour-long
   soak.

The state file for this MWE's expected behaviour is intentionally
inline — update `expected_serial.txt` if upstream changes what the
target output should look like.
