# Draft upstream issue — espressif/arduino-esp32

Working draft. Not filed yet. Sketches what we'd send to upstream as
ADR-008 phase 3b's "ask upstream" option.

---

## Title

`ESP32-S3-PICO-1-N8R8 (AtomS3R): heap_caps_calloc asserts in block_trim_free even with PR #350 cache config + SPIRAM_TRY_ALLOCATE_WIFI_LWIP=n`

## Body

### Summary

On the AtomS3R (ESP32-S3-PICO-1-N8R8, 8 MB OPI PSRAM) with Arduino-ESP32
3.3.9 + IDF v5.5.4, **any** `heap_caps_calloc` from app code asserts
inside the TLSF allocator on first call, regardless of which heap caps
the alloc requests:

```
assert failed: block_trim_free tlsf_control_functions.h:548 (block_is_free(block) && "block must be free")
```

This reproduces with a locally-rebuilt `esp32-arduino-libs` that
contains the full configuration set Espressif themselves shipped when
OPI worked (PR #350, before PR #374 reverted it), plus the
`SPIRAM_TRY_ALLOCATE_WIFI_LWIP=n` override that's currently on
lib-builder master.

So the question isn't *"is OPI PSRAM ever expected to work with WiFi
+ BT on this chip?"* (it has — see 3.3.8 + PR #350 history) — it's
*"what other defconfig knob does OPI PSRAM need that we don't know
about?"* Because the union of "every public fix for this scenario"
isn't enough.

### Environment

- **Board**: M5Stack AtomS3R — ESP32-S3-PICO-1-N8R8
  - `esp_efuse_get_pkg_ver() == 1` (LGA56-PICO confirmed)
  - 8 MB Octal PSRAM, 8 MB flash
- **arduino-cli**: 1.x
- **arduino-esp32 platform**: 3.3.9 (also tested 3.3.8 + 3.0.7)
- **IDF**: pinned to v5.5.4 tag for the lib rebuild
- **NimBLE-Arduino**: master HEAD `51d99b37` (pinned to dodge the 2.5.0
  task-notification race that's unrelated to this report — confirmed
  not the cause: assert reproduces with BLE disabled)
- **FQBN**: `esp32:esp32:m5stack_atoms3`
- **Board options**: `PartitionScheme=min_spiffs,PSRAM=opi`
- **OS**: macOS 14 (Darwin 25.2.0, arm64)

### Custom-built esp32s3-libs (defconfig.esp32s3 additions)

Built via `esp32-arduino-lib-builder` master HEAD, IDF v5.5.4 tag:

```
# Already on master before our patch:
CONFIG_SPIRAM_TRY_ALLOCATE_WIFI_LWIP=n

# Re-applied from PR #350 (reverted by PR #374 for SRAM reasons that
# don't apply to PSRAM users):
CONFIG_ESP32S3_INSTRUCTION_CACHE_32KB=y
CONFIG_ESP32S3_DATA_CACHE_64KB=y
CONFIG_ESP32S3_DATA_CACHE_LINE_64B=y
```

Verified post-build that the generated `qio_opi/include/sdkconfig.h`
contains:

```
#define CONFIG_SPIRAM_MODE_OCT 1
#define CONFIG_SPIRAM_SPEED_80M 1
#define CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL 4096
#define CONFIG_ESP32S3_INSTRUCTION_CACHE_32KB 1
#define CONFIG_ESP32S3_DATA_CACHE_64KB 1
#define CONFIG_ESP32S3_DATA_CACHE_LINE_64B 1
#define CONFIG_ESP32S3_DATA_CACHE_LINE_SIZE 64
# CONFIG_SPIRAM_TRY_ALLOCATE_WIFI_LWIP is not set
```

### What happens at boot

```
=== HeatSync starting ===
[fw] v0.9.1
[cpu] clock = 240 MHz (default)
[cpu] idle baseline: core0=5000, core1=5020 ticks/5s

assert failed: block_trim_free tlsf_control_functions.h:548 (block_is_free(block) && "block must be free")
```

The PSRAM init log line (`psram · init=ok found=yes size=8192KB`) is
printed earlier in the boot when the assert happens later in the boot
sequence — so PSRAM hardware bring-up itself succeeds. The fault is on
the *first* `heap_caps_calloc` call from app code.

### Decoded backtrace

```
0x40388855  search_suitable_block at heap/tlsf/tlsf_control_functions.h:359
0x4038824d  multi_heap_malloc_impl at heap/multi_heap.c:216
0x403883b0  multi_heap_malloc at heap/multi_heap_poisoning.c:254
0x403766a3  aligned_or_unaligned_alloc at heap/heap_caps_base.c:93
0x403766bd  heap_caps_malloc_base at heap/heap_caps_base.c:202
0x403767ff  heap_caps_calloc_base at heap/heap_caps_base.c:332
0x403769a0  heap_caps_calloc at heap/heap_caps.c:255
0x420651df  rmtInit at cores/esp32/esp32-hal-rmt.c:557
0x42049910  espShow at Adafruit_NeoPixel/esp.c:81
0x420497eb  Adafruit_NeoPixel::show()
0x420135b2  initStatusLed() at our app
0x42003547  setup() — first app-code malloc point
```

The allocation is `heap_caps_calloc(1, sizeof(struct rmt_obj_s),
MALLOC_CAP_DEFAULT)` — a ~150-byte ask with default caps, well below
the `SPIRAM_MALLOC_ALWAYSINTERNAL=4096` threshold, so it should be
serviced from internal SRAM. The assert nonetheless fires inside TLSF
walking a free-block list.

`block_trim_free` is called when malloc has selected a free block and
is splitting off the unused portion. The assertion says the block
selected as "free" is in fact marked allocated — i.e. the free-list
metadata is inconsistent with the in-use bitmap. Heap corruption that
predates this first user-space alloc.

### What this looks like to the user

Identical assert + backtrace regardless of which app-code site triggers
the first heap_caps_calloc. Reproduces:
- with WiFi active and BLE inactive
- with BLE active and WiFi inactive (caught in coex init path)
- with NimBLE-Arduino 2.5.0 *or* master HEAD
- with `HEATSYNC_HAS_DISPLAY` 0 (M5GFX not initialised — only NeoPixel
  is left as the first allocator and that's what crashes)

The common factor: any first `heap_caps_calloc` from app code or from
an IDF subsystem allocating during early setup.

### What we tried that did *not* fix it

| Change | Outcome |
|---|---|
| `PSRAM=enabled` (QSPI fallback) | Stable. `psramInit()` returns false. PSRAM unusable but device runs normally. |
| `PSRAM=opi` + cache `LINE_64B` only (without the 32KB/64KB capacity bumps) | Same assert, same site |
| `PSRAM=opi` + full PR #350 config (instruction 32KB, data 64KB, line 64B) | Same assert, same site |
| Add `SPIRAM_TRY_ALLOCATE_WIFI_LWIP=n` | Doesn't change the assert (allocation in question doesn't go through `wifi_calloc`) |
| Reduce `SPIRAM_MALLOC_RESERVE_INTERNAL` or bump `SPIRAM_MALLOC_ALWAYSINTERNAL` | Same assert (small alloc still trips it) |
| Minimal sketch (Serial + WiFi only, no NeoPixel/RMT/M5GFX) | **Boots cleanly. WiFi connects. PSRAM detects 8 MB, stable.** So OPI hardware itself + WiFi is fine in isolation. |

### Hypotheses

1. There's an additional OPI-specific kconfig setting (PMP? memory
   protection?) that's needed alongside the cache config and isn't
   currently in either the official `defconfig.esp32s3` post-revert or
   any documented spot.
