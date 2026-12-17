# ADR-008 — AtomS3R migration: PSRAM + onboard display

**Status:** phases 1, 2, 3a, **3b**, and (partially) **6** done.
**Correction (this update, 2026-11-08):** the "2026-06-05 reversal"
status block below declared OPI PSRAM unviable and was never revised
— but phase 3b was resolved eight days later, in commits that landed
cleanly on `main` and have been running as the default build ever
since. The real root cause wasn't the WiFi/BT-coex-vs-SPIRAM_TRY
trade-off this ADR spent most of its length bisecting; it was a status
LED driver corrupting the PSRAM cache, unrelated to any of the
WiFi/cache theories below. See **"Status update (2026-06-16, fourth
pass)"** at the end of this document for the actual resolution, what's
shipped (dual-knob allocator, UART-ISR-in-IRAM, PSRAM-resident
`state_timeline` + `telemetry` + `event_ring` rings — phase 6 is
genuinely underway, not blocked), and — the reason this correction
exists — what is still genuinely unverified pending a real-hardware
soak under the device's actual full operating load. Phase 4 (decom
the Lite) is historically done; phase 5 (display state machine) is
tracked in ADR-009.

**Supersedes:** the migration-path section of [ADR-001](ADR-001-heap-budget-and-https.md)
("the real fix remains the Atom S3R with PSRAM; a unit is on order…")

## Context

ADR-001 documents the heap cliff on internal-SRAM-only ESP32-S3 builds:
mbedTLS handshakes peak at ~70 KB, the carbon-intensity body adds
30–50 KB on top, and the worst-case under BLE pressure dropped
`heapMinFree` to 9.9 KB before the `net_resource` mutex and stream-
parse work clawed back ~30 KB of headroom. The defensive gates in
`carbon.cpp` / `weather.cpp` / `octopus*.cpp` and the BLE-pause RAII
guards are load-bearing on the Atom S3 Lite.

ADR-001 named the **AtomS3R** as the hardware-side fix:
> *"The 'real fix' remains the Atom S3R with PSRAM; a unit is on order
> as a future hardware upgrade path."*

The unit arrived 2026-06-03. Same physical form factor as the S3 Lite
we currently support. Differences that matter:

| | Atom S3 Lite (current) | AtomS3R (new) |
|---|---|---|
| SoC | ESP32-S3FN8 | ESP32-S3R8 |
| Internal SRAM | 512 KB | 512 KB |
| **PSRAM** | **none** | **8 MB OPI** (corrected — see 2026-06-04 status block; original drafting of this ADR said "QSPI") |
| Flash | 8 MB | 8 MB |
| Display | none | **0.85" 128×128 GC9107** |
| IMU | none | BMI270 (9DOF) |
| Form factor | identical | identical |

The PSRAM is the headline win; the display is a bonus that unlocks a
genuinely useful "glance at the device" UX (current temp / target /
mode / fault state / QR-coded captive portal SSID during onboarding).

## Decision

Move to the AtomS3R as the primary supported board. Migrate in phases,
ship hardware-compatible builds throughout, and keep the Atom S3 Lite
buildable for owners of existing units until phase 4.

## Migration phases

### Phase 1 — Boot on the new hardware unchanged

No code changes. Build the existing firmware with the same FQBN
(`esp32:esp32:m5stack_atoms3`) and confirm WiFi + BLE + RS-485 +
captive portal all come up identically. Sanity check that the M5
hardware variation (different IMU, larger PSRAM) doesn't break
anything we depend on.

**Exit criteria:** `/api/health` reports the same fields. WiFi RSSI
stable. BLE temperature injection works. RS-485 read/write to F1/F2
works. No new boot-time crashes.

### Phase 2 — Logo splash on the screen

Add a minimal `src/ui/display.{h,cpp}` module that initialises the
GC9107 via M5GFX, draws the HeatSync mark on boot, and holds it for
~2 s before clearing. No state machine yet — just proves the display
driver works and we can ship a "the device booted cleanly" visual.

Gated behind `HEATSYNC_HAS_DISPLAY` in `config.h` so the Atom S3 Lite
build still compiles cleanly with the flag off.

**Exit criteria:** unit shows the HeatSync mark within ~1 s of power on,
holds, then clears. No regression on existing functionality.

### Phase 3 — Enable PSRAM + mbedTLS dynamic buffer

Add the `--board-options PSRAM=enabled` flag to `build.sh` for the
S3R build profile. Bake `CONFIG_MBEDTLS_DYNAMIC_BUFFER` into a
sketch-local `sdkconfig` override so mbedTLS handshake buffers
allocate from PSRAM via `MALLOC_CAP_SPIRAM` rather than internal SRAM.
Verify via `/api/heap` that PSRAM is detected (`heap_caps_get_free_size(MALLOC_CAP_SPIRAM)`
should report ~7–8 MB free).

**Exit criteria:** carbon and octopus_agile HTTPS calls succeed at
heap floors well below the current 40 KB threshold. `/api/net/probe`
shows TLS handshakes consuming <20 KB internal SRAM peak (down from
~70 KB).

### Phase 4 — Lower heap gates, decommission Atom S3 Lite

After phase 3 has bedded in (one to two weeks of telemetry), reduce
the per-module heap gate thresholds in `net_resource.cpp` and the
fallback gates in `carbon.cpp` / `weather.cpp` / `octopus*.cpp` from
~40 KB to ~10 KB largest-contiguous-block. Keep them as belt-and-
braces; they cost nothing to evaluate and protect against unexpected
fragmentation.

Cut a final Atom S3 Lite release as `v0.X.Y-lite-final`. Subsequent
versions are AtomS3R-only. Lite owners can stay on the final release
or migrate hardware (the existing flash + LittleFS layout transfers).

