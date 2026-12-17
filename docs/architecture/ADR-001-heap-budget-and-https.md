# ADR-001: Heap budget on PICO-D4 — HTTPS gates and the AtomS3 migration path
Status: accepted (extended 2026-05-25 evening with measured TLS failure data + BLE-disable workaround)
Date: 2026-05-25

## Context

HeatSync runs on the **M5 Atom Lite (ESP32-PICO-D4)**: 520 KB of
internal SRAM, **no PSRAM**, 4 MB flash. After WiFi (~40 KB), BLE
(~30 KB), FreeRTOS+IDF (~80 KB) and our own data structures, we
have ~100–120 KB usable heap.

Each HTTPS request the firmware makes goes through mbedTLS, which
allocates **~30–40 KB of contiguous heap** during the TLS handshake
for cert verification, session keys and the record-layer buffers.
On top of that, `https.getString()` buffers the **whole response
body** into a single `String` allocation. For Open-Meteo that's ~1.5
KB; for the National Grid carbon-intensity 24-hour regional forecast
it's **30–50 KB**.

Peak heap during a carbon fetch is therefore ~90 KB — within a few
KB of the ceiling. On 2026-05-25 we observed a live event where the
carbon TLS handshake dropped `heapFree` to **6 KB** and
`heapLargestBlock` to **5 KB**. During that ~15-second window:

- MQTT lost its connection to the broker (heap-starved keepalive).
- Web server response buffers couldn't be allocated → UI felt wedged.
- The fetch itself returned `code=200 body=0` (couldn't read its own
  response) and retried twice more before giving up.

This is fundamentally a hardware-budget problem. Adding RAM isn't an
option — SRAM is set at fab time on the PICO-D4.

## Decision

Two-part response: **defensive gate on the current hardware**, plus
**plan the migration to ESP32-S3 with PSRAM as the real fix**.

### Defensive gate (PICO-D4 firmware)

Before any HTTPS handshake (`src/net/carbon.cpp`, `src/net/weather.cpp`,
`src/net/updater.cpp` when OTA is enabled), check
`ESP.getMaxAllocHeap()`. If the largest contiguous block is below a
threshold, skip the attempt and let the caller's retry schedule pick
it up next cycle:

- **Carbon**: threshold 60 KB (response body alone is 30–50 KB)
- **Weather**: threshold 45 KB (response body is ~1.5 KB; TLS dominates)
- **Updater**: 50 KB (manifest is small; binary stream is chunked)

Skipped attempts log `EVT_I` (info), not warn — they're expected
under heap pressure and not user-facing problems.

We considered and ruled out:

- **Pre-allocate fixed mbedTLS pools at boot**: ESP-IDF supports this
  but requires `CONFIG_MBEDTLS_DYNAMIC_BUFFER=n` + a recompiled core,
  not a flag we can flip from Arduino-ESP32.
- **Smaller mbedTLS config (disable cipher suites)**: saves ~5–8 KB.
  Fragile (requires custom-core build) and doesn't address the
  response-body buffer, which is the bigger cost for carbon.
- **Stream-parse the response** (use `getStream()` + line-by-line
  read into a small rolling buffer): would halve peak heap from
  ~90 KB to ~45 KB while keeping autonomy. Real fix at the firmware
  layer; ~80 lines of code. Listed as a follow-up rather than the
  primary fix because the gate is faster to ship and prevents the
  immediate cliff.

### Migration path (next-gen hardware)

The **M5 AtomS3 Lite** is the target board for the next major version.
Same physical form factor; ESP32-S3 with **8 MB PSRAM**. With
`CONFIG_MBEDTLS_DYNAMIC_BUFFER` enabled, mbedTLS allocates handshake
buffers in PSRAM, freeing internal SRAM. The 90 KB TLS spike drops
to ~5 KB of internal SRAM usage; the rest lives in slow-but-vast
external memory. The heap-cliff problem disappears.

Other AtomS3 variants considered:

- **AtomS3 (standard, no PSRAM)**: same SRAM as PICO-D4 — doesn't
  fix the problem. Rejected.