2. There's a runtime initialisation ordering issue: PSRAM is added to
   the heap before its metadata writes are reliably visible to
   subsequent reads. The 8 MB region's first free-block header may be
   getting written through one cache geometry, read through another.
3. `CONFIG_SPIRAM_PRE_CONFIGURE_MEMORY_PROTECTION=1` (OPI-only default)
   may be configuring PMP regions that the application then trips
   when it tries to allocate at boundary addresses.

### Reproducer

Minimal repro that fails:

```cpp
// Compiles + flashes against esp32-arduino-libs built per above.
#include <Adafruit_NeoPixel.h>
#include <WiFi.h>

Adafruit_NeoPixel led(1, 35);  // any RMT-driven NeoPixel sketch

void setup() {
    Serial.begin(115200);
    delay(2000);
    Serial.println("boot");
    led.begin();
    led.show();   // → rmtInit → heap_caps_calloc → assert
}
void loop() {}
```

Empty test sketch (no NeoPixel) survives. The first `heap_caps_calloc`
from any subsystem is sufficient — it's not specific to NeoPixel/RMT.

### Asks

1. Is the AtomS3R / ESP32-S3-PICO-1-N8R8 OPI PSRAM officially supported
   with `qio_opi` + WiFi + BT in arduino-esp32 today? If yes, is there
   a working reference defconfig we should be using?
2. What changed between PR #350 and the current state that breaks this
   beyond the cache settings the revert took out?
3. Should this be moved to `esp-idf` since the assert is in IDF's TLSF
   layer? Happy to file there with the same reproducer.

Thanks for any pointers.

---

## Sender-side notes (not for the issue body)

What I'd want from upstream before re-investing:

- A confirmation that this is reproducible on their side. If they can't
  reproduce, the issue probably involves a chip-revision detail
  (M5Stack's N8R8 vs ESP32-S3R8 reference module) and we need to look at
  M5Stack instead of Espressif.
- A pointer to whichever defconfig setting is the missing piece. Even
  one-liner "you need X=y" lets us close phase 3b in an afternoon.

What I'd worry about:

- Triage backlog at espressif/arduino-esp32 is large (~hundreds of open
  issues). Response time historically days-to-weeks. Not a blocker for
  our day-job timeline.
- The team's stance on OPI PSRAM has been "ESP_SR is the official user;
  the rest of you are on your own" (paraphrased from PR #350 / #374
  discussion). They may not prioritise.

Action options:

- **File now**, leave the issue open, continue with phase 4 / 5 in the
  meantime. Best path.
- File the reproducer to `esp-idf` directly if `arduino-esp32` redirects.
  Sometimes faster.
- Cross-post to M5Stack's `M5AtomS3` or `M5Unified` issue trackers —
  they sell the hardware and may have insider knowledge or be willing
  to chase Espressif.