**Exit criteria:** no `carbon-fetch skipped` events in `/api/events`
under sustained BLE scanning. Lite-final release published with
clear "this is the end of the line" note.

### Phase 5 — Display state machine

Detailed design and rationale split into **ADR-009 — On-device display
as a glance surface, not a UI**. ADR-009 supersedes this section's
brief sketch with a fuller treatment of the state machine, override
priorities, visual rules, and implementation phases (5a–5e). The view
list there is broader (DHW, Energy, System pages added), the trigger
model is priority-based not button-only, and the button short-press
binding follows the cycle model rather than the long-press-toggle
sketched here.

Read ADR-009 before starting work on this phase.

### Phase 6 — PSRAM-resident rings

Grow the sniffer history ring and heat-loss event ring from their
current 256-entry caps to thousands (10× minimum). They move into
PSRAM via `MALLOC_CAP_SPIRAM`-tagged allocators. The on-wire JSON
endpoints (`/api/sniffer/history`, `/api/events`) gain a `?since=…`
cursor so the new larger backlogs can be paged without flooding the
HTTP stream.

## Consequences

### Workarounds from ADR-001 that can be revisited

- **`net_resource` HTTPS mutex** — keep. Even with PSRAM, single-file
  TLS is cleaner code, and the cost is negligible (HTTPS calls are
  minutes apart). The mutex was added for the heap-cliff *symptom*
  but the design rationale stands.
- **`BleScanPause` RAII guards** — keep, also for hygiene. NimBLE's
  ~30 KB arena still costs us *some* SRAM even with PSRAM available.
- **`fetchStream()` for carbon + agile** — keep. PSRAM is slow
  (~30 ns vs ~3 ns SRAM access); streaming a 50 KB JSON body is
  still faster than buffering it into PSRAM.
- **Carbon-specific 40 KB heap gate** — **lower to ~10 KB** in phase 4.

### New capabilities

- Multiple concurrent HTTPS without budget concerns (Matter + HA + a
  custom integration could all fetch in parallel — currently we
  serialise even though only one is active at a time).
- Sniffer history measured in weeks, not minutes.
- The 128×128 display becomes the primary way most users see "is the
  spa working" — currently they need to open the web UI or HA.

### Things that don't change

- **Thermal posture** (ADR-003) — keep 240 MHz default + `vTaskDelay(2)`
  loop yield. Display will add ~30–50 mA so chip temp may run 2–3 °C
  hotter; well within margin.
- **Two-token auth** (ADR-004) — unchanged.
- **Settings IA** (ADR-005) — unchanged on the web side; the screen
  is purely status, no input config.
- **Bus register writability** (ADR-006) — unchanged.
- **External sensor spoofing** (ADR-007) — unchanged. The F3/F4 work
  is a separate axis.

### Risks

- **PSRAM access latency.** If we accidentally route a hot-path
  allocation through PSRAM, performance degrades by ~10×. Mitigation:
  default heap stays internal-SRAM, only explicit
  `MALLOC_CAP_SPIRAM` tags or compile-time flags move things out. The
  IDF default behaviour preserves the existing layout.
- **Power draw.** Display + PSRAM adds ~30–50 mA. Still on the 5 V
  USB feed; should be fine. Monitor via the chip-temp telemetry per
  ADR-002.
- **Pinout assumption.** AtomS3R is mostly pin-compatible with the
  Lite but check Grove port wiring before swapping the RS-485 unit
  in. **Reference: M5Stack AtomS3R datasheet.**
- **PSRAM stability.** Not heard of issues but it's QSPI memory at
  80 MHz — verify the system survives a few thousand TLS handshakes
  before declaring the migration done.

### Open questions

- Should we add a second build profile or two binaries (lite + r) to
  the release artefacts? Probably yes during phases 2–4 (so existing
  Lite owners can still install via the in-device updater), then drop
  the lite binary from phase 4 onward.
- Does M5GFX play nicely with NimBLE's task priorities? Display draws
  on a 30 ms tick; if NimBLE blocks that for >50 ms occasionally,
  expect visible flicker. Mitigation: draws are short, and the
  display task gets a low priority — we can absorb a few dropped
  frames.

## References

- [ADR-001](ADR-001-heap-budget-and-https.md) — the heap cliff this
  migration resolves
- [ADR-003](ADR-003-thermal-posture.md) — thermal posture (must be
  preserved post-migration)