- **AtomS3R**: 8 MB PSRAM *and* a 0.85" screen. Same form factor.
  Worth considering if we add a local display in v1.0; otherwise
  the Lite is fine.

The AtomS3 migration is tracked as task #102 (Matter-over-WiFi); the
heap-cliff fix is the operational reason to actually do it.

## Consequences

- Carbon fetches will occasionally skip a 30-min window when heap is
  fragmented. Acceptable — the cache TTL is 30 min anyway, and the
  alternative is a 15-second device-wide stall.
- Weather is more rarely affected (smaller body, larger headroom).
- The skip events are visible in `/api/events` as `EVT_I` — fine for
  forensics but they don't clutter the user-facing event log on
  Diagnostics (which now filters to `fault ·` only — see ADR-005).
- **Adding new HTTPS calls to the firmware**: must call the heap
  gate first. Pattern is the same 5-line check at the top of
  `httpsGet()` in each module.
- **AtomS3 port**: when it happens, the gates can stay — they're
  cheap and a sanity net even on the larger device — but the
  thresholds should be lowered (the chip can handle TLS at much
  lower internal SRAM headroom because mbedTLS lives in PSRAM).
- **Stream-parse refactor**: still worth doing on the PICO-D4 build
  as a defensive measure if the AtomS3 migration slips. Tracked as
  a follow-up, not a hard prerequisite.

## Empirical confirmation (added 2026-05-25 evening)

A live `/api/net/probe` test that ran DNS + raw TCP + a full TLS
handshake to three independent hosts captured the actual mbedTLS
error code we get on the PICO-D4 when all features are running:

| Host | DNS ms | TCP ms | TLS ms | TLS error |
|---|---|---|---|---|
| api.open-meteo.com | 5 | 34 | 8065 | **-32512 SSL_ALLOC_FAILED** |
| google.com | 10 | 15 | 61 | **-32512 SSL_ALLOC_FAILED** |
| github.com | 9 | 12 | 15 | **-32512 SSL_ALLOC_FAILED** |

All three: raw TCP connect succeeds, DNS resolves correctly, then
TLS handshake fails on `mbedtls_calloc()` returning NULL. The
network is fine. The hardware is at the wall. `heapBefore` was
32–36 KB largest contiguous block, mbedTLS needs ~40 KB.

This is the **proof** of the heap-cliff ADR-001 was written around.

## BLE-disabled workaround (2026-05-25)

NimBLE keeps a permanent ~25-30 KB arena while running. Setting
`HEATSYNC_BLE_ENABLED 0` in `config.h` compiles NimBLE out
entirely, freeing the arena. With BLE off, mbedTLS handshakes
succeed comfortably on the PICO-D4.

Trade-off: lose BLE temperature-sensor injection. For
single-zone systems with a wired room sensor (or where outdoor
weather is the primary scheduling signal), this is acceptable.
Multi-zone installs with BLE-only sensors should accept that
HTTPS-driven features (weather, carbon-intensity) won't work
reliably on the PICO-D4 until the AtomS3 swap.

## AtomS3 migration — what to move to PSRAM

When `CONFIG_MBEDTLS_DYNAMIC_BUFFER` is enabled on the AtomS3
build, these allocations should land in the 8 MB PSRAM rather
than internal SRAM:

- **mbedTLS record buffers** (two × 16 KB) — the biggest single
  win. PSRAM-resident, frees ~32 KB of internal SRAM per active
  TLS session.
- **mbedTLS handshake context + cert chain parsing** — another
  ~10–15 KB.
- **HTTPS response body Strings** — carbon's 30–50 KB JSON body.
  PSRAM-allocate via `heap_caps_malloc(size, MALLOC_CAP_SPIRAM)`
  and wrap with a small accessor; or feed the existing String
  type via Arduino-ESP32's PSRAM-aware allocator.
- **Bus sniffer history ring** — currently 256-entry cap. With
  PSRAM, could grow to several thousand for richer post-mortem.
- **Heat-loss event ring** — same story; PSRAM lets us keep
  weeks of cool-down events rather than the current handful.

