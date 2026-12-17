# Draft GitHub issue — residual PSRAM corruption on OPI + PR #350 cache geometry under WiFi/HTTPS workload

> **Where to file:** `espressif/arduino-esp32` (the prebuilt libs ship the bug)
> with cross-reference to `espressif/esp-idf` (the underlying driver code).
> Reference [#12480](https://github.com/espressif/arduino-esp32/issues/12480)
> and [#13009](https://github.com/espressif/esp-idf/issues/13009) as
> prior art for the cache-geometry fix and the WDT-during-PSRAM issues.

---

## Title

> ESP32-S3 + Octal PSRAM + WiFi: residual heap corruption in
> PSRAM-resident blocks under sustained WiFi-attached workload, even
> with PR #350 cache geometry (LINE_64B + DATA_64KB + INSTRUCTION_32KB)
> and `CONFIG_SPIRAM_TRY_ALLOCATE_WIFI_LWIP=n`

## Update 2026-06-11 — narrowed to `WebServer::send_P` as trigger

A 4-step bisection inside HeatSync isolated the trigger:

| Build | `handleStyle` | `sendHtml` (shared HTML helper) | Result |
|---|---|---|---|
| bisect-2 (HeatSync stripped to WiFi+WebServer only, all `send_P` active) | `send_P(UI_BASE_CSS_GZ, ~9KB gzipped CSS)` | `send_P(<page>_HTML_GZ)` for every HTML page | **CRASH** ~30s |
| bisect-3 (same; both helpers stubbed to plain `send`) | `server.send(200, "text/css", "body{}")` | `server.send(...,"<html>stub</html>")` | **SURVIVED 6 min** ✓ |
| bisect-4 (same; only `handleStyle` restored, `sendHtml` still stubbed) | `send_P(UI_BASE_CSS_GZ, ...)` | plain `send` | **CRASH** ~28s ✓ |

A single `send_P` call serving ~9 KB of gzipped PROGMEM through the standard
`arduino-esp32` `WebServer::sendContent_P → write_P → Print::write →
NetworkClient::write → esp_vfs_select` chain, hammered by a curl loop at
~5 Hz, reliably trips PSRAM corruption within 30s. Replacing with plain
`send()` (same body size, same call rate, same workload otherwise) makes
it disappear.

The corruption manifests at whichever next code path touches the affected
memory — across runs we've seen the crash fire in:

- `multi_heap_free` poisoning detect (Mode A)
- `xTaskRemoveFromEventList` inside UART RX semaphore (Mode B)
- `esp_vfs_select` `LoadProhibited`
- `WebServer::send` chain `LoadStoreError`
- `WebServer::send` chain `IllegalInstruction` at a stripped PC
- `updateStatusLed → NeoPixel.show → rmtWrite` IWDT in spinlock_acquire

…all in the same boot session under the same trigger. That randomness of
the manifestation site, combined with the deterministic bit-flip mask
(bit 6 of bytes +2/+3 at PSRAM `0x3c1d3b9c`), is consistent with a
cache-coherency bug: `send_P`'s byte-by-byte `pgm_read_byte` of large
PROGMEM data causes flash-XIP cache-line fetches that, on eviction,
mis-write neighbouring PSRAM lines.

PR #350's `LINE_64B` fix covers PSRAM → cache reads correctly; this
crash is in the reverse path — **cache-line writeback to PSRAM during
flash-XIP reads of large PROGMEM**. That's not covered by the bit of
PR #350 we re-applied.

A minimal Arduino sketch reproducer (no HeatSync code, just WiFi +
WebServer + a single 9-KB `PROGMEM` constant served via `send_P`) is
under construction — 12+ standalone attempts in
`repros/atoms3r-opi-psram-coex` did not reproduce.

## Update 2026-06-11 (later) — workaround pinpointed via further bisection

A further round of bisection found a **single workaround** that
suppresses the crash entirely. Inserting two calls to
`heap_caps_get_info(MALLOC_CAP_SPIRAM)` — one before and one after the
`send_P` call inside `handleStyle()` — makes HeatSync survive
indefinitely under the same `/style.css` curl load that crashes it in
~30 s without them.

We tested several near-equivalent alternatives looking for the minimum
suppression; **only `heap_caps_get_info(MALLOC_CAP_SPIRAM)` suppresses**:

| Build | Inserted before + after `send_P` | Result |
|---|---|---|
| **bisect-4** | nothing (baseline) | **CRASH 30 s** |
| **bisect-6** | `heap_caps_get_info(&info, MALLOC_CAP_SPIRAM)` | **SURVIVES** 4+ min |
| bisect-7 | single PSRAM byte read | CRASH 5 s |
| bisect-8 | 128 PSRAM cache-line reads (bulk loop, same allocation) | CRASH 4 s |
| bisect-9 | bare `portENTER_CRITICAL` / `portEXIT_CRITICAL` (memory barrier only) | CRASH 4 s |
| bisect-10 | `Cache_WriteBack_All()` (canonical IDF cache-sync) | CRASH 3 s |
| bisect-11 | `heap_caps_get_info(MALLOC_CAP_INTERNAL)` (internal-SRAM heap walk) | **CRASH 4.5 s** ✓ |
| bisect-12 | `heap_caps_check_integrity(MALLOC_CAP_SPIRAM, false)` (PSRAM walk + poison check) | **CRASH 4.1 s** ✓ |

The pattern is striking:

- Memory barrier alone (bisect-9): doesn't help → it's not just CPU
  ordering between flash-XIP reads and PSRAM writes.
- Explicit cache writeback (bisect-10): doesn't help → it's not just
  "uncommitted dirty cache lines."
- Touching PSRAM at any volume (bisect-7, bisect-8): doesn't help →
  it's not just "warm the cache with PSRAM accesses."
- Walking the **internal-SRAM heap** instead of PSRAM (bisect-11):
  crashes in 4.5 s — same function, same machinery (spinlock + walk),
  just reading internal-SRAM block headers instead of PSRAM ones.
  Same outcome as no intervention.
- A *different* PSRAM-walking IDF API,
  `heap_caps_check_integrity(MALLOC_CAP_SPIRAM, false)` (bisect-12):
  crashes in 4.1 s. This is decisive — it takes the same heap spinlock
  and walks the same PSRAM blocks as `get_info`, but ALSO reads the
  poison-tail bytes and traverses the free-list chain in both
  directions. *More* PSRAM reads, and it still crashes. Suppression
  is **not** just "walk the PSRAM heap" — it's something specific to
  `heap_caps_get_info`'s exact access pattern.
- Only `heap_caps_get_info(MALLOC_CAP_SPIRAM)` works (bisect-6).
  The combinations ruled out — bare critical section, explicit cache
  writeback, bulk PSRAM reads, the internal-SRAM heap walk, the more
  thorough PSRAM integrity check — leave a very narrow set of things
  this API does that the others don't: the order of `block_size` →
  `block_next` reads as it iterates `total_blocks` (allocated + free)
  in the multi_heap implementation, on the specific addresses inside
  the PSRAM heap region. We're not in a position to investigate that
  layer further without ESP-IDF maintainer-level visibility.

The most likely candidate is the **specific addresses** the heap walk
reads. With only 9 allocated blocks + 1 free block at the time, it
touches roughly 10 specific PSRAM addresses near the heap start
(`0x3c1b0000` + small offsets). One of these reads (probably the
free-block list head or its `next_free` pointer at the start of the
giant free block) is presumably what synchronises the bug-relevant
PSRAM state.

For maintainers: this gives a tight pair of HeatSync builds whose
*only* runtime difference is two calls to a specific public IDF API,
with one reliably reproducing and the other reliably suppressing. The
diff between them is ~10 lines of C++ inside one route handler.

A workaround for HeatSync (apply `heap_caps_get_info` to all `send_P`
call sites) is shippable but doesn't address the underlying upstream
bug.

## TL;DR

Applying the full [PR #350](https://github.com/espressif/arduino-esp32/pull/350)
cache geometry — reverted by [PR #374](https://github.com/espressif/arduino-esp32/pull/374)
in May 2026 — to a custom lib-builder run gets us past
[#12480](https://github.com/espressif/arduino-esp32/issues/12480)'s
"every PSRAM access beyond 32 KB cache is corrupt" failure. The chip
boots, the app heap is healthy, and 8 MB of PSRAM is correctly
reported as free.

With `CONFIG_SPIRAM_TRY_ALLOCATE_WIFI_LWIP=n` (so WiFi and lwIP heap
allocations are forced into internal SRAM), the device still crashes
within ~5 minutes of normal WiFi-attached operation. Two distinct
assert sites, both consistent with **corruption being detected at a
later access** rather than at the writing site:

1. **`145 s` after boot** — `WebServer::send` calls `NetworkClient::write`,
   which calls `esp_vfs_select`, which calls `free()` on a buffer whose
   heap-poisoning *tail* at PSRAM address `0x3c1d3b9c` has been
   overwritten. The 4-byte little-endian tail magic is normally
   `0xbaad5678`; we read it back as `0xfaed5678`. XOR shows the change
   is **bit 6 set in bytes +2 and +3** (`0xad→0xed`, `0xba→0xfa`,
   `XOR=0x40 0x40 0x00 0x00`). Same bit, same direction, two adjacent
   bytes; bytes +0 and +1 untouched. Reproducible across reboots at
   the same address with the same XOR mask. Asserts at
   `multi_heap_poisoning.c:279`.
2. **`305-328 s` after boot** — `loopBus()` calls `HardwareSerial::read()`
   on UART2; the `uart_read_bytes()` path enters `xQueueSemaphoreTake`
   which trips `tasks.c:3894 (pxUnblockedTCB)` inside
   `xTaskRemoveFromEventList`. A TCB pointer that FreeRTOS expected
   to find in the semaphore's event list points at a non-task
   structure.

Note: nearby log lines (`weather · begin → api.open-meteo.com` for #1,
`wifi-roam · …` for #2) were initially misread as triggers; they're
just things that happened to print near the assert and live on
different code paths. Decoded backtraces in
[`psram-coex-backtraces.md`](psram-coex-backtraces.md) (will inline
into the final issue body before filing).

Both crashes are reproducible across reboots:

| Cycle | Time-to-assert | Assert |
|------:|---------------:|---|
| 1 | 304 s | `xTaskRemoveFromEventList tasks.c:3894 (pxUnblockedTCB)` |
| 2 | 326 s | `xTaskRemoveFromEventList tasks.c:3894 (pxUnblockedTCB)` |
| 3 | 145 s | `multi_heap_free multi_heap_poisoning.c:279 (head != NULL)` |
| 4 | 328 s | `xTaskRemoveFromEventList tasks.c:3894 (pxUnblockedTCB)` |
| 5 | 145 s | `multi_heap_free multi_heap_poisoning.c:279 (head != NULL)` |

The bimodality is real but the **assert sites are symptoms, not causes**.
The actual write that corrupted the PSRAM block at `0x3c1d3b9c` had to
happen earlier and on a different path. Internal SRAM stays healthy
throughout (`largestBlock` 90-118 KB, no fragmentation); only
PSRAM-resident memory is corrupted. That contradicts the assumption
that `CONFIG_SPIRAM_TRY_ALLOCATE_WIFI_LWIP=n` is enough to keep all
unsafe accesses out of PSRAM — at least one path is still reaching
the PSRAM heap.

Heap-poisoning *catches* the corruption cleanly (good
defence-in-depth) but doesn't tell us *who* wrote into the PSRAM
block. Throughout, app-level heap stays comfortable (free 108-127 KB,
minFree 76 KB, largest contig 90-118 KB; PSRAM free 8.37 MB).

The `0xbaad5678 → 0xfaed5678` pattern at a fixed offset on every
repeat is the most actionable signal: the same two bits flip in the
same byte positions every time, on what should be untouched
poisoning padding. That looks like a misaligned cache write-back to
an adjacent block, where the burst overruns the writer's intended
region into the neighbouring (poisoned) tail.

## Environment

| Field | Value |
|---|---|
| Board | M5Stack AtomS3R (ESP32-S3-PICO-1-N8R8, 8 MB Octal PSRAM) |
| Chip rev | 2 |
| `pkg_ver` | 1 (LGA56-PICO) |
| Arduino-ESP32 core | 3.3.9 |
| ESP-IDF | v5.5.4 (lib-builder tag matching 3.3.9 release) |
| Flash | 8 MB, `huge_app` partition scheme, OTA disabled for this test |
| PSRAM mode | `qio_opi` (rebuilt — see *Build configuration* below) |
| Toolchain | `xtensa-esp-elf-14.2.0_20260121` |

## Build configuration

Custom `esp32-arduino-lib-builder` build with the following added to
`configs/defconfig.esp32s3`:

```ini
# Re-apply the full PR #350 cache geometry that was reverted by PR #374.
# Required for Octal PSRAM DDR mode (64-byte burst). Without this, all
# three settings present, #12480's "data evicted from cache, re-read
# corrupt beyond 32 KB" reproduces 100%.
CONFIG_ESP32S3_DATA_CACHE_LINE_64B=y
CONFIG_ESP32S3_DATA_CACHE_64KB=y
CONFIG_ESP32S3_INSTRUCTION_CACHE_32KB=y
```

`CONFIG_SPIRAM_TRY_ALLOCATE_WIFI_LWIP=n` is on lib-builder master
since [#366](https://github.com/espressif/esp32-arduino-lib-builder/pull/366)
(commit `43a8f6d`, 2026-06-02 — landed alongside Matter memory
settings, not as a standalone change). That keeps
WiFi/lwIP buffers in internal SRAM and was a hard precondition for
"#12480 alone" not corrupting on first BLE init.

App-level: WiFi STA on, mDNS, native `WebServer` from
`arduino-esp32`, lwIP + mbedTLS via stock IDF. NimBLE is disabled in
this config to isolate from
[NimBLE 2.5.0 + WebServer task notification race](https://github.com/h2zero/esp-nimble-cpp/commit/c2fd9c76)
which we already root-caused separately.

## Reproducer

The workload that hits this on our device, in HeatSync (full app):

- WiFi STA + mDNS up.
- `arduino-esp32` `WebServer` listening on :80 with ~80-100 routes,
  receiving inbound HTTP requests at ~1-5 Hz from a polling client
  (Home Assistant on the same LAN, plus a curl loop fetching
  `/style.css`, `/api/system`, `/api/state`).
- `HardwareSerial` UART2 (RS-485) reading bytes from a connected
  Samsung NASA bus at ~30 packets/sec (steady inbound).
- App-level background timers fire occasional outbound
  `WiFiClientSecure` HTTPS calls (weather/carbon).
- `CONFIG_SPIRAM_TRY_ALLOCATE_WIFI_LWIP=n` (so no app or IDF code
  *intends* to put WiFi/lwIP buffers in PSRAM).

5 cold-boot cycles → 5 crashes within 145-328 s:

| Cycle | Time-to-assert | Assert site |
|------:|---------------:|---|
| 1 | 304 s | `xTaskRemoveFromEventList` (Mode B) |
| 2 | 326 s | `xTaskRemoveFromEventList` (Mode B) |
| 3 | 145 s | `multi_heap_free` poisoning (Mode A) |
| 4 | 328 s | `xTaskRemoveFromEventList` (Mode B) |
| 5 | 145 s | `multi_heap_free` poisoning (Mode A) |

(Standalone MWE without HeatSync to be extracted — currently the
`repros/atoms3r-opi-psram-coex/` sketch in our tree shows it boots
and runs benchmarks cleanly under the same lib config, so the
reproducer needs the *sustained* workload above, not just any
WiFi-attached PSRAM access. Will produce a self-contained sketch
before filing.)

## Backtraces

### Mode A — heap-poisoning detect inside `WebServer::send`

Assert fires inside the WebServer task's outbound write path —
`free()` runs on a buffer whose poison tail has been mutated.

```
multi_heap_free                heap/multi_heap_poisoning.c:279   ← assert
heap_caps_free                 heap/heap_caps_base.c:86
free                           newlib/src/heap.c:34
esp_vfs_select                 vfs/vfs.c:1676
NetworkClient::write           libraries/Network/src/NetworkClient.cpp:418
WebServer::_currentClientWrite libraries/WebServer/src/WebServer.h:255
WebServer::send                libraries/WebServer/src/WebServer.cpp:686
WebServer::_handleRequest      libraries/WebServer/src/WebServer.cpp:933
WebServer::handleClient        libraries/WebServer/src/WebServer.cpp:458
loop → loopWebServer           (app)
```

Console:
```
[145.07s] CORRUPT HEAP: Bad tail at 0x3c1d3b9c. Expected 0xbaad5678 got 0xfaed5678
[145.07s] assert failed: multi_heap_free multi_heap_poisoning.c:279 (head != NULL)
```

### Mode B — `xTaskRemoveFromEventList` during UART2 read

Assert fires inside `loopBus()`'s `HardwareSerial::read()` call,
specifically inside `xQueueSemaphoreTake()` on the UART driver's RX
semaphore. FreeRTOS detects an invalid TCB pointer in the event list.

```
xTaskRemoveFromEventList   freertos/tasks.c:3929   ← assert
xQueueSemaphoreTake        freertos/queue.c:1763
uart_read_bytes            esp_driver_uart/src/uart.c:1674
uartReadBytes              esp32-hal-uart.c:1393
HardwareSerial::read       HardwareSerial.cpp:548
loopBus                    (app)
```

Console:
```
[325.16s] assert failed: xTaskRemoveFromEventList tasks.c:3894 (pxUnblockedTCB)
```

Full decoded backtraces with offsets in
[`psram-coex-backtraces.md`](psram-coex-backtraces.md).

## What we tried

| Hypothesis | Test | Result |
|---|---|---|
| Stock `qio_opi` libs would work (LINE_SIZE=32) | Build & boot | Hit #12480 at first heap_caps_calloc — confirmed precursor |
| `CONFIG_ESP32S3_DATA_CACHE_LINE_64B=y` alone (no cache-size bumps) | Custom lib build, install | Survives boot but inbound HTTP request → `multi_heap_internal_lock` spinlock IWDT in `esp_vfs_select → heap_caps_calloc` |
| Full PR #350 (`LINE_64B` + `DATA_64KB` + `INSTRUCTION_32KB`) | Custom lib build, install | **This report's state.** Boots, runs, crashes after 145 s / 305 s. |
| `delay(2000)` before second-UART `HardwareSerial::begin` | App-level workaround | Sometimes survives boot, sometimes not. Doesn't address steady-state corruption. |
| `SPIRAM_TRY_ALLOCATE_WIFI_LWIP=y` | Custom lib build | Crashes in BLE coex init — same `block_locate_free` corruption as the user noted on 2026-06-05. |

## Why this looks like the cache-line story isn't fully resolved

- The poison-tail XOR mask (`0x40 0x40 0x00 0x00` — bit 6 set in
  bytes +2 and +3, bytes +0 and +1 untouched) repeats deterministically
  across reboots at the same PSRAM offset. Cache-coherency bugs
  typically produce *consistent* corruption like this; ECC bit flips
  would be random.
- App allocations going through `heap_caps_malloc(MALLOC_CAP_SPIRAM)`
  for our own data (megabyte-scale buffers) are clean — verified by
  a 4 MB write/readback integrity check at boot.
- The asserts fire on completely different code paths
  (`WebServer::send`-then-`free` for Mode A; `loopBus →
  HardwareSerial::read → xQueueSemaphoreTake` for Mode B). Different
  cores, different subsystems, same underlying memory state.
  Whatever is corrupting the PSRAM heap is doing so from a third
  path that isn't on either of these stacks.
- `SPIRAM_TRY_ALLOCATE_WIFI_LWIP=n` is supposed to keep WiFi and
  lwIP buffers out of PSRAM. But the corrupted block is clearly
  *resident* in PSRAM, so something allocated it there — either an
  app-level `MALLOC_CAP_SPIRAM` (we've audited ours; none in the
  size class that fits this block) or an IDF path that bypasses
  `SPIRAM_TRY_*`.

We'd find an early-detection path very useful: a way to enable
heap-poisoning-on-write (not just on-free) for the PSRAM region
specifically, so the assert fires at the writing site instead of
the next access. If the maintainers know whether that's possible
under current heap_caps tooling, that'd unblock pinning down the
writer.

## What we'd like upstream

1. **Acknowledgement of where the issue belongs.** If the
   reproducer is reasonable, ideally a `bug` label and a route to
   whichever component owns the residual PSRAM allocation that
   gets corrupted. We can extend the reproducer or add
   heap-walking instrumentation if that'd help isolate further.
2. **Revisit PR #374**, ideally landing a runtime-gated re-apply
   of PR #350's cache geometry that only fires when OPI PSRAM is
   detected at boot. The reason PR #374 reverted (~50 KB SRAM hit
   on no-PSRAM Matter users) doesn't apply to OPI users, who are
   already paying it for correctness.

## Related

- [#12480 — PSRAM cache trashed on ESP32 M5 Stick S3](https://github.com/espressif/arduino-esp32/issues/12480) — the precursor; cache-line=32 bug that PR #350 fixed and PR #374 reverted.
- [#13009 — PSRAM access runs into wdt timeout (IDFGH-11929)](https://github.com/espressif/esp-idf/issues/13009) — adjacent failure mode; spinlock timeout under PSRAM contention.
- [#9120 — spinlock_release assert with SPI RAM (IDFGH-7560)](https://github.com/espressif/esp-idf/issues/9120) — related crash signature, ESP-IDF 4.4 era.
- [PR #350](https://github.com/espressif/arduino-esp32/pull/350) — the cache geometry fix.
- [PR #374](https://github.com/espressif/arduino-esp32/pull/374) — the revert.

## Attachments

- `psram-cycle-summary.txt` — 5-cycle test summary (this report's source data)
- `psram-cycle-1.log` … `psram-cycle-5.log` — full serial captures
- `samsung_controller.ino.elf` — built artefact for addr2line
- `defconfig.esp32s3.patch` — the cache-geometry overrides we applied
- (Optional) standalone MWE reproducer once we extract it from
  HeatSync — willing to do this if the maintainers want it.