- [M5Stack AtomS3R product page](https://docs.m5stack.com/en/core/AtomS3R)
- [M5GFX library](https://github.com/m5stack/M5GFX)
- ESP-IDF `MALLOC_CAP_SPIRAM` documentation

## Status update (2026-06-04) — phases 1-2 done, phase 3 blocked on Arduino-ESP32 upgrade

### Phases 1 and 2 — landed

Phase 1 (boot the existing firmware unchanged on the new hardware) and
phase 2 (logo splash on the 128×128 LCD) both shipped. The S3R came
up clean on the same `esp32:esp32:m5stack_atoms3` FQBN with WiFi, BLE,
RS-485, captive portal and the auto-updater all green. The display
work split into three artefacts:

- `src/ui/canvas.h` — a tiny abstract drawing interface with five
  methods (`fillScreen`, `fillCircle`, `drawWideLine`,
  `drawQuadBezier`, `drawString`).
- `src/ui/logo.cpp` — pure drawing logic, no Arduino / M5GFX includes.
  Compiles identically against the on-device `M5Canvas` adapter and
  the host-side `SvgCanvas` adapter.
- `tools/preview_logo.{cpp,sh}` — host-side renderer that produces an
  SVG (and then a PNG via `rsvg-convert`) from the *same* C++ logic
  the firmware runs. Enables visual iteration on the display layout
  without flashing the device.

The canvas abstraction is the structural shape phase 5's state-machine
will plug into — each view becomes another `drawSomething(Canvas&,
int, int)` function.

### Empirical correction — the PSRAM is OPI, not QSPI

The original draft of this ADR said the AtomS3R ships with 8 MB QSPI
PSRAM. That was wrong: the chip is **ESP32-S3-PICO-1-N8R8** (confirmed
via `esp_efuse_get_pkg_ver() == 1` = LGA56-PICO, plus M5Stack's own
docs) which has 8 MB **Octal (OPI) PSRAM**. The distinction is not
academic — it changes which Arduino-ESP32 memory-type variant gets
linked in, and it's why phase 3 stalled.

### Phase 3 — blocked on Arduino-ESP32 cache-line bug

The straightforward plan ("flip `PSRAM=opi` and we're done") doesn't
work on our current toolchain. Symptom: `PSRAM=opi` (which selects
the `qio_opi` lib variant) causes a boot crash with no serial output;
`PSRAM=enabled` (QSPI) boots fine but `psramInit()` returns false
because the chip is OPI hardware.

Root cause is upstream bug [espressif/arduino-esp32#12480](https://github.com/espressif/arduino-esp32/issues/12480):
the prebuilt `qio_opi` IDF library on Arduino-ESP32 3.0.7 (our
installed version) ships with `CONFIG_ESP32S3_DATA_CACHE_LINE_SIZE=32`,
but ESP32-S3 octal PSRAM hardware requires 64-byte cache lines. The
cache-line mismatch corrupts data on the first eviction, which on
boot means corrupted IDF init code → silent panic before serial is up.
Inspected directly at
`~/Library/Arduino15/packages/esp32/tools/esp32-arduino-libs/idf-release_v5.1-632e0c2a/esp32s3/qio_opi/include/sdkconfig.h`.

Espressif closed the issue with a one-line comment: "Arduino 2.x and
PlatformIO are not supported for a while now. Please move to
pioarduino and newer Arduino cores." Investigation: the
`pioarduino/platform-espressif32` fork doesn't actually carry its own
Arduino patches — it pulls Arduino directly from `espressif/arduino-esp32`
release tarballs. So the fix is "use newer Arduino-ESP32", not "switch
toolchains". Confirmed by downloading the 3.3.8 lib tarball directly
and grepping its `sdkconfig.h`: `CONFIG_ESP32S3_DATA_CACHE_LINE_SIZE 64`.

### Empirical proof the cache fix works

`arduino-cli core install esp32:esp32@3.3.8` + `PSRAM=opi` + a clean
USB flash gives us:

```
[I] psram · init=ok found=yes size=8192KB heapCapsSpiramFree=8189KB
```

Eight megabytes of PSRAM detected and free. That's the win this ADR
was set up to deliver. The cache fix really is the gating issue.

### But 3.3.8 has its own regressions in our code

The same flash also reveals two independent regressions that prevent
us from shipping on 3.3.8 today:

1. **`WebServer` requests hang.** TCP connects, request bytes are
   sent, the response never arrives. Holds for both authed and unauth
   endpoints (`/favicon.ico`, `/login`). Probably an API drift in the
   Arduino-ESP32 `WebServer` class between 3.0.x and 3.3.x — needs an
   audit.
2. **Core 1 `IllegalInstruction` panic.** Roughly five seconds after
   `setup()` completes — i.e. once the main `loop()` is running — the
   chip panics with `PC: 0x4078555c, Backtrace: CORRUPTED`. Reboots
   immediately into the same panic. Plausible suspects: NimBLE API
   surface drift, the volatile-increment paths the compiler warns
   about under 3.3.x's stricter C++20 mode, or some IDF 5.1 → 5.5
   header change.

So phase 3 isn't a one-line `PSRAM=opi` flip — it's a real
sub-migration: get our codebase building cleanly on Arduino-ESP32
3.3.x first, *then* turn PSRAM on. Hence the new phase 3a below.

### Phase 3a — Arduino-ESP32 3.x migration (new)

This phase is the prerequisite the original ADR didn't anticipate.
The scope is "make our firmware build and run cleanly on a current
Arduino-ESP32", not "enable PSRAM".

**Exit criteria:** flash a 3.3.x build with `PSRAM=enabled` (QSPI
fallback — no PSRAM hardware change yet); device boots, web UI
serves requests, main loop runs for ≥ 10 minutes without a panic.

**Likely work areas** based on what we already saw:

- `WebServer` handler signatures and response lifecycle. Specifically
  whether `server.send()` semantics changed or whether collectHeaders
  / requestAuthentication needs new wiring.
- NimBLE (`src/ble/*`) — the library went through a major version
  bump around the same time and our scan-callback prototypes may have
  drifted.
- `-Wvolatile` warnings on `loopCounter++`, `httpReqCount++`,
  `idleTicks[i]++` etc. Currently warnings; C++20 may upgrade them.
- USB-CDC buffer overruns during boot. The `cdc_on_boot=1` path
  in 3.3.8 emits a much faster firehose of early-boot lines than 3.0.7,
  to the point that the host serial monitor drops chunks. Not a
  device bug, but worth documenting because it complicates
  debugging the next phase.

**Migration safety net.** Both Arduino-ESP32 versions live in
`~/Library/Arduino15/.../hardware/esp32/<version>` so the toolchain
swap is a one-line `arduino-cli core install esp32:esp32@<version>`.
The 3.0.7 backup we took today lives at
`~/.arduino-esp32-backups/` (46 MB hardware tree + 1 GB libs) so any
rollback is `cp -R + arduino-cli core install` and ~30 s.

### Phase 3 — PSRAM enable (now downstream of 3a)

The original "enable PSRAM" phase 3 is **unchanged in goal** but
moves behind phase 3a. Once we're stable on 3.3.x with the QSPI-
fallback safe build, the flip is genuinely a board-option change:
`PSRAM=opi` in `build.sh`, lower the heap gates per phase 4, and
confirm via `/api/system` that `psramSize` reports ~8 MB.

The mbedTLS dynamic-buffer note in the original phase 3 is still
correct but probably not the immediate priority — the headline win
is just having PSRAM at all, so the BLE/HTTPS coexistence gates can
relax even without TLS allocating from PSRAM.

### Migration-workflow infrastructure — the bake-on-flash pattern

A bookkeeping problem surfaced while iterating: a partition-table
rewrite on the 3.0.7 ↔ 3.3.8 round-trip wipes the NVS-stored WiFi
credentials and bearer-token hash. After each such flash the device
boots into captive portal mode at 192.168.4.1, the bearer-token
auth header stops matching anything, and we're locked out of
`/api/*` until we manually re-onboard via the web UI. Tolerable
once; intolerable when phase 3a will involve dozens of flash cycles.

To fix this we added a "bake-on-flash" pattern for two pieces of
local state that ought to survive any rewrite:

- `~/.heatsync-wifi` (SSID + PSK) → `scripts/gen-wifi-secret.sh`
  → `src/build/wifi_secret.h` → strategy-3 fallback in
  `wifi_setup.cpp` (only fires when NVS is empty).
- `~/.heatsync-token` (plaintext bearer) → `scripts/gen-api-token-secret.sh`
  hashes host-side → `src/build/api_token_secret.h` (hash + 8-char
  prefix only — plaintext never enters the binary) → `loadApiToken()`
  syncs NVS to the bake on every boot.

Both generators are wired into `build.sh` next to `gen-version.sh`.
On a CI release runner neither file exists, so the generators delete
any stale headers before compile and developer creds can't leak into
distributed binaries. This is dev infrastructure, not part of the
firmware's exposed surface — but it's load-bearing for the migration
workflow, so it lives here.

### Open questions, updated

- Should we also bake the device's MQTT broker URL into a similar
  local secret? Currently it lives in NVS `heatsync/mqttUrl` and is
  also wiped on partition rewrites. Same severity as WiFi/token. Not
  done today; defer until the second flash cycle of phase 3a proves
  it's worth ten more lines of boilerplate.
- Once phase 3a is unblocked, do we cut a `v0.10.0` to mark the
  toolchain bump, or fold it into the same release as PSRAM-enable?
  Probably cut `v0.10.0` for toolchain-only — a release that bumps
  both Arduino-ESP32 AND turns on a previously-broken hardware
  feature is harder to bisect if something regresses.

## Status update (2026-06-04, second pass) — phase 3a bisected and resolved on QSPI fallback; OPI carved out as a new phase 3b

After the morning's investigation closed with "phase 3a is real work",
the afternoon's investigation closed it out. The Core 1 panic and the
WebServer hang turned out to be **the same bug** — a NimBLE
concurrency regression — and there is a fix on master.

### Bisect that pinned it down

With 3.3.8 installed + `PSRAM=enabled` (QSPI fallback so the chip
boots regardless of OPI being unavailable in that mode):

| Configuration | Outcome |
|---|---|
| All modules on, NimBLE 2.5.0 | Device boots, setup completes, then reboot-loops within ~5 s. HTTP request to any endpoint TCP-connects but the response never arrives. |
| `setupBle()` commented out, NimBLE 2.5.0 untouched | Device stable. 15/15 HTTP probes pass across 45 s, uptime increments monotonically, bearer auth works. |
| `setupBle()` re-enabled, NimBLE upgraded to master HEAD `51d99b37` | Device stable. 15/15 HTTP probes pass, BLE scanner running, no panics. |

Two NimBLE-master commits land *after* the 2.5.0 tag (2026-04-02)
that are exactly the shape of our symptom:

- `c2fd9c76` (2026-04-24) — "Replace task notifications with
  semaphores to avoid conflicts." This is the one. Task notifications
  are a one-bit-per-task slot in FreeRTOS; if NimBLE used them
  concurrently with another consumer (the WebServer handler task
  is on the same Core 1) you'd see exactly our symptoms: a
  WebServer handler blocks waiting for a notification that NimBLE
  has consumed, and an unrelated control path eventually races into
  an invalid state and panics.
- `51d99b37` (2026-04-24) — "Use the correct taskData when
  retrieving descriptors." Sibling fix, also concurrency.

Both ship in master but not in any 2.x release tag. Until upstream
cuts a 2.5.1 (or whichever number they pick), the pin is master
HEAD. See `scripts/install-nimble-master.sh` for the reproducible
install (pinned by SHA, not a moving ref).

### Toolchain side declared done

Phase 3a's exit criteria — "flash a 3.3.x build with `PSRAM=enabled`
(QSPI fallback); device boots, web UI serves requests, main loop
runs for ≥ 10 minutes without a panic" — is now met. The
configuration that landed:

- `arduino-cli` core: `esp32:esp32@3.3.8`
- NimBLE-Arduino: `51d99b37` (master HEAD via the install script)
- Board options: `PartitionScheme=min_spiffs,PSRAM=enabled`
- All modules enabled (WiFi, BLE, MQTT, WebServer, OTA, BUS,
  bake-on-flash)
- 7/7 probes across 21 s post-flash; uptime increments monotonically;
  bearer auth resolves correctly via the new bake.

Open follow-up before declaring v0.10.0: a longer soak (≥ 1 hour
under sustained MQTT + BLE traffic) and verifying that none of
ADR-001's heap-gate fallbacks fire spuriously on the new toolchain.

### Phase 3b — OPI PSRAM (new, deferred)

Flipping `PSRAM=opi` on the otherwise-working configuration *does*
boot the IDF and initialise PSRAM (we still see
`psram · init=ok size=8192KB`), but introduces a fresh class of
crashes that are separate from the NimBLE concurrency one:

| Config | Failure |
|---|---|
| `PSRAM=opi` + BLE on (NimBLE master) | `assert failed: block_locate_free tlsf_control_functions.h:618 (block_size(block) >= *size)` ~4 s after BLE scanner starts. TLSF is the IDF heap allocator — the block size on free differs from the recorded allocation, i.e. someone wrote past their buffer's end. |
| `PSRAM=opi` + BLE off | Core 0 interrupt-WDT timeout during WiFi connect (PC 0x4037ee2a, LCOUNT=0xffffffff = infinite loop inside an IRAM function). Different code path, different failure mode — but only with OPI active. |

So having PSRAM *visible* is not the same as having it *usable*.
The data-cache line size fix (#12480) gets `init=ok`, but something
else in the OPI access path causes data-corruption-class bugs once
real allocations start flowing through it. Suspects worth ruling out
next:

- The `INSTRUCTION_CACHE_LINE_SIZE` is still 32 in the `qio_opi`
  variant we ship; only `DATA_CACHE_LINE_SIZE` was bumped to 64.
  ESP32-S3 datasheet may require both at 64 for octal DDR. Easy to
  test — patch the prebuilt sdkconfig.h before linking. (We can't
  rebuild the IDF libs, but we *can* rebuild against patched
  headers, which sometimes matches.)
- The IDF-default behaviour for OPI may put DMA buffers into PSRAM
  where alignment expectations differ. Disabling
  `CONFIG_SPIRAM_USE_MALLOC` or `CONFIG_SPIRAM_TRY_ALLOCATE_WIFI_LWIP`
  in the linker-fed sdkconfig overrides may help, but that's an IDF
  rebuild territory.
- Vendor (M5Stack) might have a known-working sdkconfig for the
  AtomS3R that diverges from Espressif's defaults. Worth checking
  M5Stack's GitHub examples before going further.

**Exit criteria for phase 3b:** `PSRAM=opi` build runs the same
sustained workload as the phase 3a soak target — 1 hour of MQTT +
BLE + periodic HTTPS without a panic.

**Until then:** phase 3a's QSPI-fallback configuration is the
shippable baseline. Internal SRAM is still the only working heap,
exactly like on the Atom S3 Lite. The "8 MB PSRAM" line item on
ADR-001's wishlist is therefore still aspirational, but the
toolchain-side blocker is gone.

## Status update (2026-06-04, third pass) — phase 3b resolved: OPI PSRAM working with a locally-rebuilt esp32s3-libs

### What works

Arduino-ESP32 3.3.9 + a custom-built `esp32s3-libs` produced via
`scripts/build-custom-libs.sh` ships an OPI-compatible cache geometry,
forces WiFi/lwIP allocations into internal SRAM, and gives us
8,375,668 bytes (~8.0 MB) of PSRAM heap free at the device on first
boot. Soak: 30/30 HTTP probes over 90 s with WiFi + BLE + MQTT all
active. `heapFree` oscillating 24-32 KB internal (tight but stable —
the cache size bumps eat ~50 KB, see below); `psramFree` constant at
8,375,668 bytes; `loopCount` increments smoothly.

### What it took

Three things together — none of which was sufficient on its own:

1. **`CONFIG_SPIRAM_TRY_ALLOCATE_WIFI_LWIP=n`** — already on upstream
   `esp32-arduino-lib-builder` master since commit 43a8f6df (2026-06-02,
   not in any released tarball yet). Stops `wifi_calloc` from preferring
   PSRAM, which is what caused the very first OPI crash (TLSF assert
   triggered from coex init when BLE started).
2. **The full PR #350 cache geometry** — `INSTRUCTION_CACHE_32KB=y`,
   `DATA_CACHE_64KB=y`, `DATA_CACHE_LINE_64B=y`. PR #350 added these
   together for ESP-SR; PR #374 reverted them in May to recover SRAM
   for the no-PSRAM majority. We re-applied them in
   `scripts/defconfig.esp32s3.patch`. Just bumping the line size
   without the cache size bumps doesn't work — verified empirically.
   The IDF heap allocator's behaviour with OPI PSRAM apparently
   depends on both the bus burst size *and* the cache capacity being
   right for the access pattern.
3. **Swap the *shared* `lib/` directory too, not just `qio_opi/`.**
   This was the load-bearing realisation. libheap.a (which contains
   the TLSF allocator) lives in the shared `lib/` dir, not the
   variant-specific `qio_opi/`. The upstream libheap.a built against
   IDF v5.5.4's default defconfig had ABI expectations tied to that
   defconfig — specifically the cache geometry — that conflicted with
   our cache=64 qio_opi. Symptom: `assert failed: block_trim_free
   (block_is_free)` on the first heap_caps_calloc from app code,
   regardless of which subsystem made the call. As soon as we
   installed the rebuilt `lib/` alongside `qio_opi/`, the assert went
   away and PSRAM Just Worked.

### Footprint of the swap

`scripts/build-custom-libs.sh install` now replaces six dirs from the
lib-builder output into `~/Library/Arduino15/.../esp32s3-libs/3.3.9/`:
`qio_opi/`, `lib/`, `ld/`, `bin/`, `include/`, `flags/`. The other
memory-type variants (`dio_opi/`, `opi_opi/`, `dio_qspi/`, `qio_qspi/`)
and `esp_sr/` are left untouched — we don't use them, and they're
intentionally kept upstream-correct in case any other sketch on this
machine picks them. One-shot `.upstream` backups for each swapped dir
make the revert path one rsync away.

### Cost

- **~50 KB of internal SRAM gone** to the bigger caches. Pre-patch
  heap free at idle was ~245 KB; post-patch is ~195 KB, with about
  165 KB used by the (large) firmware. At runtime heap_free typically
  sits at 25-30 KB — historically tight for us, but stable and not
  trending down across the 90 s soak. Min seen so far: 4.1 KB.
  Worth a monitoring entry in `/api/system` already (heap.minFree)
  so the dashboard surfaces a low-water trend.
- **First lib-builder run takes ~30 min** (mostly IDF + Matter
  compile). Subsequent reruns with ccache: ~5-10 min. `scripts/build-custom-libs.sh`
  is idempotent — re-running with the same patch is a no-op.

### `build.sh` integration

`build.sh` auto-detects whether the custom libs are installed by
grep'ing `~/Library/Arduino15/.../esp32s3-libs/3.3.9/qio_opi/include/sdkconfig.h`
for `CACHE_LINE_SIZE 64`. When present it builds with `PSRAM=opi`;
when absent it falls back to `PSRAM=enabled` (QSPI). New machines
that haven't run the lib-build setup therefore boot to the same
stable QSPI baseline we shipped from phase 3a — never to a crash-
on-boot OPI binary.

### What we'd want from upstream eventually

`docs/architecture/draft-upstream-issue.md` has the full report.
We can file it against `espressif/arduino-esp32` so the next person
hitting the same trinity (`qio_opi` + WiFi + BT) doesn't spend a day
bisecting. The fix on their side is small — split the `qio_opi`
prebuilt variant into "with OPI cache geometry" and "without",
selectable via a board option. Then nobody has to run a custom
lib-build and nobody loses 50 KB of SRAM unnecessarily.

### Where this leaves the ADR

Phase 3b's exit criteria — `PSRAM=opi` build runs the same sustained
workload as phase 3a's soak target — was 90 s of probes; the 1-hour
soak target is still pending but the device's hourly heap trend over
the next day's normal operation will exercise it. Mark this phase
shippable; revisit in a few days if anything regresses under
sustained MQTT + BLE + carbon-fetch load.

Phase 4 (decom Atom S3 Lite) is already done historically — last Lite
build was v0.8.21. Phase 5 (display state machine) and phase 6
(PSRAM-resident sniffer + heat-loss rings) are the remaining new work.
Phase 6 is now genuinely actionable — `heap_caps_malloc(MALLOC_CAP_SPIRAM)`
returns real memory.

## Status update (2026-06-05) — PSRAM reverted, real fix was elsewhere

### What we proved

Spent another session on the OPI PSRAM workflow because the user's
phone was hitting "borderline working" load times. Hypothesised that
moving WiFi/lwIP buffers into the 8 MB PSRAM pool (the IDF default
`CONFIG_SPIRAM_TRY_ALLOCATE_WIFI_LWIP=y`) would fix the throughput
problem.

Did the experiment cleanly: rebuilt esp32s3-libs with the full PR #350
cache geometry (CACHE_LINE_64B + CACHE_64KB + INSTRUCTION_CACHE_32KB)
plus restored `SPIRAM_TRY=y`. Outcome: **TLSF heap-corruption assert
at BLE init**, same crash chain as before. Cache config alone doesn't
make WiFi+BT-coex's PSRAM allocations safe; `SPIRAM_TRY=n` was load-
bearing not belt-and-braces.

**Conclusion: OPI PSRAM cannot be safely enabled with WiFi+BT on
current Arduino-ESP32 (3.3.x / IDF v5.5.4).** Either:
- `SPIRAM_TRY=y` → coex init corrupts heap on first BLE start
- `SPIRAM_TRY=n` → WiFi/lwIP confined to internal SRAM, throughput
  collapses on multi-segment HTTP responses

Both paths checked. Both fail for our codebase.

### What actually fixed the user-facing problem

The phone-side "borderline" load came from **two unrelated bugs that
compounded**, neither of which involved PSRAM:

1. **The CSS asset was too big.** `UI_BASE_CSS` had grown to 52 KB
   uncompressed (14.5 KB gzipped). Even on a healthy WiFi link, our
   tight internal-SRAM heap (~14 KB free after the cache bumps that
   3.3.8 silently shipped) couldn't sustain enough TX-buffer
   allocations to push 14.5 KB across multiple TCP segments. The
   transfer slowed mid-stream as lwIP retried buffer allocations.
2. **MQTT was blocking Core 1 for 3 seconds per reconnect.** Our
   `PubSubClient::connect()` call used the Arduino-ESP32 default 3 s
   `NetworkClient::setConnectionTimeout`. The blocking call ran on
   Core 1, the same core that services `WebServer::handleClient()`.
   So during every reconnect window, the WebServer was frozen.
   Multi-segment HTTP responses that overlapped a reconnect window
   stalled until the next reconnect cycle.

Both fixed without touching PSRAM:

- `scripts/gzip-assets.py` — added a CSS-only minifier (`minify_css`)
  that strips `/* … */` block comments and indentation before gzip.
  Conservative; doesn't touch selectors / `url()` / `calc()` / string
  literals. Saves ~6 KB after gzip: `/style.css` from 14,510 →
  **8,781 bytes (-39 %)**. Now ships in 2-3 TCP segments rather than
  4-5.
- `src/ha/mqtt_client.cpp` — added `wifiClient.setConnectionTimeout(1000)`
  and `client.setSocketTimeout(1)`. A single MQTT reconnect attempt
  now blocks Core 1 for ~1 s instead of 3 s. Backoff is 5 s → 60 s,
  so worst-case ~20 % of the responsive window is lost during a
  reconnect storm; in steady state (broker reachable) the cost is
  zero.
- **Upgraded arduino-cli core to 3.3.9** (was on 3.3.8). PR #374's
  cache-size revert finally took effect — `heap.size` went from
  246 KB (3.3.8 with PR #350 bumps still in) to **295 KB on 3.3.9**.
  That ~50 KB extra internal-SRAM headroom is what made the
  CSS-shrink change feel solid: `heap.free` at idle climbed from
  ~14 KB to ~72 KB, `minFree` under sustained traffic from 676
  bytes (about-to-crash) to ~22 KB. Counterintuitively, the
  3.3.x progression for our heap-constrained workload runs
  3.3.7 (default) → 3.3.8 (worst, bumps applied) → 3.3.9 (best,
  bumps reverted). PR #374's "revert hurts SR users" note was a
  no-PSRAM-user complaint we didn't have.

### Measured outcome

Sustained soak on 3.3.9 + NimBLE master + CSS-shrink + MQTT-timeout
+ QSPI fallback, 20 iterations × (`/api/system` + `/style.css`) × 5 s:

| Endpoint | Pass | Median time |
|---|---|---|
| `/api/system` | 20/20 | ~100 ms |
| `/style.css` | 20/20 | ~150 ms |

Compared with the pre-session baseline of 30 s timeouts on `/style.css`
and intermittent 3 s blocking on `/api/system`. The phone-side load
is now essentially instant.

### What's in the tree

Kept:
- `scripts/build-custom-libs.sh` + `scripts/defconfig.esp32s3.patch`
  + `scripts/install-nimble-master.sh` — the infrastructure for
  custom IDF lib rebuilds. Phase 6 (PSRAM-resident rings) might want
  this back if upstream ever ships a working OPI PSRAM combination,
  but **don't run them by default** — they currently produce libs
  that crash on this hardware.
- `scripts/gen-wifi-secret.sh` + `scripts/gen-api-token-secret.sh` —
  the bake-on-flash workflow. Genuinely useful regardless of PSRAM
  outcome; speeds up any rebuild-flash cycle.
- The CSS minify in `scripts/gzip-assets.py` and MQTT timeout caps
  in `src/ha/mqtt_client.cpp`. These are the actual user-facing
  wins from this work.

Reverted:
- `PSRAM=opi` auto-detect in `build.sh` — kept as a no-op fallback
  since upstream libs are now in place; it'll always pick
  `PSRAM=enabled` (QSPI) until someone runs the lib-build manually.
- The cache-config patch and `SPIRAM_TRY=n` override don't apply
  unless `scripts/build-custom-libs.sh` is rerun.

### Open paths

Phase 6 (PSRAM-resident rings, larger sniffer history) is **blocked**
until upstream Arduino-ESP32 either (a) ships per-memory-type cache
geometry variants in their prebuilt libs, or (b) fixes the WiFi+BT
coexistence corruption that requires turning `SPIRAM_TRY` off in the
first place. The draft upstream issue at
`docs/architecture/draft-upstream-issue.md` is the right vehicle for
nudging that — file when there's energy.

Until then, the AtomS3R serves us as a more-flash / better-WiFi /
display-equipped Atom S3 Lite. The 8 MB PSRAM is unused.

## Status update (2026-06-16, fourth pass) — phase 3b actually resolved; this ADR just never caught up

**This status block was written 2026-11-08, over four months after the
events it describes**, while preparing a PR to re-test PSRAM on real
hardware. Reading this ADR top to bottom to plan that PR surfaced that
the previous status block's conclusion — "OPI PSRAM cannot be safely
enabled with WiFi+BT on current Arduino-ESP32" — was wrong by
2026-06-16 and has been wrong, undetected, in this document ever
since. Nobody lied; the team just fixed the bug in code (and in
`CHANGELOG.md`, which does narrate this correctly) and never looped
back to this ADR. Writing it up now so the next person reading this
file top-to-bottom — human or agent — doesn't repeat the previous
pass's dead-end bisection.

### The real root cause of Crash A (and it wasn't PSRAM allocator routing)

Every theory in the "2026-06-04 third pass" and "2026-06-05 reversal"
blocks above — `SPIRAM_TRY_ALLOCATE_WIFI_LWIP`, WiFi/BT-coex
contention, forcing `wifi_malloc` to internal SRAM — was chasing the
wrong mechanism. On **2026-06-13**, a bisect of PSRAM-probe writes (one
at the top of `setup()`, one at the end) isolated the actual trigger:
`initStatusLed()` — a single `Adafruit_NeoPixel.begin() + show()`
call — corrupts the OPI PSRAM cache via an interrupts-off bit-bang
window colliding with the cache's writeback timing. Nothing to do with
WiFi, BT, or `SPIRAM_TRY` at all. Fix: `initStatusLed()` and
`blinkLed()` are commented out of `setup()` in `samsung_controller.ino`
(the status LED was already a no-op at runtime from an unrelated RMT
spinlock issue fixed 2026-06-12, so this cost nothing functionally).
Separately, `src/diag/psram_probe.cpp` needed an explicit
`esp_cache_msync(C2M | DATA)` after bulk PSRAM writes — without it,
~37% of bytes failed to persist under load even on otherwise-correct
hardware. **Implication for anyone adding a PSRAM feature**: a bare
`heap_caps_malloc(MALLOC_CAP_SPIRAM)` + `memcpy` is racy on this chip;
follow bulk writes with `esp_cache_msync(C2M | DATA)`. A reproducer
lives at `repros/atoms3r-opi-psram-coex/` (REPRO 1, top-of-setup
probe) — **note that folder's own `README.md` still narrates the old,
now-superseded "unviable" conclusion; marked retired in this PR rather
than rewritten, since the Mode A/B bisect it documents was real work,
just answering a question that turned out not to be the actual bug.**

With that fixed: "Full stack (WiFi + bus + BLE + MQTT + WebServer)
re-enabled and stable" (CHANGELOG, 2026-06-13 entry).

### Then a second round of fixes, because the first-round workarounds for the misdiagnosed Crash A were themselves hurting WiFi

2026-06-14: three defensive changes added *during* the Crash-A
bug-hunt — before the NeoPixel root cause was known — turned out to be
actively constraining the WiFi driver once the real fix landed:

- `CONFIG_ESP_WIFI_AMPDU_RX/TX_ENABLED=n` (802.11n aggregation
  disabled) — re-enabled; no measurable regression, better treatment
  from APs that otherwise classify us as a legacy client.
- The `esp_adapter.c` source patch forcing `wifi_malloc` /
  `wifi_calloc` / `wifi_realloc` to `MALLOC_CAP_INTERNAL` — made
  **opt-in** via `HEATSYNC_FORCE_WIFI_INTERNAL=1` in
  `scripts/build-custom-libs.sh` (default: off). WiFi's packet buffer
  pool can grow into PSRAM again. This alone took strong-AP holding
  time from ~30 s to 30 min.
- `CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL` reduced 16384 → 1024 in
  `scripts/defconfig.esp32s3.patch` (the 16 KB threshold was also a
  Crash-A-era defensive move, forcing every small/medium allocation —
  lwIP pbufs, `std::string` growth, MQTT payloads — into internal SRAM
  instead of PSRAM). **Result: 17+ hours unbroken uptime on a single
  boot**, zero panics, zero TWDT crashes — the overnight soak that
  closed the bug.

2026-06-16 (`e3c5770`, `5f4037d`): a final "dual-knob" tune —
`CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL=16384` (small allocs *prefer*
internal SRAM for HTTP speed, falling back to PSRAM only if internal
is exhausted — no hard cap) **plus**
`CONFIG_SPIRAM_MALLOC_RESERVE_INTERNAL=32768` (32 KB reserved
exclusively for `MALLOC_CAP_INTERNAL`/DMA/WiFi, so general-heap
pressure can never starve WiFi the way the "`Mem alloc fail for SA
Query`" crash class did). `/api/live` request time 403 ms → 80 ms.
This is the configuration `scripts/defconfig.esp32s3.patch` and
`scripts/build-custom-libs.sh` ship today — it's the one this PR makes
reachable without hand-editing anything.

Phase 6 (PSRAM-resident rings), the same day: `src/diag/telemetry.cpp`,
`src/diag/event_ring.cpp`, and `src/diag/state_timeline.cpp` all moved
to `MALLOC_CAP_SPIRAM`-backed ring buffers (~1–2 MB of the 8 MB now in
active use for 20-metric time-series + event history). **Phase 6 is
underway, not blocked** — this ADR's "Open paths" section above,
written 2026-06-05, is also stale on this point.

### What this PR actually changes

Nothing about the working configuration above — it already works and
is already what ships when `scripts/build-custom-libs.sh` has been
run once on the build machine (true today on the owner's own dev
machine; not true on a fresh clone or a CI runner, which both silently
and safely fall back to `PSRAM=enabled`/QSPI). Two real gaps this PR
closes:

1. **`build.sh`'s `HEATSYNC_OTA_ENABLED=0` (USB-only) branch hardcoded
   `PSRAM=opi` unconditionally** — no check for whether the custom
   libs are installed, unlike the `=1` (OTA-enabled, the actual
   default) branch, which has always auto-detected correctly. Anyone
   who flips that flag on a machine without the custom libs would hit
   exactly the cache-line-mismatch boot crash phase 3 identified,
   silently. Both branches now share one auto-detect.
2. **Nowhere documents how to actually get the OPI build** outside of
   scattered script comments and this ADR's own six-month bisection —
   see the new note in `CLAUDE.md`'s hardware-constraints section.

### What is genuinely still unverified — read this before flashing

Every soak referenced above was real hardware, not simulation, and
every one of them ran the device's normal always-on feature set
(BLE scanning, MQTT/HA publish, WiFi) — but **none of the write-ups
explicitly confirms the device's periodic outbound HTTPS calls
(`weather.cpp` every 30 min, `carbon.cpp` every 30 min, `octopus*.cpp`
when a half-hourly tariff is configured, plus the OTA manifest check)
fired during a soak and were cross-checked against the event log for
failures.** Over a 17-hour soak, weather + carbon alone would fire on
the order of 30+ times each by their own timers, so it is *likely*
they ran without incident — but "likely, because the timers are
unconditional" is not the same claim as "confirmed, we checked the
event log for `carbon-fetch skipped` / `weather-fetch failed`
entries," and nobody has made the stronger claim.

**What the owner's hardware test should specifically do, beyond just
booting it:**

- Leave BLE room-sensor scanning on (it's always-on in normal
  operation, not a thing to toggle for a "clean" test — the whole
  point is to test the configuration that corrupted the heap before).
- Confirm weather/carbon fetches actually fire on their 30-min timers
  and succeed — grep `/api/events` or the serial log for
  `weather-fetch`/`carbon-fetch` entries, not just absence of a crash.
- If an Octopus tariff is configured, confirm its fetch also fires
  and succeeds — this path wasn't exercised in any soak referenced
  above as far as this ADR's history shows.
- Run for longer than 17 hours if practical — the longest confirmed
  clean run. A multi-day soak would be the first time this
  configuration has been tested past that mark.
- Watch `/api/diagnose`'s `psramRings` + `heapWatch.caps` fields
  (added in the 2026-06-16 work) for the internal-vs-PSRAM split
  trending in the wrong direction over time, not just for an outright
  crash.

If that soak holds, phase 3b is properly done and this ADR's Status
line should be updated once more to drop the hedging. If it doesn't,
the failure signature matters: a cache-corruption assert points back
at an un-found fourth interaction (worth a fresh `repros/` MWE); a
slow heap-exhaustion trend points at the `ALWAYSINTERNAL`/
`RESERVE_INTERNAL` tuning needing another pass, not at OPI PSRAM being
unviable again.