What should **stay** in internal SRAM:

- WiFi/lwIP DMA buffers (must be DRAM-cap, can't be SPIRAM).
- FreeRTOS task stacks (latency-sensitive).
- Bus UART receive ring (interrupt-context, must be DRAM).
- Any allocation hit on the critical path of bus packet decode
  (<100 µs latency budget).

The `MALLOC_CAP_*` capability flags in ESP-IDF make this routing
automatic if we tag allocations correctly. Most application code
won't need changes — the SSL stack picks up PSRAM via the IDF
config flag alone.

## Workarounds to revisit on the AtomS3 migration

Features built on PICO-D4 to compensate for its constraints. Each
should be re-evaluated on the AtomS3 — newer ESP-IDF, more heap,
and (in some cases) different WiFi-stack behaviour may make the
workaround unnecessary or worth replacing with a cleaner mechanism.

- **WiFi scan-then-pick-strongest + 5-min auto-roam**
  (`src/net/wifi_setup.cpp`, task #112). Built to fix a Vodafone
  Pro mesh latching onto a far AP at -91 dBm two metres from the
  router. Symptom is that `WiFi.begin()` re-uses the last BSSID
  blindly, with no 802.11k/v BSS-Transition support in the
  Arduino-ESP32 WiFi shim.
  - **Revisit on AtomS3** because: newer ESP-IDF releases ship a
    more complete 802.11r/k/v implementation; the AtomS3's WiFi
    stack may roam properly via mesh-assist signals rather than
    needing our hand-rolled scan. If proper roam works, replace
    the scan-then-pick logic with `WiFi.setMinRSSI()` + native
    roam triggers and delete the 10-dB hysteresis + cool-down
    bookkeeping.
  - **Keep regardless if**: the new chip still ignores mesh
    band-steering hints (test with the Vodafone Pro before
    deleting).
- **HTTPS heap gates in carbon.cpp / weather.cpp** — already noted
  above; gates can stay as defensive belt-and-braces but the
  threshold can drop to ~5 KB once PSRAM is doing the heavy
  lifting.
- **NimBLE disabled by default** (`HEATSYNC_BLE_ENABLED 0`) —
  flip back to 1 on AtomS3. With PSRAM the arena no longer
  fragments the TLS-critical heap.
- **Bus sniffer history at 256 entries** — can grow to thousands
  in PSRAM (see "What to move to PSRAM" above).

## Status update (2026-05-29) — Atom S3 Lite migration done; PSRAM plan abandoned

The migration happened. We landed on the **M5 Atom S3 Lite**, not the
PSRAM-equipped variant this ADR was planning around. So the headline
prediction — "the heap-cliff problem disappears because mbedTLS lives
in PSRAM" — **did not happen**.

### What we actually got

| | PICO-D4 (was) | Atom S3 Lite (now) |
|---|---|---|
| SRAM | 520 KB | 512 KB |
| PSRAM | none | **none** |
| Flash | 4 MB | 8 MB |
| USB | CP2104 chip | native USB-CDC |
| Heap free at idle (full fw) | ~100-120 KB | **~189 KB**, largest block ~135 KB |
| OTA dual-slot | couldn't fit (binary was 99 % of min_spiffs) | **2× 3 MB slots, 1.32 MB headroom each** |

The win we actually got was the **8 MB flash** (enabling OTA again
and a binary-growth ceiling that isn't tight) plus a more efficient
ESP-IDF on S3 giving us roughly +50 % usable heap at idle. The TLS
spike during a carbon fetch still has to fit in internal SRAM — it
just has more of it to fit in.

### Why we didn't pick the PSRAM variant

The Atom S3R (with 8 MB PSRAM) was the right answer for the heap-cliff
problem this ADR was solving. We chose the Lite anyway because:

- Form factor and price match the existing target user.
- The 4 MB → 8 MB flash bump *and* the more efficient S3 IDF together
  buy enough headroom that the heap cliff is far enough away to live
  with for now.
- The PSRAM is slower (octal SPI, ~80 MHz) than internal SRAM. Pushing
  the bus-decode hot path onto it would hurt; the routing-by-capability
  approach the ADR proposed would still need careful per-allocation
  thought.

The R variant remains the right move if the heap cliff comes back —
the SOC is pin-compatible with the Lite at the Atom-socket level, so
a future user could swap hardware and OTA the same firmware (modulo
the `atom_s3` → `atom_s3r` hardware-ID gate change).

### What this means for the existing defensive gates

The 60 KB / 45 KB / 50 KB thresholds in §"Defensive gate" above were
sized against the PICO-D4's ~100-120 KB usable heap. On the S3 Lite
we have ~30-50 KB more headroom at idle, so the gates trip less often
— but they should **stay**. Reasoning:

1. The S3 still has no PSRAM, so the TLS spike is still SRAM-resident.
2. NimBLE's permanent ~25-30 KB arena still fragments the heap if
   enabled (`HEATSYNC_BLE_ENABLED=1`).
3. The carbon-intensity response body is still 30-50 KB regardless
   of which chip we're running on.

Sibling commits during the migration already retuned one gate
(`src/net/octopus_agile.cpp` 30 → 35 KB to match `carbon.cpp`). The
others are due a recheck once we have under-load empirical data on
the S3 — until then, leaving them at the PICO-D4 thresholds is
conservative.

### The "What to move to PSRAM" section is N/A

The block above titled *"AtomS3 migration — what to move to PSRAM"*
was speculation about a path we didn't take. **Disregard that
section in its entirety.** Kept for historical record only, in case
a future migration to the S3R or a successor with PSRAM happens.

### Workarounds that stayed in place anyway

- **WiFi scan-then-pick + auto-roam** — still useful regardless of
  chip family; mesh band-steering behaviour is a WiFi-stack issue
  not an MCU one. Mark *re-tested OK on S3* once we've seen it
  cycle through a roam event.
- **HTTPS heap gates** — see above; staying for now, due a retune.
- **NimBLE re-enabled** — `HEATSYNC_BLE_ENABLED` flipped 0 → 1 in
  `config.h`. See the "Under-load validation" section below for the
  bench data that justified the flip (and corrected the arena-size
  estimate).
- **Bus sniffer history 256 entries** — unchanged. PSRAM expansion
  doesn't apply; could grow modestly with internal SRAM headroom
  but not the 10× the PSRAM plan suggested.

## Under-load validation on Atom S3 Lite (2026-05-29)

Bench test to validate the BLE re-enable + carbon stream-parse
landing together. Method:

1. Flash a build with `HEATSYNC_BLE_ENABLED=1`. Wait past the 60-s
   boot-quiet window.
2. Capture baseline `/api/diagnose` heap values (BLE scanning, WiFi
   connected, bus RX active, no HTTPS in flight).
3. POST `/api/carbon/config?enabled=1&postcode=SW1A` to trigger a
   carbon-intensity fetch on the worker task.
4. Poll heap every 1 s for 20 s while the fetch runs.
5. Confirm `/api/carbon/status` reports `valid=true` with real data.

Observed (all numbers in KB):

| Phase | heapFree | heapLargestBlock | heapMinFree (low-water since boot) |
|---|---|---|---|
| Baseline (BLE on, idle) | 79 | 68 | 63 |
| TLS handshake peak | 33 | 22 | **9.9** |
| Body streaming complete | 77 | 36 | 9.9 |
| Settled (~15 s post-fetch) | 76 | 64 | 9.9 |

The fetch succeeded — 21 forecast slots populated, `currentG=111`,
region "London". With the OLD body-buffering code path the same
test would have OOM'd (TLS ~50 KB + body String 30-50 KB = ~85 KB,
well above the baseline 79 KB free).

### What this changes about the ADR's earlier numbers

- **NimBLE arena**: original ADR-001 quoted ~25-30 KB. **Measured ~90 KB**
  on this build (BLE-off baseline ~189 KB free, BLE-on baseline
  ~79 KB free). NimBLE is roughly **3× hungrier** than the ADR assumed.
- **TLS handshake**: original quote ~30-40 KB. **Measured peak demand
  ~70 KB** total (mbedtls in_buf + out_buf at ~17 KB each, plus
  handshake state ~10-15 KB, plus HTTPClient + lwIP socket buffers
  ~10 KB). The 17-KB mbedTLS record buffers (one for IN, one for OUT)
  were the bit ADR-001 missed.

### Operational consequences

- Carbon fetches with BLE on **work**, but the heap is tight (10 KB
  low-water). Any *concurrent* operation that allocates >10 KB during
  the carbon peak would crash. In practice:
  - The carbon fetch runs on the dedicated worker task pinned to Core 0
    (alongside WiFi/lwIP). Main loop on Core 1 should not be doing
    large allocations.
  - MQTT publishes are small.
  - Web handler response buffers are small (a few KB).
  - The risk window is ~5-7 s wide during each carbon fetch (every 30 min).
- The carbon-specific heap gate moved from 35 KB largest-block to
  40 KB. Without the body-buffer demand it can drop further if needed,
  but 40 KB gives a comfortable margin over the ~22 KB low-water we
  measured during the actual handshake.
- BLE pairing remains slow (the 2.5 % duty cycle is per ADR-003);
  acceptable since it's a one-shot user action.

### What's next

- If the heap-tightness becomes a real-world problem (intermittent
  carbon fetch failures observed over a few weeks), the cheapest
  next step is **NimBLE config trimming** — disable cipher suites
  / GATT / pairing features we don't use. Likely 20-30 KB recoverable.
- The "real fix" remains the Atom S3R with PSRAM; a unit is on order
  as a future hardware upgrade path. The stream-parse work we just
  did is non-blocking for that — the S3R inherits it as a clean win
  rather than a workaround.

## Sibling refactor (2026-05-29) — net_resource + json_scan

While taking the measurements above, we noticed the five HTTPS modules
(carbon, weather, octopus, octopus_agile, updater) had each hand-rolled
~80 lines of identical pre-flight gates + retry + mbedTLS setup +
BleScanPause boilerplate — and ran on independent FreeRTOS tasks with
no cross-task coordination. Two HTTPS calls could (and statistically
did, roughly once a day) start TLS handshakes simultaneously, each
demanding ~70 KB of mbedTLS heap. Combined demand exceeds the budget
— one or both fail.

Two new modules consolidate this:

- `src/net/net_resource.{h,cpp}` owns a single FreeRTOS mutex that
  serialises HTTPS calls, plus the gate / retry / BLE-pause / mbedTLS
  setup boilerplate. Each module now expresses its quirks via a
  `FetchOpts` struct and calls `fetchString()` (small bodies) or
  `fetchStream()` (carbon + agile, which never buffer their 30-50 KB
  bodies). Updater's bespoke install loop participates in the mutex
  via the `ExclusiveHttps` RAII guard.
- `src/util/json_scan.{h,cpp}` owns the per-module `findStringField` /
  `findFloatField` / `findArrayAfter` helpers that had drifted into
  near-identical-but-not-quite copies across four files.

**Measured improvement:** before serialisation, the worst-case carbon
fetch under BLE pressure dropped heapMinFree to 9.9 KB. After: 40-47 KB.
~30 KB headroom recovered just from preventing concurrent allocation
— without changing any per-module logic.

**Knock-on bug fixed:** `BleScanPause` was not reference-counted, so
when two modules' RAII pauses were alive concurrently the first to
finish would *resume* BLE while the other was still mid-handshake.
With the mutex serialising HTTPS, only one `BleScanPause` is ever live
at a time, so the pair is now naturally safe — no separate ref-count
needed.

**What this means for future modules:** when the F3/F4 second-bus
work or HomeKit bridge or Matter accessory adds a new HTTPS caller,
they don't get to invent another hand-rolled httpsGet. They fill in a
`FetchOpts` struct and call one function. The shared gate / retry /
mutex come for free, and they automatically participate in the
serialisation that prevents the concurrency hazard above.
