# Changelog

All notable changes to HeatSync are recorded here.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/),
and this project adheres to [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

**Versioning rules**

- **Major** — breaking change: NVS config schema rename, MQTT topic format change, HTTP API URL change
- **Minor** — new feature: new page, new MQTT entity, new writable register, new module
- **Patch** — bug fix, documentation update, refactor without behaviour change

## [Unreleased]

### Added

- **Simulator for room reference (developers).** `python3 sim/server.py`
  runs the firmware's own `virtual_setpoint.cpp` on a laptop against a
  simulated house and heat pump, with a page to change the unit and house
  and to break things: reboots, lost writes, a dead sensor, the wired
  remote, hot-water reheats. The house, radiators and water circuit are
  fitted to six days of metered data (`sim/calibration.md`).
- **Room reference (virtual setpoint).** Control the room a sensor is
  in rather than wherever the wired controller hangs. The reference is a
  paired Bluetooth sensor or any reading sent over MQTT (a Hive, Nest,
  Tado or Zigbee sensor republished from Home Assistant, say) or HTTP.
  Every room target (slider, HA, schedule, boost, away) becomes that
  room's, and the unit is given the target plus the controller's offset
  from the reference, measured only once the compressor has been off
  for 10 minutes, capped at ±5 °C, and eased back to none if the
  reference goes stale. Settings → Device → Room reference;
  `/api/virtual-setpoint/status` and `/reference`; two new HA sensors.
  Closes #9.
- **Firmware for the HeatSync board.** `HEATSYNC_BOARD=devboard ./build.sh`
  builds for the open-hardware board in `hardware/devboard/`: an
  ESP32-S3 target with 16 MB flash and 8 MB octal PSRAM, its own pins
  (button on GPIO0, LED on GPIO4, Grove on GPIO13/14), no display, and
  its THVD1450's driver-enable on GPIO7, which the bus UART now drives
  itself in RS-485 half-duplex mode. The default build is unchanged.
- **Open-hardware HeatSync board** (`hardware/devboard/`): one 34 × 44 mm
  board with an ESP32-S3 (8 MB PSRAM), the F1/F2 transceiver, a V1/V2
  supply, USB-C, an addressable LED and a Grove port, protected against
  reversed power and miswired bus terminals. It's generated from
  JSON by a KiCad build that routes the board, runs ERC and DRC, and
  exports JLCPCB files with an LCSC part on every line. It isn't built or
  tested yet; `HEATSYNC_BOARD=devboard ./build.sh upload` flashes it. The
  hardware page shows it as a DIY tab beside the recommended M5 stack.
- **A printed case for the HeatSync board** (`hardware/devboard/case/`):
  a base and lid generated from the board by `./case.sh`, checked
  against the populated board's 3D model (0.5 mm clearance, plugs and a
  screwdriver swept through their openings). One screw from the back,
  wires through the bottom wall, two wall keyholes. CC-BY-SA-4.0, ported
  from emonhp-esp32's case pipeline.

### Removed

- **HeatSync Cloud removed.** The Firebase/Firestore pairing, remote
  control, and archive-push relay (`cloud/` — Terraform, Cloud
  Functions, the Cloud Run ingest service, both the Next.js and
  Preact web frontends) was a test ground; the live GCP infra behind
  it (Cloud Run, Firestore, Secret Manager, storage, Firebase
  Hosting) was already torn down separately from this repo change.
  HeatSync is now LAN-only — local web UI + MQTT/Home Assistant,
  no account, no vendor dependency. Firmware changes: deleted
  `src/security/cloud_jwt.*`, `src/net/command_poller.*`,
  `src/net/push_scheduler.*`, `src/control/remote_ops.*`,
  `src/web/routes/backup_push.*`, `src/web/routes/config_backup.*`;
  stripped the cloud pairing/status wiring out of `web_server.cpp`,
  `ui_styles.h/cpp`, `ui_demo.cpp`, `wizard.cpp`, `config_landing.cpp`,
  `dashboard.cpp`, `https_worker.h/cpp`, and `samsung_controller.ino`.
  `src/security/device_identity.*`, `tls_ca_bundle.*`, `tls_mem.*`,
  and `src/core/persistence.*` are unaffected — they're shared
  infrastructure for the local `/api/export/session` archive and for
  weather/carbon/octopus\*/OTA HTTPS, not cloud-only. The
  `heatsync.dev` domain and its GitHub Pages DNS records (the docs
  site) are unaffected — that was never cloud infra.

### Fixed

- CI's preview smoke test uses the runner's own Chrome instead of
  installing Chromium through apt, which had started hanging until the
  job timed out.
- Saving settings no longer stops Home Assistant commands and discovery
  until the next reboot. MQTT subscriptions now survive the save and
  follow the new settings.

## [0.10.0] - 2026-07-03

### Highlights

- **Feature-audit shortlist landed — 7 of top 6 + 2 extras**
  (2026-07-03). Multi-lens Fable 5 audit produced a ranked menu;
  four consecutive weekends shipped its top picks. New surfaces:
  human-readable Samsung fault descriptions with `json_attributes`
  on the fault entity; compressor dome-temp sensor + sustained
  overheat alert; whole-system COP (now includes indoor draw);
  MQTT `event` topic with 10 event types on real edges (retain=false,
  fixes the HA-restart-refires gotcha); month-to-date + projected
  bill tile on the dashboard; auto-bounded climate/water_heater HA
  sliders from firmware-reported FSV bounds; backup + booster
  heater energy accumulators for HA's Energy dashboard.
- **routes/ extraction discipline** (2026-06-27, 2026-06-28). New
  CLAUDE.md rule: new `/api/*` endpoints go in
  `src/web/routes/{topic}.cpp`, never in `web_server.cpp`. Five
  handlers extracted opportunistically (bus_probe, cop, timeline,
  heating_curve, energy_monthly). `web_server.cpp` 5,686 → 5,062
  lines (−11 %) and 121 → 115 handlers with no bulk-refactor risk.
- **Audit-workflow perf work reduced heap-hotspot pressure**
  (2026-06-27). Sniffer snapshot now lands its vector buffer in
  PSRAM via a custom allocator; `SnifferEntry.source` moved from
  `std::string` to `char[12]` — eliminates ~14 KB internal-heap
  allocation per `/api/diagnose` request. Duplicate
  `LiveDeviceState.address` field removed.
- **Root cause of the recurring loopTask TWDT is upstream**
  (2026-06-27, 2026-07-02). Coredump analysis matches IDF issue
  #18743 (WiFi STA wedges FreeRTOS scheduler on ESP32-S3, no
  maintainer engagement yet). Posted second-config datapoint as
  a comment; original reporter confirmed our observations. Bug
  reproduces v5.5.4 → master so upgrading Arduino-ESP32 doesn't
  fix it. Device has been running 5+ days crash-free on the
  audit-fix build — outcome to watch, not something to chase
  further without new evidence.

- **OPI PSRAM now usable AND HTTP fast — dual-knob allocator tune**
  (2026-06-16). After enabling OPI PSRAM, the UI became "practically
  unusable" because lwIP pbufs, JSON serialization buffers, and
  std::string growth all started landing in PSRAM (~5-10× slower per
  access than internal SRAM). `/api/live` went from <50 ms pre-PSRAM
  to 400 ms post-PSRAM. The root cause was `ALWAYSINTERNAL=1024`
  being too aggressive — only sub-1KB allocations got internal SRAM,
  everything else hit slow PSRAM. The fix uses BOTH IDF knobs together
  in `scripts/defconfig.esp32s3.patch`:
  - `CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL=16384` (IDF default). Small
    allocs (≤16 KB) **prefer** internal SRAM → fast HTTP. Falls back
    to PSRAM only if internal is exhausted, so no hard cap.
  - `CONFIG_SPIRAM_MALLOC_RESERVE_INTERNAL=32768` (was 0). Reserves
    32 KB of internal SRAM exclusively for `MALLOC_CAP_INTERNAL` /
    DMA / cache-disabled requests. Normal `malloc()` cannot touch
    this pool — guarantees WiFi/DMA never starve even when general
    heap fills. This is what prevents the v15-era "WiFi driver Mem
    alloc fail for SA Query" crash class.
  Measured impact: `/api/live` 403 ms → 80 ms (**5× faster**),
  parallel 8-request burst goes from full timeout → all 8 succeed
  (84 ms – 2.1 s). PSRAM remains mapped and 8 MB available for
  future features via explicit `MALLOC_CAP_SPIRAM` allocations.

- **PSRAM-work side effects on WiFi reverted + mDNS log abort fixed —
  30 min stable on strong AP confirmed** (2026-06-14). User reported
  the device was stable on the same WiFi for ~1 week immediately
  before the PSRAM bug-hunt; the recovery / liveness / PMF work
  helped but didn't restore that. Bisect of
  `scripts/defconfig.esp32s3.patch` and `scripts/build-custom-libs.sh`
  surfaced two PSRAM-work-era patches that constrained the WiFi
  driver, plus a third bug — an abort() cascade inside mDNS's
  ERROR-log-during-OOM path.
  (1) `CONFIG_ESP_WIFI_AMPDU_RX/TX_ENABLED=n` — 802.11n frame
  aggregation disabled. Re-enabling didn't fix the
  BEACON_TIMEOUT-every-30 s symptom on its own but kept (no
  regression in throughput, no extra heap pressure observed) — left
  re-enabled by default since legacy clients get worse mesh
  treatment.
  (2) `esp_adapter.c` source-patch forcing `wifi_malloc/calloc/realloc`
  to `MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT` — was a workaround for
  the OPI PSRAM heap corruption (Crash A) that is now fixed properly
  via NeoPixel removal + `esp_cache_msync`. Patch made opt-in via
  `HEATSYNC_FORCE_WIFI_INTERNAL=1`; default rebuild now uses stock
  IDF allocator path. Lets WiFi's per-packet buffer pool grow into
  PSRAM under load instead of being capped at internal SRAM only.
  **This alone bumped strong-AP holding time from ~30 s to 30 min**.
  (3) RSSI gate on the wifi-liveness probe — at strong signal
  (RSSI > -75 dBm), repeated TCP probe failures are now treated as
  gateway hiccups rather than a zombie state. Previously we'd force
  a disconnect on a healthy -41 dBm link, the mesh AP would
  blacklist us, and an AUTH_FAIL cascade would ensue.
  (4) `esp_log_level_set("mdns_networking", ESP_LOG_NONE)` (+ 9
  other mdns_* tags) in setup(). Captured a recurring abort() panic
  on core 0 with this exact backtrace:
  `mDNS receive (mdns_networking_lwip.c:176, HOOK_MALLOC_FAILED)`
  → `ESP_LOGE` → `vprintf` → `uart_write` →
  `_lock_acquire_recursive` → `lock_init_generic` →
  `xSemaphoreCreateMutex` → NULL → `abort()`. Decoded via
  `xtensa-esp32s3-elf-addr2line` against the build's .elf. mDNS
  callback fails to allocate, fires HOOK_MALLOC_FAILED's ESP_LOGE,
  which itself can't allocate the lazy newlib-stdio per-task mutex,
  and aborts. Suppressing all mDNS log tags short-circuits the
  cascade before stdio is touched. **v15 result**: 30 min unbroken
  uptime on strong AP `18:ef:c0:0b:d3:88` at -41 dBm with bus
  decoding live throughout — the longest stable uptime in the
  session. The eventual disconnect at 30 min was a WiFi-driver-side
  `Mem alloc fail for SA Query` (internal SRAM pressure under
  prolonged load), tracked as a follow-up.
  (5) **`CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL` reduced from 16384 → 1024**
  in `scripts/defconfig.esp32s3.patch`. The 16 KB threshold was set
  during the PSRAM bug-hunt to dodge Crash A (now fixed properly via
  NeoPixel removal + `esp_cache_msync`) but was forcing every
  small-to-medium allocation — lwIP pbufs, WebServer parse buffers,
  std::string growth, MQTT publish payloads, all 100 B–8 KB — into
  internal SRAM instead of PSRAM. Internal heap was bottoming at
  10 KB free at boot, hitting 144 B under sustained load. Reduced to
  1024 so only tiny synchronisation structures stay internal;
  everything else uses the PSRAM-aware default allocator. Adds
  `heap-caps` periodic log (1/min) + per-cap fields in
  `heapWatch.caps` on `/api/diagnose` so internal vs PSRAM usage
  is visible at a glance. **v16 overnight result: 17+ hours unbroken
  uptime on a single boot**, internal SRAM stable at ~8 KB free,
  PSRAM grew from 4 KB → 168 KB used, zero panics, zero TWDT crashes.
  This is the change that restored the "stable for a week pre-PSRAM-work"
  cadence and closed the bug.
- **WiFi-recovery: faster restart + escalation ladder + heap-watch
  diagnostics** (2026-06-13). Live device was rebooting every 10–20 min
  with `resetReason="task watchdog"`. Initial diagnosis was wrong:
  it's not a TWDT panic — it's a deliberate `ESP.restart()` from
  `wifiRoamTick`'s recovery path after 10 min of failed
  `WiFi.reconnect()` calls. Three changes:
  (1) **Recovery now has an escalation ladder.** Attempts 1–3 use
  `WiFi.reconnect()` (cheap, catches brief drops). Attempts 4–9 use
  `WiFi.disconnect(false) + WiFi.begin(ssid, psk)` (forces fresh
  association). Attempts 10+ use `WiFi.mode(WIFI_OFF) +
  WiFi.mode(WIFI_STA) + WiFi.begin()` (full radio cycle). Empirical
  result: all three tiers failed 20/20 on the user's network when the
  AP rejects the device — only `ESP.restart()` recovered. The ladder
  is preserved for networks where it does help.
  (2) **`WIFI_RECOVERY_RESTART_AFTER_MS` reduced from 10 min → 2 min.**
  Brief drops still recover on attempt 1 (the 4 drops captured this
  session each recovered in 2–5 s). Persistent drops now reboot in
  2 min instead of 10. Downtime cut 5×. Device ran 27+ min uptime
  unchanged where prior firmwares always rebooted by 10–20 min.
  (3) **Diagnostics: inner `heapWatch::Phase` markers on all 14
  children of `loopWebServer`** (`ws::handleClient`, `ws::wifiRoamTick`,
  `ws::dhwSched`, `ws::heatSched`, …) — without these, every
  heap-pressure event under loopWebServer was attributed to the
  umbrella. The first dip now pinpoints `ws::handleClient` as the
  dominant chewer (browser-served dashboards alloc lwIP pbufs +
  WebServer client state). `heap_watch.cpp` also no longer latches
  after the first warning — re-emits when the running low drops by
  ≥1 KB so subsequent crash traces leave a breadcrumb trail.
  (4) **Insurance: `messages.reserve(capacity)` in
  `Packet::decode`** (`src/nasa/protocol_nasa.cpp`) — was the
  historical Crash B suspect (push_back grow loop holding
  multi_heap_internal_lock). Cheap to add even though today's
  measurement doesn't show it as the dominant pressure source.
  (5) **Root cause traced via `WiFi.onEvent()` disconnect-reason
  logging.** Captured the chain `209 (SA_QUERY_TIMEOUT) → 36 →
  4 (ASSOC_EXPIRE) → 202 (AUTH_FAIL)` on every disconnect from a
  weak-RSSI Vodafone Pro mesh AP. The first code identified
  PMF / 802.11w SA-query challenge timing out at low SNR — once
  the AP flags us, all subsequent reconnects auth-fail.
  Disabled client-side PMF via
  `esp_wifi_set_config(..., pmf_cfg.capable=false, required=false)`.
  First v7 boot ran 27.5 min uptime with zero disconnect events.
  (6) **Compressed the recovery ladder** so all three escalation
  tiers fit inside the 2-min restart window: attempt 1 = reconnect,
  attempt 2 = `disconnect + begin()` (forces fresh scan, escapes
  the "stuck on bad BSSID" trap), attempts 3+ = full radio cycle.
  Was 1-3 / 4-9 / 10+ before — too slow for the new threshold.
  (7) **Diagnostic: every disconnect event now logs reason code,
  reason name, last BSSID, channel and RSSI** in the event ring
  + serial — so future regressions land in `journalctl`-friendly
  one-line records like
  `wifi-event · DISCONNECTED reason=8 (ASSOC_LEAVE) last_bssid=… ch=…`.
  (8) **Scan-pick on wifi-recovery attempt 2.** Previously the
  recovery ladder relied on `WiFi.reconnect()` / cached BSSID; if
  the strong AP went momentary-silent (Vodafone Pro
  BEACON_TIMEOUT) the driver fell back to a far mesh pod at -84
  dBm and `wifiRoamScanAndMaybeJump` then couldn't see the strong
  AP again on its periodic scan. Recovery now does a fresh
  `WiFi.scanNetworks()` and picks the strongest matching-SSID
  BSSID, same logic as boot. Captured working in the log as
  `wifi-recovery · scan picked 18:EF:C0:0B:D3:88 @ -39 dBm`.
  (9) **Liveness probe (new) detects the "zombie WiFi" state.**
  ESP32 reports `WiFi.status()==WL_CONNECTED` to a far mesh pod
  at -84 dBm, ARP works, but TCP and ICMP both time out — and
  wifi-recovery doesn't fire because the chip thinks WiFi is
  fine. New `wifiLivenessTick()` (called every loop) probes the
  gateway via TCP-connect on ports 53/80/443 every 60 s; after 3
  consecutive failures (= 3 min of zombie) it forces
  `WiFi.disconnect(false)` so the existing scan-pick recovery
  kicks in. Cooldown of 5 min between forced disconnects keeps
  it from oscillating if the chip immediately re-associates to
  the same bad pod. Chip restart is delegated to wifi-recovery's
  own 2-min threshold; liveness doesn't restart directly.
- **AtomS3R OPI PSRAM is now operational — boot crash and runtime
  corruption both fixed** (2026-06-13). The crash that blocked OPI
  PSRAM on AtomS3R since 2026-06-05 is rooted, isolated, and worked
  around. Bisect: probe at the top of `setup()` was clean; probe at
  end was corrupt with bit 6 stuck high (0xAA → 0xEA) on PSRAM
  writeback. Trigger isolated to `initStatusLed()` — a single
  `Adafruit_NeoPixel.begin() + show()` call corrupts OPI PSRAM cache
  (interrupts-off bit-bang vs cache writeback window). `initStatusLed()`
  and `blinkLed()` removed from `setup()` (the LED was already a no-op
  in `updateStatusLed()` since 2026-06-12 from a separate RMT
  spinlock issue, so functionally a no-op change). Separately:
  `src/diag/psram_probe.{h,cpp}` now does an explicit
  `esp_cache_msync(C2M | DATA)` after the LCG test fill — previously
  ~37% of bytes failed to persist to PSRAM under load; with msync,
  100 sweeps over 105 s of uptime show **zero mismatches**. Full
  stack (WiFi + bus + BLE + MQTT + WebServer) re-enabled and stable.
  Reproducer added to `repros/atoms3r-opi-psram-coex/` as REPRO 1
  (top of setup). Implication for new features: PSRAM is usable, but
  bulk writes must be followed by `esp_cache_msync(C2M)` — naïve
  `heap_caps_malloc(SPIRAM)` + `memcpy` is racy on this chip.
- **Hot-path allocator refactor — five layers of heap pressure removed.**
  Targets the allocators that were chewing heap under sustained load:
  (1) `/api/diagnose` + `/api/live` switched from `String body +=`
  (~150 temp allocs per call) to a `ChunkBuffer` aggregator —
  fixed-size stack buffer that flushes only when near-full, so
  lwIP pbuf allocs are proportional to RESPONSE size not FIELD
  COUNT; (2) HA discovery flood uses `char payload[1024]` +
  `snprintf` instead of `String +=` chains; (3) `publishField`
  builds the MQTT topic into a 96-byte stack buffer (was 4× `String
  +=`) and gates publishing entirely during OTA; (4) new `publishFieldF`
  / `publishFieldI` helpers replace 38 `String(v, 1)` /
  `String((int)v)` value-side allocations on the bus-decode hot
  path; (5) `/api/coredump` switched from `send_P(ptr, length)`
  (which truncated at ~5.5 KB) to `setContentLength` + chunked
  `sendContent` so the full dump downloads cleanly. Validated under
  realistic dashboard load (5 s polling for 3 min): `largestBlock`
  held at 31732, no crashes. Longer-window steady-state validation
  still pending.
- **OTA-time service quiescence.** New `src/core/ota_state.{h,cpp}`
  exposes `ota_state::inProgress()`. The web server's `/update`
  upload handler raises it as RAII scope; `ha_bridge::publishField`
  and the 30-second burst-publish loop in `samsung_controller.ino`
  both bail out while it's set. Reason: an OTA streams ~2 MB of
  firmware through the WebServer, allocating lwIP pbufs +
  `Update.write()` internal buffers — if the rest of the system
  keeps publishing MQTT, parsing bus frames, and spinning sensors
  in parallel, the heap can't keep up. Multiple mid-flash crashes
  observed before this fix; first OTA after enabling it (this
  release) completed cleanly first try.
- **Host-runnable test scaffold + 12 modules under test.** New `test/`
  target builds with vanilla `g++` (no arduino-cli, no ESP32 toolchain)
  and runs in CI on Ubuntu in ~10 s per push. 405 checks across pure-
  logic modules — tariff, json_scan, dhw_scheduler::decide,
  load_comp::computeOffset, energy_cost (dailyPence + rateAtEpoch),
  reheatMinForVolume, tariff::nextOffPeakRun, octopus_agile::
  cheapestBlockOf, NASA enum/hex conversions, quiet_state::isActive,
  ha::controllerIdFromTag.
- **`src/web/web_server.cpp` shrunk from ~12,000 → ~4,250 lines** via
  the Phase C.1 route-group refactor. Each page now lives at the
  URL-shaped path in `src/web/routes/<page>.cpp` (18 files). An agent
  asked to edit `/heating` or `/config/energy` opens the right file
  directly. Build pipeline + preview server updated to follow.
- **Tap-to-toggle quiet mode + clearer "Modes" card on the dashboard.**
  Three Samsung quiet registers (0x4046 / 0x406E / 0x4129) collapse
  to one canonical `quietActive` bool exposed on `/api/live`. New
  dedicated "Modes" card between the heroes and the today summary
  explains what quiet mode does + provides a switch. Heating hero
  also gains a power switch (ON → mode=heat, OFF → mode=off).
- **Toggle treatment unified across the whole UI.** `.toggle .sw`
  switch bumped from 38×22 to 52×32 (Material 3 / WCAG-AA-friendly)
  with a ✓ icon inside the thumb when on. Every settings toggle gets
  a leading icon — power / leaf / moon / thermometer / calendar /
  server / eye-off / package — so long lists scan visually. DHW
  round power button replaced with the same switch shape; hero
  drill-in arrow moves to a bottom-right "Details →" footer.
- **MQTT cleanup: filter NASA broadcast addresses, optional device tag.**
  `XX.ff.ff` segment-broadcast addresses no longer get HA discovery
  (was creating ghost "Unavailable" entities for every real one);
  fix swept ~20 stale entities. New `mqttDeviceTag` config field for
  multi-HeatSync setups — empty by default so topics stay clean
  (`heatsync_<addr>` instead of the previous chip-suffix). Boot order
  fixed so `chipId_` is populated correctly.
- **Captive-portal background auto-retry no longer a one-shot trap**
  (2026-06-19). Original auto-retry triggered on `phase == PHASE_IDLE`,
  but a failed attempt set `phase = PHASE_FAILED` and never reset —
  so after the first failure the device sat in the portal indefinitely.
  This incident left HeatSync stranded for 24+ hours when the
  Vodafone Pro mesh blocklisted it. Fix tracks auto-vs-user-driven
  attempts, resets phase to IDLE only on failed auto-retries (user
  failures stay sticky for the UI), and adds exponential backoff
  (60 s → +30 s/attempt → 5 min cap). Proven recovering automatically
  twice in the same session — once after a USB flash, once after a
  router power-cycle.

### Changed

- **NVS persistence of all-time worst heap dip** (2026-06-05).
  `src/diag/heap_watch.{h,cpp}` now persists the all-time worst
  observed free-heap value (plus phase name, uptime at that moment,
  firmware version) to NVS namespace `heap`. Read at boot, logged
  as `EVT_I "heap · worst-ever free=N at phase=… uptime=…s fw=…"`
  and exposed on /api/diagnose as `heapWatch.allTime.{lowestFree,
  phase, uptimeSec, fw}`. Write rate-limited to once per 30 s so
  rapid-repeating deep dips don't burn flash.

  First long-uptime observation surfaced by this: after a 30 min
  session, the device hit `23,352 B free during loopRoomTempInjector`
  at uptime 1805s — significantly deeper than anything caught in
  short test runs. **loopRoomTempInjector** is the new prime
  suspect for heap-pressure investigation, not loopBle or
  loopBusF3F4 as the short-uptime snapshots suggested.

  This closes the wave-2 observability gap: now any future
  regression at long uptime is visible across reboots, in the
  boot log AND on /api/diagnose, with no poll script required.
- **Setup-time phase markers + wave-2 perf conclusions** (2026-06-05).
  Added `heapWatch::Phase` markers around every setup() step
  (setup::wifi, setup::busSniffer, setup::bus, setup::busF3F4,
  setup::mqtt, setup::haBridge, setup::ble, setup::netResource,
  setup::httpsWorker, setup::weather/updater/carbon, setup::heatPump,
  setup::dhwSched, setup::loadComp, setup::energyCost, setup::heatLoss,
  setup::dhwModel, setup::baseline, setup::webServer).

  **Findings after 5+ min of monitored runtime**:
  - The catastrophic 96-byte/2.7-KB heap dips that motivated wave-2
    DID NOT REPRODUCE on this build. IDF.minFree stabilised at
    37-42 KB with steady-state free at 76-82 KB.
  - Largest observed dip phase: `loopBusF3F4` at uptime 40.7s
    (likely sniffer-recording ramp-up). Confirmed reproducible at
    ~42 KB free — still 26 KB above the gate threshold.
  - Per-request /api/diagnose drop: ~6 KB transient. Driven by
    lwIP pbufs during TX of the ~4 KB response, NOT String build
    cost (`body.reserve(4096)` was already in place).
  - Conclusion: the original 96-byte alarm was either
    (a) pre-wave-1 baseline (the HTTPS-worker + MQTT-timeout fixes
    addressed the proximate cause), (b) a sporadic interleaved
    condition that's hard to reproduce, or (c) cumulative
    fragmentation over multi-hour uptime (we observed it after
    65 min in an older build). Worth re-checking after a long run.

  **Wave-2 priorities revised based on data**:
  - Shared TLS client pool (originally #1): DEFERRED — TLS isn't
    the heap pressure source in steady state.
  - /api/diagnose snprintf refactor: low priority — body String
    is pre-reserved, dip is from lwIP TX not String build.
  - loopBle / loopBusF3F4 allocation patterns: worth understanding
    if heap pressure returns under longer uptimes. Not urgent now.
- **Heap-pressure observability with phase attribution** (2026-06-05).
  New `src/diag/heap_watch.{h,cpp}` module + `heapWatch::Phase` RAII
  guard. Tracks lowest observed `getFreeHeap()` (not the IDF's monotonic
  minFree — that's useless after the first dip). Modules wrap heap-
  hungry regions with `heapWatch::Phase _p("net::fetch:carbon")`; if
  the heap dips while a phase is in scope, the watcher records WHICH
  phase was active. Surfaces on `/api/diagnose` as `heapWatch.{lowestFree,
  phaseAtLowest, uptimeAtLowest, ...}`.

  Sampling strategy: 500 ms periodic ticks PLUS phase ctor/dtor
  boundaries, so sub-500 ms transient dips inside short phases still
  get caught. EVT_W fires once per boot when lowestFree crosses
  16 KB. The IDF's monotonic `getMinFreeHeap()` is still surfaced
  alongside as ground truth for "have we ever been low".

  Initial production findings (the data this was built to surface):

    - Confirmed: TLS handshakes are NOT the heap pressure culprit.
      The fetchStream/fetchString paths operate in a stable ~75 KB
      free zone — gates do their job. Earlier hypothesis disproven.
    - Found: `loopBle` consistently attributes when heap is at its
      lowest during runtime — NimBLE scan callbacks allocate per
      event. ~6 KB transient drop per BLE scan window.
    - Found: `loopWebServer` shows up when handling /api/diagnose
      and similar large-response handlers. Each request causes
      ~6 KB dip — driven by `String body; body += ...` patterns
      in `handleApiDiagnose` (and likely siblings) plus lwIP TCP
      pbufs held during transmit.
    - Open: catastrophic boot-time dips (96 B observed in earlier
      uptime, 2.7 KB in this build) happen with phase=(idle) — most
      likely during setup() before any tick has fired. Need phase
      markers DURING setup to attribute (next iteration).

  Phase markers added: each main-loop tick (loopBus, loopBusF3F4,
  mqtt::loop, loopBle, loopRoomTempInjector, loopWebServer), the
  MQTT discovery flood + per-address publish, net_resource fetch
  paths, updater OTA install, and the 30 s MQTT republish burst.
- **Coredump partition + /api/coredump endpoint — agentic crash debugging**
  (2026-06-05). When the device panics (TWDT, brownout, stack overflow,
  mbedTLS assert), ESP-IDF now writes a full ELF backtrace of the
  panicking task to a dedicated 64 KB flash partition. The dump
  survives reboot and is pull-able via `GET /api/coredump` — decode
  offline with `scripts/decode-coredump.sh` to get a gdb-quality
  call stack pinning the crash to a function and line.

  Why this matters for agents specifically: with reset-reason +
  stack-watch + watchdog we know "the device crashed" and "what kind
  of crash" — but not *which function*. A coredump is a single
  artifact that answers "which function?" in one round-trip, so an
  agent debugging a remote device doesn't need USB serial logs or
  multiple iterations with extra prints. The agent pulls the dump,
  runs the decoder, and the next action is the fix.

  New module `src/diag/coredump.{h,cpp}` + endpoints:
  - `GET /api/coredump/info`  → JSON {hasDump, size, fwVersion}
  - `GET /api/coredump`       → binary ELF (Content-Disposition
                                 filename includes firmware version)
  - `POST /api/coredump/erase` → clear the partition after a successful
                                 pull

  Partition table change: `partitions.csv` adds a 64 KB coredump
  partition at 0x610000, shrinking SPIFFS by the same amount. **The
  IDF default config (`CONFIG_ESP_COREDUMP_ENABLE_TO_FLASH=y`) is
  already on in Arduino-ESP32 3.3.9's prebuilt libs**, so no custom
  lib build needed — adding the partition is sufficient. Existing
  devices that OTA up to this firmware WON'T get the partition
  (OTA only writes the app slot); a fresh USB flash is needed to
  lay it down. The IDF logs a warning on such devices and continues
  normally without dump capture.

  Validated on the first boot of the firmware with the partition
  enabled: a real TWDT trip from earlier in the dev cycle was
  captured (27,204 bytes), pulled via the endpoint, parsed
  correctly by `espcoredump.py info_corefile --core-format=raw`,
  and erased cleanly via the POST endpoint.

  macOS GDB caveat documented in `scripts/decode-coredump.sh`: the
  xtensa GDB shipped with Arduino-ESP32 3.3.9 crashes on macOS 25.x
  before producing symbolised frames (upstream Espressif issue).
  The dump itself is fine — fall back to Linux or Docker
  `espressif/idf:release-v5.5` for full decode.
- **Liveness: task watchdog + crash-loop safe mode** (2026-06-05). Two
  reinforcing additions that move us from "device wedges forever on a
  hang" to "device auto-recovers, or surfaces itself for recovery":
  - **30 s task watchdog timer (TWDT)** with `panic=true`. Main loop
    pets at the end of each iteration; the shared HTTPS worker enrols
    on dispatch entry and unenrols on completion via a RAII scope, so
    its idle queue-wait doesn't trip the timer. OTA install pets
    inside its 30-60 s firmware download loop. The TWDT is armed
    AFTER `setupWiFi()` — the cold-boot WiFi association can exceed
    30 s on slow networks, and the first build that armed early hit
    exactly this case. Reset reason on TWDT trip is captured by the
    next boot's reset-reason logger as ESP_RST_TASK_WDT (code 6).
  - **RTC-retained crash-loop counter → safe mode**. RTC slow-memory
    counter increments on each boot. If 60 s of uptime passes without
    a crash, counter clears to zero. If counter reaches 3 before the
    clear fires, the next boot enters safe mode: WiFi + WebServer
    come up normally so the operator can roll back, but BLE / bus /
    HTTPS workers / MQTT / domain models stay un-initialised — all
    candidate causes of the crash are kept out of the system.
    `/api/status` exposes `safeMode.{active,bootCounter}` so the
    dashboard can render a recovery banner.

  New module `src/diag/{watchdog,safe_mode}.{h,cpp}`. Verified on
  hardware: manual `/api/restart` reports `prev reset=software`
  (info-level); a TWDT trip from an earlier debug session reported
  as `prev reset=task watchdog — investigate` (warning-level) and
  set `safeMode · boot 2/3`. After 60 s of healthy uptime the counter
  cleared as designed (`safeMode · counter cleared`).
- **Observability: boot reset reason + per-task stack high-water-mark
  sampler** (2026-06-05). New `src/diag/` module surfaces two things
  we previously had no visibility into:
  - **Reset reason** logged into the event ring as part of `setup()`,
    not just computed lazily on `/api/status`. So when the device
    reboots unexpectedly we can see *why* in the log next boot.
    Warning-level event for panic / WDT / brownout; info-level for
    operator-initiated resets. Also handles ESP-IDF v5 reset codes
    (USB peripheral, JTAG, power glitch, CPU lockup) the old switch
    was reporting as "unknown".
  - **Stack high-water mark** sampled once a minute across all
    FreeRTOS tasks via `uxTaskGetSystemState()`. Warns when any
    non-system task's free stack drops below 1 KB; allowlists IDF
    internal tiny-stack tasks (`ipc0`/`ipc1`/`IDLE0`/`IDLE1`) to avoid
    false positives. Snapshot exposed on `/api/diagnose` as
    `stacks[]` + `stackLowestMinFreeBytes`. First production
    snapshot showed `https-worker` at 9.7 KB free out of 12 KB
    (validating the OTA-sized stack) and `mdns`/`nimble_host` at
    1.6-2.3 KB free (worth keeping an eye on).
- **Shared HTTPS worker — ~14 KB internal SRAM recovered** (2026-06-05).
  `updater`, `carbon`, and `weather` used to each spawn their own
  FreeRTOS task (12 + 8 + 6 KB stacks) even though all three
  serialised on the shared `net_resource` mutex anyway. New module
  `src/net/https_worker.{h,cpp}` runs all four job kinds (updater
  check, updater install, carbon fetch, weather fetch) on a single
  12 KB worker task with a 4-slot job queue and per-kind idempotent
  enqueue (atomic bitset — preserves the "burst of forceRefresh =
  one fetch" coalescing semantic the old `xTaskNotifyGive` pattern
  gave for free). Each module now exposes a `xxxHandleJob()`
  function the worker calls; the per-task plumbing is gone.
  Verified on hardware: `https-worker · started (stack=12288
  core=0 prio=1)` at boot, real updater HTTPS fetch completed
  through the new path with `code=200`.
- **Web UI now loads in milliseconds, not seconds** (2026-06-05).
  `/style.css` from 30 s timeouts to ~150 ms; sustained 20/20 probes
  pass over 100 s of mixed traffic. Three combined changes:
  - **Arduino-ESP32 core: 3.3.8 → 3.3.9.** PR #374 reverted the
    cache-size bumps that PR #350 had added for ESP-SR users; we
    don't use ESP-SR but our heap *was* eating that ~50 KB. On
    3.3.9, `heap.size` recovers from 246 KB to 295 KB; `minFree`
    under load went from 676 bytes (near-OOM) to ~22 KB. Counter-
    intuitive given the trend, but the right move for our workload.
  - **CSS minify before gzip** (`scripts/gzip-assets.py`). The
    `UI_BASE_CSS` blob had grown to 52 KB uncompressed / 14.5 KB
    gzipped, big enough that the device's lwIP TX queue starved
    mid-transfer on weaker WiFi links. Conservative minify (block
    comments + indentation only — no risk to selectors / values)
    drops it to 8.8 KB gzipped, ships in 2-3 TCP segments.
  - **MQTT connect timeout 3 s → 1 s** (`src/ha/mqtt_client.cpp`).
    `PubSubClient::connect()` is synchronous and ran on Core 1 — the
    same core servicing `WebServer::handleClient()`. Every reconnect
    attempt blocked the web server for 3 s, slicing any in-flight
    HTTP response. `wifiClient.setConnectionTimeout(1000) +
    client.setSocketTimeout(1)` caps a single attempt at ~1 s.
- **OPI PSRAM enable on AtomS3R — reverted, not viable** (2026-06-05).
  Originally landed 2026-06-04 with a custom-built `esp32s3-libs` +
  defconfig patch. Subsequent investigation showed the heap config
  that makes WiFi+BT safe with OPI PSRAM (`SPIRAM_TRY_ALLOCATE_WIFI_LWIP=n`)
  *also* confines WiFi/lwIP packet buffers to internal SRAM, which
  on our codebase tanks HTTP throughput. Restoring `SPIRAM_TRY=y`
  brings back the heap-corruption assert at BLE init regardless of
  cache geometry. **Both paths verified failing.** The 8 MB PSRAM is
  unused for now; revisit when upstream Arduino-ESP32 ships a fixed
  combination. Lib-builder + custom-libs infrastructure
  (`scripts/build-custom-libs.sh`, `scripts/defconfig.esp32s3.patch`)
  kept in tree but no longer triggered by `build.sh`. Full
  reasoning + measurements in ADR-008 phase 3b "2026-06-05 reversal".
- **Arduino-ESP32 core: 3.0.7 → 3.3.9** (2026-06-04). Required for
  the cache-line fix that lets ESP32-S3-PICO-1-N8R8 octal PSRAM
  initialise without trashing the heap (upstream
  [arduino-esp32#12480](https://github.com/espressif/arduino-esp32/issues/12480)).
  Toolchain now built on ESP-IDF 5.5.4. **Note for fresh checkouts:**
  pair this with the NimBLE-master pin below — Arduino-ESP32 3.3.9
  + NimBLE-Arduino 2.5.0 (the current tagged release) reboot-loops
  within seconds of boot. See ADR-008 phase 3a for the bisect.
- **NimBLE-Arduino: 2.5.0 → master `51d99b37`** (2026-06-04). The
  released 2.5.0 has a task-notification concurrency bug that
  manifests on Arduino-ESP32 3.3.x as a WebServer hang plus a Core 1
  `IllegalInstruction` panic. The fix is upstream commit `c2fd9c76`
  ("Replace task notifications with semaphores to avoid conflicts")
  but isn't yet in any tagged release. New helper:
  `scripts/install-nimble-master.sh` pins the install to the
  SHA above and re-runs idempotently — use it after every
  `arduino-cli lib upgrade` until a 2.5.1-or-newer with the fix
  ships upstream.

### Added

- **Local-secrets bake on developer builds** (2026-06-04). `build.sh`
  now generates `src/build/wifi_secret.h` from `~/.heatsync-wifi`
  (gitignored) and `src/build/api_token_secret.h` from
  `~/.heatsync-token` (hashed host-side — plaintext never enters the
  binary). On a fresh USB flash the firmware seeds WiFi creds into
  NVS as a strategy-3 fallback and syncs the API-token hash to NVS
  on every boot, so reflashing no longer drops the device into
  captive portal mode at 192.168.4.1. Critical workflow improvement
  for the ADR-008 phase-3a Arduino-ESP32 3.x migration. CI release
  runners don't carry the source files so distributed binaries are
  unaffected. See ADR-008's "Migration-workflow infrastructure"
  section for the full rationale.
- **Host-runnable test scaffold** (`test/Makefile`, `test/shims/Arduino.h`)
  + new `.github/workflows/host-tests.yml` CI gate. Adding a module
  is a single `test/test_<module>.cpp` drop-in; `EXTRA_SRCS_*` in the
  Makefile links non-header-only modules.
- **`/api/live` field `quietActive`** — canonical UI-side answer for
  the three quiet-mode registers (any-on wins, null when no register
  has reported yet).
- **`/diagnostics` "Quiet mode" group** — surfaces all three raw
  Samsung registers plus the canonical resolution, for installer-
  grade "which register is my firmware actually tracking" debugging.
- **`mqttDeviceTag` config field** + UI input on `/config/home-assistant`.
  Empty (default) → topics are `heatsync_<addr>_<field>`. Set, e.g.
  `upstairs` → `heatsync_upstairs_<addr>_<field>` so two HeatSyncs
  on one broker don't collide on HA entity unique_ids.
- **Heating power switch on the dashboard hero** — ON→`mode=heat`,
  OFF→`mode=off`. Cool/auto still selectable via the mode picker
  on `/heating`.
- **New "Modes" card on the dashboard** between heroes and Today
  summary. Currently houses the quiet-mode switch; room to add
  away / boost / eco rows later.
- **3 new icons in the sprite**: `moon`, `leaf`, `eye-off`.
- **Pure helper `ha::controllerIdFromTag`** + 22-check truth-table
  test for the optional-device-tag sanitiser.
- **`/api/bus/probe` endpoint** — agentic read/write tool for any
  NASA register. POST with `?bus=f1|f3&op=read|write&reg=0xNNNN&...`
  to issue a single raw frame and watch the sniffer for an echo.
  `bus=f3` returns 503 ("no F3/F4 bus detected") until that bus is
  wired, so an agent can query "what would this register do?"
  before the hardware exists. See ADR-006 for the writability
  map this tool exists to extend.
- **`/api/registers/known` endpoint** + `src/nasa/register_names.h`
  — 107-entry sorted msgNo→name table sourced from
  70p4z/samsung-nasa-mqtt's `nasa_messages.py`. Surfaced as
  human-readable names on the sniffer page next to each hex code,
  and used by `scripts/bus-probe.sh` so you can probe by name
  (`./scripts/bus-probe.sh f1 read INDOOR_OUTER_TEMP`) instead of
  remembering hex codes.
- **In-browser probe modal on the sniffer page** — click any row's
  hex code to open a modal showing the current cached value, with
  Read and Write controls that call `/api/bus/probe`. Write needs
  a confirm checkbox + encoding selector (raw / int16x10 / int16 /
  u16 / u8 / bool); the result panel shows the raw HTTP response.
  Pairs with `scripts/bus-probe.sh` for engineers who prefer shell.
- **`scripts/bus-probe.sh`** — diagnostic wrapper around the new
  endpoint with prefix-matched name resolution. Reads bearer from
  `~/.heatsync-token`, host from `HEATSYNC_HOST`.
- **12 new typed register reads** on `/api/live`: `indoorOuterTemp`,
  `indoorCapacityKw`, `indoorModelCode`, `fsvHeatTargetMin/Max`,
  `fsvDhwTargetMin/Max`, plus Zone 2 cluster (`tempRoomZone2`,
  `tempTargetZone2`, `waterOutletTargetZone2`, `waterOutletZone1`,
  `waterOutletZone2`). HA discovery follows. Dashboard slider
  bounds now derive from the firmware-reported FSV_1031/41 caps.
- **`docs/architecture/ADR-006-bus-register-writability.md`** —
  empirical writability map per FSV family. FSV_3xxx (DHW) and
  FSV_5xxx (installer bounds) accept writes from F1/F2. FSV_1xxx
  (user bounds), FSV_2xxx (heating curve) and FSV_4xxx (mixing /
  aux) silently swallow writes — they need F3/F4 master role.
  Captured because the heating-curve write UI looked broken; the
  writes were going out fine, the indoor unit just doesn't act on
  them. Updated 2026-05-30 with `0x4203 TEMP_ROOM` after empirical
  probing showed the IDU silently rejects class-0x80 writes there
  too — explains why `room_temp_injector.cpp`'s F1/F2 path doesn't
  influence the heat pump on this firmware variant.
- **`docs/architecture/ADR-007-external-sensor-spoofing.md`** —
  plan for making HeatSync's BLE thermometer drive the room-temp
  value the IDU acts on. Bus-master spoofing on F3/F4 ruled out
  (half-duplex collision with the real wired remote); F1/F2
  injection ruled out (empirical: silently rejected). Selected
  path: **MITM splice on F3/F4** — HeatSync sits in series
  between the MWR-WW10N and the IDU, rewrites `0x4203` payloads
  in flight with the freshest BLE reading. Fail-safe: any parse
  error → forward bytes verbatim. NTC-emulator into the remote's
  documented external-sensor input kept as a hardware-only
  alternative.
- **F3/F4 second-bus listen-only support** — new
  `src/bus/bus_f3f4.{h,cpp}` runs on UART1 (M5 Atom Tail485 on the
  Grove port, GPIO1/2) with a sniff-only `MessageTarget` so frames
  feed the sniffer cache but don't pollute HaBridge's device list
  (the wired remote would otherwise show up as a phantom indoor
  unit on MQTT). Sniffer entries carry a new `bus: "f1" | "f3"`
  tag; `/api/sniffer/recent` exposes it; the /sniffer UI gains a
  "both buses / F1/F2 only / F3/F4 only" filter dropdown and a
  bus column. `/api/bus/probe?bus=f3&op=read` returns the last
  sniffed value from the F3/F4 cache (or a clear "not observed
  yet" hint). Writes on F3/F4 still 503 — Phase 0 of ADR-007,
  transmit path lands with the MITM splice.
- **In-browser probe modal on the sniffer page** — click any row's
  hex code to open a modal with current cached value, read/write
  controls calling `/api/bus/probe`, encoding selector (raw /
  int16x10 / int16 / u16 / u8 / bool), confirm checkbox for
  writes, and a result panel showing the raw HTTP response.
  Pairs with `scripts/bus-probe.sh` for shell-preferring engineers.
- **NASA frame rewriter pre-staged for ADR-007 Phase 3** (2026-05-31):
  pure-function `nasa_rewriter::rewriteRoomTemp()` in
  `src/nasa/frame_rewriter.{h,cpp}`. Takes a raw NASA frame from the
  wired remote (class 0x50), returns either pass-through bytes or a
  frame with the 0x4203/0x4204 (TEMP_ROOM) payload swapped to the
  BLE-sourced reading — CRC + size recomputed automatically by the
  existing `Packet::encode`. NaN input short-circuits to pass-through;
  parse failures return `ParseError` *with the original bytes* so the
  bridge can forward defensively. 46-check host test
  (`test/test_frame_rewriter.cpp`) covers pass-through cases, both
  msgNo aliases, idempotent re-rewrite, raw-byte big-endian
  verification, expected-class override. Required adding a minimal
  `Serial` + `millis()` stub to `test/shims/Arduino.h` so
  `protocol_nasa.cpp` builds host-side; per-test warning relaxation in
  `test/Makefile` for the few vendored-code stylistic warnings the
  ESP32 toolchain doesn't enforce. Rewriter compiles into the firmware
  but is not yet wired into a bus loop — the UART glue lands when the
  second isolated transceiver arrives.
- **Code-review pass on the recent F3/F4 + bus-probe work** (2026-05-31):
  - **HIGH/security:** XSS hardening on the sniffer page. The row
    template was interpolating `e.source` and `e.name` (both
    server-supplied, ultimately from raw NASA bus bytes) into both
    `<td>` and `onclick='...'` attribute contexts. A malformed frame
    yielding `"`, `'`, `<`, or `>` in an address triplet could have
    escaped attribute context. Added an `esc()` helper to the sniffer
    JS that HTML-escapes the same five chars; applied at every server-
    supplied interpolation point in the row template.
  - **MEDIUM/honesty:** `room_temp_injector.cpp` now verifies actual
    TX before reporting `state=Active`. `publish_request()` only
    *queues* the frame; the bus drain happens ~200 ms later in
    `loopBus()`. If `writesEnabled` flipped off in that window the
    packet silently dropped while the injector continued reporting
    success. The state machine now waits up to 250 ms after queueing
    and checks `getTxCount()` for a delta; if no TX is observed, state
    becomes `InjectFailed`. The serial log also distinguishes
    "tx=confirmed" from "tx=FAILED (queue-drop)". Module header
    refreshed to document that the F1/F2 injection path is non-
    functional on the tested firmware variant (ADR-006) — the
    state machine + safety rails are kept as building blocks for
    the F3/F4 MITM bridge (ADR-007) which replaces this.
  - **MEDIUM/defensive:** added an explicit thread/re-entrancy
    invariant comment to `bus_sniffer.h` — both `loopBus()` and
    `loopBusF3F4()` run sequentially on the main task; the cache
    is unlocked because of that and breaks if the F3/F4 bridge
    ever moves RX to a dedicated FreeRTOS task.
  - **MEDIUM/forward-prep:** `bus_f3f4.cpp` now tracks `lastByteMs`
    even in listen-only mode — mirrors `bus.cpp` so the MITM
    transmit path (ADR-007 Phase 1+) has the `TX_QUIET_MS` gate
    already in place when it lands.
- **F3/F4 hardware-safety documentation across the codebase.**
  Discovered the destructive way 2026-05-31: F3/F4 carries a
  continuous 12 V DC supply (it powers the wired remote — confirmed
  in the MWR-WW10N service manual p. 2-4) on top of the differential
  signal. Connecting a bare M5 Atom Tail485 (or any SP485-class
  adapter) destroys its input-protection diodes within seconds.
  Documented in `config.h` (prominent ⚠ block on the F3/F4 pin
  defines), `docs/architecture/ADR-007` (top-of-doc safety section
  + three isolation options), `CLAUDE.md` (hardware-constraints
  bullet so future agents read it first), `site/.../hardware.mdx`
  (rewrote the F1/F2-vs-F3/F4 section to lead with the warning;
  also fixed the wrong "2400 baud" claim — F3/F4 runs at 9600 8E1
  same as F1/F2 on the MWR-WW10N), and `site/.../reference/fsv.md`
  (added DC-bias column to the bus comparison table). The
  recommended plug-and-play replacement is the M5Stack Isolated
  RS485 Unit (SKU U094, ~£15) — CA-IS3082W chip with 5 kV galvanic
  isolation and ±60 V common-mode tolerance, same Grove connector,
  no firmware changes needed.

### Changed

- **Phase C.1 route-group refactor** — `src/web/web_server.cpp`
  shrunk from ~12,000 to ~4,250 lines. Every page (`/heating`,
  `/hot-water`, `/schedule`, all `/config/*`, `/diagnostics`,
  `/sniffer`, etc.) lives in `src/web/routes/<page>.cpp` with its
  own `registerRoutes()`. Page-specific API handlers still live in
  `web_server.cpp` for now — they often span multiple pages.
- **Toggle CSS** (`.toggle .sw`) — 38×22 → 52×32 with 24×24 thumb;
  thumb gets a ✓ glyph when on so colour-blind users have a
  non-colour cue per WCAG 1.4.1. Every existing toggle picks this
  up; settings pages, sniffer, update, heating night uplift,
  hot-water disinfection + schedule, dashboard quiet + heating
  + DHW.
- **Dashboard hero layout** — drill-in arrow moved out of the cramped
  top-right header into a dedicated bottom-right "Details →" footer
  link. DHW power button changed from a round `.power-btn` to the
  same Material-style switch used elsewhere.
- **Quiet-mode UI** — left the Performance card title strip, now
  lives in the dedicated "Modes" card with a one-line explanation
  ("Caps the outdoor compressor's max speed for lower noise…").
  Diagnostic three-register chips moved to `/diagnostics`.
- **HA discovery boot order fixed** — `mqtt::setup()` now runs
  before `haBridge.setup()` so `chipId_` is populated before
  discovery topics are built. Pre-fix every topic was
  `heatsync__<addr>` (double underscore, empty chip slot).
- Many test-friendly extractions of pure helpers from stateful
  callers: `dhw_model::reheatMinForVolume`, `load_comp::computeOffset`,
  `energy_cost::dailyPence` + `rateAtEpoch`, `dhw_scheduler::decide`,
  `tariff::nextOffPeakRun`, `octopus_agile::cheapestBlockOf`. All
  byte-equivalent or smaller in the firmware binary.

### Fixed

- **Ghost HA entities on every NASA broadcast packet.** Addresses
  ending `.ff.ff` (e.g. `20.ff.ff`, the indoor-segment broadcast)
  were getting full HA discovery, then never received state — every
  real entity had an "Unavailable" duplicate. New filter in
  `maybePublishDiscovery()` skips broadcast addresses.
- **`preview/serve.py` 404s on per-page JS** — when the C.1
  refactor split per-page JS into separate files, the preview
  server's `ROUTES` table was stale; every demo-mode page came
  back blank-bodied because `<script src='/dashboard.js'>` 404'd.
  Now serves 18 per-page JS files.
- **`}catch(e){}` in dashboard `refresh()` documented as a known
  silent-error sink** — surfaced this when investigating why
  screenshots came back blank. Worth converting to
  `console.warn(e)` as follow-up.

## [0.9.1] - 2026-05-29

### Highlights

- **Internal: shared HTTPS resource + serialised heap budget.** The five
  HTTPS-touching modules (carbon, weather, octopus, octopus_agile,
  updater) now share `src/net/net_resource` — a single FreeRTOS mutex
  + gates + retry + BLE-pause. Two HTTPS calls used to race for the
  same ~70 KB of mbedTLS heap roughly once a day; that's gone.
  Measured improvement: `heapMinFree` during a worst-case carbon
  fetch went 9.9 KB → 40-47 KB.
- **octopus_agile now stream-parses** its 30-50 KB body, same pattern
  as carbon. Last remaining body-buffered HTTPS path is gone.

### Changed

- **`src/net/net_resource` module added; carbon/weather/octopus/
  octopus_agile/updater migrated.** Each module shrank by 60-140 lines
  of duplicated boilerplate (WiFi check, RSSI gate, heap gate, mbedTLS
  setup, retry loop, BleScanPause RAII). One canonical place to tune
  gates / timeouts / retry / logging. The `ExclusiveHttps` RAII guard
  lets the updater install loop (binary stream → `Update.write()`)
  participate in the mutex without using the fetchStream/fetchString
  shape that doesn't fit its needs. Latent BleScanPause race —
  non-ref-counted resume firing while another fetch was still
  mid-handshake — disappears as a side effect (only one
  BleScanPause is ever live at a time).
- **`src/util/json_scan` module added; per-module JSON helpers
  retired.** The `findStringField` / `findFloatField` /
  `findArrayAfter` etc. that had drifted into four near-identical
  copies across carbon/weather/octopus/updater are now one canonical
  set with a consistent bare-key API. ~110 lines removed from
  net/ modules in exchange for ~110 added in util/json_scan — net
  zero on size, big win on uniformity.
- **octopus_agile.cpp body now streamed.** Same rolling-buffer scan
  as carbon's `parseRegionalStream` — walks (valid_from,
  value_inc_vat) pairs without ever holding the 30-50 KB body
  in heap. Drops peak fetch demand from "TLS + 50 KB body" to
  "TLS + 1 KB scan buffer".

## [0.9.0] - 2026-05-29

### Highlights

- **Hardware: ported to M5 Atom S3 Lite (ESP32-S3FN8, 8 MB flash).**
  Faster MCU, native USB-CDC, 2× more flash. OTA dual-slot updates
  re-enabled with 2× 3 MB slots (1.32 MB headroom per slot vs the
  4 MB Atom Lite's "couldn't fit OTA at all"). atom_lite builds are
  no longer supported — last version was v0.8.21.
- **BLE re-enabled by default + carbon fetch stream-parses its
  response.** On the Atom Lite, BLE took ~25-30 KB of heap and the
  carbon-intensity fetch buffered its 30-50 KB body — combined they
  blew the budget, so BLE shipped off by default. On the S3 Lite
  with the new stream parser (rolling 1 KB scan buffer instead of
  whole-body String), carbon now runs cleanly even with BLE active.
  Measured under-load on real hardware: carbon fetch with BLE on
  bottoms heap at ~10 KB free at peak TLS, but completes — vs the
  guaranteed OOM the old path would have hit. BLE temperature sensors
  (Xiaomi LYWSD, ATC, BTHome, Govee) are back in play.
- Octopus tariff auto-detect — pull your account from Octopus Energy
  and auto-populate the off-peak windows for Go / Cosy / Flux /
  Intelligent. Removes the "what are my off-peak hours again?" step.
- Settings IA refactor — Integrations → Home Assistant; new Data
  sources tab for Weather, Carbon intensity and Octopus
- DHW COMBO mode — schedules hot-water at the *warmest off-peak* hour
  (cheapest electricity × highest COP at the same time)
- DHW EFFICIENCY mode + cylinder learning — schedules hot-water at the
  warmest forecast hour, learns tank volume + standing loss from data
- WiFi auto-roam + BSSID pin — picks the strongest matching AP at boot,
  no more latching onto a far mesh node at -91 dBm
- HA entity audit — mode-neutral names ("Flow temp" not "Heating flow"),
  +7 derived sensors (live COP, ΔT water, capacity used, cylinder
  volume + loss, last DHW duration, building UA)
- Settings IA split — /config/general becomes Device + Energy +
  Integrations subpages, each focused on one job
- Glycol setting for the calorimetric thermal-power calc — pick
  0/10/20/30/40 % and the W per (L/min·K) constant adjusts
- Calorimetric power now reports cooling mode correctly (|ΔT|, not 0)
- API reference row added to /config landing (Engineer tools)
- DHW schedule actively powers the tank off at window close — used
  to stop writing, so the heat pump kept reheating through peak hours

### Added

- **Octopus tariff auto-detect** — enter your Octopus API key + account
  number on /config/data-sources, click "Look up", and the device
  fetches the active tariff via api.octopus.energy and proposes
  off-peak windows + peak/off-peak rates. User confirms with "Apply
  windows" → tariffWindows[] is populated. Read-only API access only;
  the key is masked in /api/octopus/status responses and never
  returned raw. Supports Go, Cosy, Flux, Intelligent. Refuses Agile
  + Tracker with a clear explanation (those need Phase 2's separate
  half-hourly scheduler).
- **/config/data-sources** — new Settings page for *external feeds the
  device pulls from* (Weather, Carbon intensity, Octopus). Distinct
  from /config/home-assistant which is about *outbound* integration
  to the local smart-home hub.
- **Radio + checkbox CSS reset** — global `input,select` rule was
  stripping native appearance from radios + checkboxes, so the
  checked-state dot never rendered. Explicit `appearance:auto` reset
  added for `input[type=radio]` and `input[type=checkbox]`.
- **DHW EFFICIENCY mode** — heat hot water at the warmest forecast
  hour of the day for best COP. Configurable via /hot-water. Uses
  Open-Meteo's 48-hour temperature forecast (already polled for the
  weather widget) and learns the cylinder's reheat duration so the
  window opens at the right time.
- **Cylinder learning module** (`src/analysis/dhw_model.cpp`) —
  estimates tank volume + standing heat-loss from observed reheat
  cycles. Manual override via `dhwTankVolumeL` config field. Exposed
  on /api/dhw-model. Powers the EFFICIENCY-mode scheduler and the
  new HA derived sensors `cylinder_volume`, `cylinder_loss`,
  `dhw_last_duration`.
- **Baseline-capture mode** (`src/analysis/baseline.cpp`) — calibrates
  the on-die chip temp sensor against a user-captured idle baseline.
  ADR-002 explains the why; /config/device-info has a "Capture
  baseline" button. /api/baseline/start, /api/baseline/cancel,
  /api/baseline endpoints. Diagnostics now report `chipTempDeltaC`
  alongside the raw absolute reading.
- **WiFi scan + auto-roam** — at boot, scan all visible APs and pick
  the strongest matching SSID rather than reusing the last-used
  BSSID. 10-dB hysteresis + 5-min cool-down prevent flapping. UI at
  /config/integrations (WiFi card) for manual BSSID pin. New
  `preferredBssid` config field. /api/wifi/scan, /api/wifi/select,
  /api/wifi/roam endpoints.
- **/config/api route added to Settings landing** — Engineer tools
  section now lists Bus sniffer · API reference · FSV reference.
  The full endpoint reference was already at /config/api; it was
  only previously linked from inside the API-token card.
- **/api/net/probe endpoint** — DNS + TCP + TLS probe with explicit
  mbedTLS error code reporting. Used to diagnose HTTPS failures
  (heap arena fragmentation vs network).
- **Backup heater + DHW booster heater entities** — decoded from
  0x406C and 0x4087, published as HA binary sensors. Answers "why
  did my power jump above 45 °C?" — the booster engaged once the
  FSV3032 delay timer expired.
- **DHW schedule MQTT publication** — schedule state (mode, enabled,
  window start/end, inside-window flag) published every minute to
  `<prefix>/_sched/dhw_*` topics. Surfaces in HA as sensor /
  binary_sensor entities for "next scheduled DHW slot" automations.
- **HA derived sensors** — `live_cop`, `dt_water` (flow−return),
  `capacity_used` (% of rated kW), `cylinder_volume`, `cylinder_loss`,
  `dhw_last_duration`, `building_ua`. Published every 30 s.
- **Loop antifreeze % setting** on /config/device (Bus & sensors card).
  Picks the W per (L/min·K) constant used to derive thermal output
  from flow × ΔT. Pure water is 69.77 W/(L/min·K); a 30 % propylene-
  glycol mix is 62.8 — ~10 % lower, which matters for SCOP. Default
  is 0 % so existing installs keep their current numbers unchanged.
  Persisted to NVS under key `glycol`.
- **/config/device, /config/energy, /config/integrations** — three
  focused subpages replacing the single kitchen-sink /config/general
  form. /config/general now 301-redirects to /config/device for any
  old bookmarks. The Settings landing's Configuration section gains
  three tiles (Device / Energy / Integrations) with state previews.
- **Architecture decision records** under `docs/architecture/`:
  - ADR-001 heap budget + AtomS3 migration plan
  - ADR-002 on-die temp sensor calibration via baseline capture
  - ADR-003 thermal posture
  - ADR-004 two-token auth model
  - ADR-005 settings information architecture

### Changed

- **NimBLE re-enabled + `carbon.cpp` stream-parses the response.**
  Two coordinated changes on the Atom S3 Lite. (1) Carbon-intensity
  fetch swapped from `https.getString()` (allocates whole 30-50 KB
  body as a String) to `https.getStream()` + a hand-rolled rolling
  buffer parser (~1 KB peak). Same fields extracted (`shortname`,
  `forecast` array, first slot `from` timestamp); the parser keeps
  a 64-byte overlap between chunks to handle keys spanning chunk
  boundaries. (2) With body buffering gone, BLE's ~90 KB arena
  (measured higher than the ~25-30 KB the original ADR-001 quote
  assumed) now fits alongside TLS handshakes. `HEATSYNC_BLE_ENABLED`
  flipped from 0 to 1 in config.h default. Validated end-to-end on
  the bench: carbon fetch with BLE active completes with full data,
  heap bottoms at ~10 KB free at peak TLS but recovers. Carbon's
  heap-gate threshold dropped from 35 KB to 40 KB largest-block
  (the stream parser changes what's at risk: handshake + lwIP
  buffers, no longer the body). Old String-based `parseRegionalResponse`
  + `findIntField` removed (dead code).
- **Hardware platform: M5 Atom Lite → M5 Atom S3 Lite.** Single-board
  switch (no parallel atom_lite track). ESP32-PICO-D4 → ESP32-S3FN8,
  4 MB flash → 8 MB flash, CP2104 USB-Serial → native USB-CDC. Pin
  changes: status LED GPIO 27 → 35, button GPIO 39 → 41, RS485 bus
  TX/RX GPIO 19/22 → 6/5 (same Atomic RS485 base, different socket
  mapping). Partition layout: a sketch-local `partitions.csv` ships
  2× 3 MB OTA slots + ~2 MB SPIFFS on the 8 MB flash — verified by
  reading the partition table back off the device after first flash.
  Each OTA slot has ~1.32 MB headroom over the current binary, so
  there's real room for binary growth before the next OTA squeeze.
  Hardware ID gate in `updater.cpp` flipped from `atom_lite` to
  `atom_s3` so existing Atom Lite devices won't accidentally OTA an
  S3-targeted binary.
- **Settings IA: `/config/integrations` → `/config/home-assistant`.**
  The old name conflated two unrelated concerns: outbound MQTT/HA
  integration and the cloud data feeds the device consumes. Now
  Home Assistant is its own focused page, and Weather + Carbon moved
  out of /config/energy onto a new /config/data-sources tab.
  /config/integrations 301-redirects to the new URL. Settings landing
  tiles updated: "Integrations" → "Home Assistant", plus a new
  "Data sources" tile with a live "Weather · Carbon" preview.
- **NimBLE disabled by default** (`HEATSYNC_BLE_ENABLED 0`). The arena
  permanently held ~25-30 KB of heap, fragmenting the largest
  contiguous block below the ~40 KB mbedTLS needs for a TLS
  handshake. With BLE off, largest-contig went from 32 KB to
  106 KB and HTTPS to api.open-meteo.com / api.carbonintensity.org.uk
  succeeds reliably again. BLE comes back when we migrate to the
  8 MB AtomS3 (ADR-001).
- **HA entity rename to mode-neutral terms** — "Heating flow temp" →
  "Flow temp", "Heating return temp" → "Return temp", etc. The unit
  heats *and* cools, so prefixing every entity with "Heating" was
  noise. unique_ids unchanged so HA history is preserved.
- **Calorimetric thermal-power calc handles cooling mode.** Was
  clamping all negative ΔT to 0, which made cooling output always
  read 0 W. Now uses |ΔT| always (cooling, heating, and DHW-while-
  heating-mode-is-Cool). User confirmed 16.4 kW reading in DHW with
  outdoor running in Cool mode.

### Fixed

- **DHW schedule observability — Agile strip + multi-hour MQTT windows.**
  Two related bugs in the post-Agile-mode reporting path. (1) The
  `/api/dhw-schedule/status` handler only emitted `effWindow` for
  modes 2/3, so the Agile (mode 4) "cheapest block" strip on the
  DHW page silently rendered empty. (2) `dhwSchedulePublish` only
  handled modes 0 + 2 for MQTT, synthesising a 1-hour window for
  mode 0 — wrong for Cosy (3 h) and Go (5 h) — and ignoring modes
  3 + 4 entirely. The HA "DHW schedule window end" sensor lied
  whenever the device wasn't on tariff or efficiency mode. Now:
  the JSON handler emits `effWindow` for modes 2/3/4, the MQTT
  publish reuses `dhwEffWindow*` for modes 2/3/4, and mode 0 walks
  the configured off-peak hours to find the contiguous run end.
- **Octopus Agile/Tracker lookup leaves DHW in TARIFF mode.** The
  Apply path correctly cleared `tariffWindows[]` for half-hourly
  tariffs (no fixed off-peak windows to apply), but didn't switch
  `dhwSchedMode` to 4 (AGILE). Result: no windows + tariff mode →
  `isOffPeakHour()` returned false all day, load-comp tariff boost
  never fired, the energy-cost UI bucketed 100 % into peak. Apply
  now sets `dhwSchedMode = 4` whenever `r.halfHourly` is true.
- **Agile price-cache fetch silently fails on a busy heap.** The
  TLS heap-gate in `octopus_agile.cpp` was 30 KB while carbon used
  35 KB for the same response-size profile (~30-50 KB JSON). Agile
  could pass the gate, complete the handshake, then OOM on
  `https.getString()` — invisible failure, the cache just never
  populates. Bumped to 35 KB to match carbon.
- **Load-comp leaves the water-law offset stuck on disable.** Same
  family as the DHW window-close bug: when the user disabled all
  three contributing inputs (PD loop + night uplift + tariff boost),
  `loadCompTick` returned "disabled" without writing — the Samsung
  unit retained the last offset we sent (often +2-4 °C) until
  reboot, silently overheating. Now writes `water_law_offset = 0`
  once on the active→inactive transition.
- **Load-comp crash on night-only or boost-only config.** `loadCompTick`
  fetched the indoor's live state but only NULL-validated it inside
  the PD-loop branch. With load-comp PD off but night uplift or
  off-peak tariff boost on, the unguarded `s->waterLawOffset` read
  watchdog-rebooted the device on every tick until live state was
  cached. Now guarded right after `liveStateGet()`.
- **DHW schedule didn't turn the tank off at window close.** The
  scheduler wrote `power=ON` + Full target at window open, but on
  the close-of-window tick it just stopped writing — the heat pump
  kept the last-written ON state and re-heated through peak hours.
  Now actively writes `power=OFF` when outside the preferred window
  and the tank is above the hard limit. Manual `+5 C` boost is
  respected (schedule skips ticks while a boost is running).
- **HTTPS heap allocation failures.** mbedTLS handshake was returning
  `MBEDTLS_ERR_SSL_ALLOC_FAILED (-32512)` for all three external APIs
  even with apparently-fine total heap. Root cause: NimBLE arena
  (above) holding the contiguous block low. The /api/net/probe
  endpoint now reports mbedTLS error codes so the same class of
  failure is diagnosable in the future.
- **Empty-PSK credential corruption on WiFi roam.** `pp.getString("sta.pswd")`
  returns empty (raw 64-byte storage); using it for re-connect blanked
  the saved PSK in NVS. Now captures `WiFi.SSID()` + `WiFi.psk()`
  before disconnect, with `WiFi.persistent(false)` to stop the
  failed attempt corrupting NVS.
- **Captive portal WiFi scan stuck in `scan_failed_-2`.** Scan can't
  work in WIFI_AP mode; switched to WIFI_AP_STA with a full
  `WIFI_OFF` state reset + sync scan. Now completes in ~3 s.
- **HA rediscovery on re-onboard.** HaBridge now subscribes to
  `homeassistant/status` and re-publishes discovery on every
  "online" event, so re-adding the device in HA without restarting
  doesn't leave it as a duplicate.

### Removed

## [0.8.22] — 2026-05-24

### Highlights

- USB-only flashing mode by default (`HEATSYNC_OTA_ENABLED 0`) — frees
  +1.18 MB of flash for features by switching to huge_app partition
- Reverts v0.8.21's broken /api/live streaming refactor
- Adds `body.reserve()` to /api/live + /api/diagnose so the heap stops
  fragmenting on every dashboard poll

### Added

- **`src/core/features.h` with `HEATSYNC_OTA_ENABLED` flag.** Single
  source of truth for the OTA-vs-USB toggle. When `0` (default):
    - Partition scheme switches from `min_spiffs` (2 × 1.87 MB slots)
      to `huge_app` (single 3.0 MB slot). Sketch headroom goes from
      ~3 KB → ~1.18 MB.
    - `updaterTick()` and all `/api/update/*` handlers (status/check/
      install/config) compiled out. `/api/update/status` returns a
      static "OTA disabled" payload so the dashboard renders gracefully.
    - Browser `/update` file upload disabled.
    - `release-check` and `build.sh` pick up the flag automatically.
  When `1`: behaves as before. Re-enable when we land on AtomS3 (8 MB).

### Fixed

- **v0.8.21 crashed the device.** The streaming-response refactor of
  `/api/live` used `setContentLength(CONTENT_LENGTH_UNKNOWN)` +
  `sendContent()` chunked transfer in a way that interacted badly with
  Arduino WebServer's response state machine (chunk framing or empty
  initial `send()`). The crash happened within the OTA-validity window
  so the bootloader rolled back to v0.8.20 — devices were never bricked,
  just temporarily offline until power-cycle/rollback. v0.8.22 reverts
  the streaming code and keeps the originally-proposed safe path:
  `body.reserve(5120)` on `/api/live` and `body.reserve(4096)` on
  `/api/diagnose`. Pre-allocating the buffer once avoids the
  realloc-copy-free cycles that fragmented the heap, without changing
  the response-construction flow.

### Changed

- **Distribution model: USB-only.** First flash with the new partition
  scheme erases the previous OTA layout, so the device needs to be
  USB-connected and re-onboarded (WiFi creds, MQTT config, BLE
  pairings may all need redoing depending on NVS partition overlap).
  After this first flash, every subsequent change is `./build.sh
  upload` over USB. Auto-update via GitHub Pages manifest is dormant
  but the code path returns when the flag flips back to `1`.

## [0.8.21] — 2026-05-24 (yanked)

This release crashed the device. Superseded by v0.8.22. Do not install.

## [0.8.20] — 2026-05-24

### Highlights

- Hot water mode now displays correctly in Home Assistant
  (eco/standard/power/force)

### Fixed

- **`water_heater` MQTT entity showed mode as "Unknown" in HA.** The
  discovery payload declared lowercase modes (`["eco","standard",
  "power","force"]`) but the device was publishing the value with a
  capital first letter (`"Standard"` etc.), so HA couldn't match the
  state against the allowed mode set. Now the MQTT publish lowercases
  the mode string before sending — the device's own dashboard JSON
  still uses the capitalised form via `water_heater_mode_to_str`,
  unchanged.

## [0.8.19] — 2026-05-24

### Highlights

- Writes from Home Assistant now actually reach the bus (long-standing
  race in the MQTT connect sequence)
- New `./build.sh release-check` catches OTA-oversize + bad SemVer
  before tagging

### Fixed

- **MQTT writes from Home Assistant were silently dropped on every
  boot.** `mqtt::subscribe()` gates the actual `client.subscribe()`
  call on `isConnected()` — but the bridge was registering its
  command-channel subscription from inside the `onMqttConnected`
  callback, which `attemptConnect()` fires *before* flipping state
  to `Connected`. So the subscription was pushed to the local
  replay list but never sent to the broker. The next reconnect's
  replay loop did catch it, which is why writes worked intermittently
  (post-bounce) and not at all on a clean boot. Fix: register
  subscriptions in `HaBridge::setup()` so they're in the replay list
  before the first connect. Affected every writable HA entity since
  the feature shipped (climate target / mode / fan_mode, plus all
  the v0.8.17 additions).

### Changed

- **New `./build.sh release-check [vX.Y.Z]` pre-tag validator.**
  Catches the failure classes that bit v0.8.9, v0.8.17 and v0.8.17.1
  BEFORE a tag is pushed: SemVer shape, demo-coverage gate, and —
  most importantly — final `.bin` size against the real OTA install
  threshold (partition − 1 sector = 1,961,984 bytes, NOT just the
  partition size). The CI guardrail in `release.yml` is tightened
  to match.

## [0.8.18] — 2026-05-24

### Highlights

- Hotfix: v0.8.17 was too big to OTA-install; pre-gzip login page

### Fixed

- **v0.8.17 firmware could not be OTA-installed.** The final binary
  was 1,963,408 bytes — 2,672 bytes over the ESP32 OTA install
  threshold (`partition_size − 1 sector_pad` = 1,961,984). The
  device's `Update.begin()` silently rejected it with
  `errorString()=="No Error"`, the watchdog then reset, and the
  bootloader rolled back to v0.8.16. Same failure mode for both the
  device's auto-updater and the web `/update` upload path. v0.8.18
  shrinks the binary by ~5 KB by gzipping `LOGIN_HTML` (previously
  the only HTML page served raw because of a runtime `%ERR%` token
  replace) — the error indicator is now a hidden `<div>` toggled by
  a 1-line inline `<script>` that reads `?error=1` from the URL.

### Changed

- **`LOGIN_HTML` is now pre-gzipped like every other page.** The
  runtime `body.replace("%ERR%", …)` is gone; error state is purely
  client-side. `handleLoginPage()` is now a 1-line call to the
  shared `sendHtml()` helper. `scripts/gzip-assets.py` no longer
  needs to special-case LOGIN_HTML out of the pipeline.

## [0.8.17] — 2026-05-24

### Highlights

- MQTT now exposes one HA device ("HeatSync") instead of two
- DHW power / target / mode now editable from HA (water_heater entity)
- Water-law offset + flow target now writable as HA `number` entities

### Added

- **`water_heater` MQTT entity for DHW.** Groups power on/off, target
  temperature (30–65 °C) and mode (eco/standard/power/force) into one
  HA card, mirroring the device's own dashboard. State streams off the
  existing `dhw_target` / `dhw_mode` / `water_heater` topics; commands
  arrive on `<prefix>/<addr>/set/{dhw_power,dhw_target,dhw_mode}`.
- **`number.water_law_offset` MQTT entity.** Slider ±5 °C in 0.5 °C
  steps that shifts the active heating curve — same control surfaced
  in the device's Heating page.
- **`number.flow_target` MQTT entity.** Direct flow-temperature
  override (15–65 °C) for installs running fixed-flow rather than
  curve-driven heating.

### Changed

- **MQTT discovery now groups all entities under one HA device.**
  Previously every NASA bus address (indoor 20.00.00, outdoor 10.00.00)
  produced a separate HA device card, so the climate widget lived on
  one tile while the outdoor energy/temperature sensors lived on
  another. `device.identifiers` is now `heatsync_<chipId>` for every
  entity, and the device's friendly name is "HeatSync". Per-entity
  `unique_id`s still include the address suffix, so no entity IDs
  change — HA will just re-parent existing entities under the new
  combined device.
- **Climate entity name changed from "Climate" to "Heat pump."**
  More descriptive label now that it's the room-temp control inside
  the unified HeatSync device.

### Fixed

### Removed

## [0.8.16] — 2026-05-23

### Highlights

- Sensors page renders correctly with paired-but-silent sensors
- Settings page visually grouped into 4 sections
- "Reconnecting…" banner no longer false-fires on non-polling pages
- Docs site sidebar no longer duplicates above content on desktop

### Fixed

- **`Reconnecting… last update N s ago` banner false-fired on
  non-polling pages.** v0.8.13's logic showed the banner after 10 s
  of no successful `/api/*` calls — but pages like `/config/general`
  don't poll at all after their initial config fetch, so the banner
  appeared spuriously every time you sat on the page for a moment.
  Rewritten to only show when the **most-recent** `/api/*` attempt
  actually failed (transport error OR non-2xx response). Tracked
  via a new `lastFailedAt` timestamp compared against `lastOk`.

- **Sensors page rendering when a paired sensor has no live
  reading.** Carried over from v0.8.15 (where the standalone
  release was tagged but not yet rolled out). `Number.isFinite()`
  instead of loose `isFinite()` to handle `null` temperature /
  humidity / battery on paired-but-never-seen sensors.

- **Docs site sidebar duplicated above the content on desktop.**
  Starlight 0.39 emits both a `.sidebar-pane` (the working desktop
  left-rail) AND a `nav.sidebar` (the mobile drawer). On desktop
  both were visible at once and the full-width mobile drawer
  pushed the main content below it. Added an explicit
  `nav.sidebar { display: none }` at `min-width: 50em` so only
  the rail shows. (Reproduced at e.g.
  `/heatsync/dhw-schedule/#hysteresis`.)

### Changed

- **`/config/general` visually grouped into 4 sections.** Same URL,
  same 8 cards, but with section headers (`Identity & access`,
  `Energy`, `Integrations`, `Bus & advanced`) so it's easier to
  scan than a wall of unrelated cards. Full per-section subpage
  split (`/config/tariffs`, `/config/weather`, etc.) is scoped as
  v0.9.x once the AtomS3 (8 MB) drop-in lands and there's flash
  headroom for the extra HTML.

## [0.8.15] — 2026-05-23

### Highlights

- Sensors page no longer renders blank when a paired sensor is silent

### Fixed

- **Sensors page rendered empty when a paired sensor had no live
  reading yet.** A paired-but-never-seen sensor — restored from
  NVS on boot — has `temperatureC: null` in `/api/ble/sensors`
  until the first broadcast arrives. The page's `sensorRow()`
  used loose `isFinite(s.temperatureC)` to decide whether to
  call `.toFixed(1)`, but `isFinite(null)` returns **true** in
  JavaScript (because `Number(null) === 0`) — so the next line
  hit `null.toFixed()` and threw. The page's refresh wrapper
  swallowed the error in `try/catch{}`, and #paired and #unpaired
  divs both stayed empty regardless of how many sensors were
  actually paired.

  Fix: replace the three `isFinite(...)` calls in `sensorRow`
  with strict `Number.isFinite(...)`, which returns `false` for
  `null`. Confirmed via puppeteer against the live device that
  the page now renders both paired sensors correctly.

## [0.8.14] — 2026-05-23

### Highlights

- BLE scanner now reliably resumes after each HTTPS call
- /api/diagnose shows live scanner state (scanning, rawAdvCount)
- Carbon-intensity retries on transport errors, same as the updater

### Fixed

- **BLE scanner stayed silently stopped after the first HTTPS call.**
  v0.8.13's `BleScanPause` called `scanInstance->start(0, false)`
  on destruction but ignored the return value. When the NimBLE host
  was still in a transient "stopping" state from the just-prior
  `stop()`, `start()` returned false and the scanner stayed off
  until reboot. Reported as "sensor reading went stale after a few
  minutes." Fix: retry `start()` up to 5× with 50-250 ms back-off;
  log a warning to the event log on persistent failure.

- **Carbon-intensity polls still failing with `code=-1`.** v0.8.13's
  BLE-pause fix covered the manifest poll (small body, fast) but the
  carbon endpoint returns ~30-50 KB of forecast JSON, sensitive to
  the same heap-pressure that `getString()` hits during body
  allocation. Carbon now does the same 3-attempt retry-with-back-off
  the manifest path uses (500 ms / 1000 ms gaps between tries) and
  logs heap + largest-block on each failure.

### Added

- **BLE scanner diagnostics in `/api/diagnose`.** New fields under
  `"ble"`: `"scanning"` (bool — `scanInstance->isScanning()` at
  query time), `"rawAdvCount"` (every onResult invocation
  regardless of decoder match — non-zero rising confirms the radio
  is hearing traffic), `"lastAdvAgeMs"` (ms since most recent
  callback). Smoking-gun symptom of the v0.8.13 bug was
  `rawAdvCount` stuck at zero; this surfaces that state remotely
  without USB serial.

## [0.8.13] — 2026-05-23

### Highlights

- Update check + carbon + weather no longer fail with HTTP -1
- BLE pauses briefly during HTTPS calls to free TLS handshake heap
- Update poller retries 3x with back-off on transport errors

### Fixed

- **`HTTP -1 (body 0)` on the firmware update check.** Outbound
  HTTPS calls (manifest poll, carbon-intensity, weather) were
  hitting the `code = -1` transport-error symptom intermittently
  on BLE-enabled builds. Root cause: mbedTLS handshake needs
  ~16-24 KB of contiguous heap, but NimBLE permanently holds
  ~50-70 KB, and on the 4 MB Atom Lite with long uptime the
  remaining heap is fragmented enough that the allocation
  sometimes fails silently → `code = -1` on the GET.

  Two-part fix:

  1. **BLE pause around every outbound HTTPS call.** A new
     `BleScanPause` RAII helper (in `src/ble/ble_sensor.h`)
     calls `NimBLEDevice::getScan()->stop()` on construction,
     `start(0, false)` on destruction. Wrapped around
     `updater.cpp` (manifest check + binary download),
     `weather.cpp` (Open-Meteo polls), and `carbon.cpp`
     (carbon-intensity polls). The scan pause frees the radio
     time-slice + reduces concurrent heap pressure during the
     TLS handshake. No-op when `HEATSYNC_BLE_ENABLED = 0`.

  2. **Manifest check now retries 3× with back-off** (500 ms,
     1000 ms). Each attempt creates a fresh `WiFiClientSecure`
     so the previous handshake state is fully gone before the
     next try. Failure paths log `heap=N largest=M` so we can
     see if heap pressure is the cause when it does happen.

  The same fix applies to the 1.96 MB firmware-binary download
  on Install — BLE pause is critical there since the download
  takes ~30 s and any handshake or read failure mid-stream means
  the install rolls back. Pausing BLE for the duration is the
  same pattern the now-removed ArduinoOTA hooks used to apply.

## [0.8.12] — 2026-05-23

### Highlights

- BTHome v2 sensors now supported alongside ATC1441 + Govee
- Sensor rows show which protocol each device is broadcasting on

### Added

- **BTHome v2 sensor support.** Modern open IoT-sensor BLE format
  on service-data UUID `0xFCD2` — the default for current ATC /
  PVVX firmware, and what Home Assistant ships natively. The
  decoder walks the type-length-value object stream and extracts
  temperature (0x02), humidity (0x03), and battery (0x01); other
  defined IDs are skipped past by their fixed length. Encrypted
  packets (info byte bit 0) are not yet supported — they need a
  bind key per sensor. Unencrypted BTHome v2 is what 99 % of DIY
  thermometers ship with.

- **Protocol label on every sensor row.** The Sensors page now
  shows which wire format each device is broadcasting on:
  *Xiaomi · ATC1441*, *BTHome v2*, *Govee H5075*. Helps diagnose
  the "I flashed ATC but it's not appearing" situation — the
  firmware sees the packets but the format mismatch was invisible.

### Changed

- The Sensors page intro now mentions BTHome v2 explicitly:
  *"Supports Xiaomi LYWSD03MMC (ATC1441 or BTHome v2 firmware),
  Govee H5075, and any other BTHome v2 broadcaster."*
- Demo BLE sensor list updated: shows one BTHome v2, one ATC1441,
  one Govee, so the protocol labels are visible on the docs demo.

## [0.8.11] — 2026-05-23

### Highlights

- BLE sensors enabled — pair Xiaomi LYWSD03MMC or Govee H5075
- FSV reference table moved off the device to docs (clicking opens docs)

### Added

- **BLE sensor support is on by default.** Same feature that v0.8.9
  tried to ship but the OTA-flashable binary overflowed the
  partition. This release makes the headroom by dropping the
  on-device `/fsv` reference page (see Removed). Pair sensors from
  Settings → Sensors; once paired, the latest reading feeds into
  the heat pump as room-temperature feedback (`VAR_in_temp_room_f`)
  with stale-broadcast watchdogs and wired-remote-override
  fallbacks. Supports Xiaomi LYWSD03MMC (ATC custom firmware) and
  Govee H5075.

  Final `firmware.bin` is 1,957,008 bytes — under the 1,966,080-byte
  OTA partition by 9 KB. The release-workflow size guardrail
  (added in v0.8.10) verifies this on every build.

### Removed

- **`/fsv` reference page is no longer rendered on-device.** The
  full FSV register catalogue (~24 KB of static lookup HTML) lived
  on the device for offline browsing, but the same content is on
  the docs site at `/heatsync/reference/fsv/` and updates more
  often than the firmware. Bookmarks / `/fsv` requests now `302`
  to the docs page; the engineer subtab's "Reference" link opens
  the docs site in a new tab. The **live FSV-value APIs**
  (`/api/fsv/*`) are unchanged — engineers can still poll current
  values via the bus sniffer or via curl. Freed ~8 KB of flash,
  which is what unblocks BLE on the 4 MB Atom Lite.

## [0.8.10] — 2026-05-23

### Highlights

- Fixes broken OTA install introduced by v0.8.9
- BLE temporarily disabled — needs more flash headroom than Atom Lite has

### Fixed

- **v0.8.9 OTA install failure ("Update.begin: Bad Size Given").**
  v0.8.9 enabled BLE on the 4 MB Atom Lite based on a 99.7 %
  arduino-cli "Sketch uses" reading, but the actual `firmware.bin`
  (with ESP32 image-header + segment-metadata + sector-alignment
  overhead on top) ended up 288 bytes OVER the 1,966,080-byte
  min_spiffs OTA partition. `Update.begin()` correctly rejected
  the download on every device, rolling back to the previously-good
  v0.8.8. **No devices were harmed** — rollback happened before
  any flash was written — but every device polling for updates would
  have hit the same failure on its next 24 h check.

  Two parts to the fix:

  1. **`HEATSYNC_BLE_ENABLED` reverted to 0** on the Atom Lite
     build. The slider-widget dedup + ArduinoOTA strip stay; just
     the BLE flag flips back. Firmware lands at ~87 % flash again
     and OTA-installs cleanly.

  2. **New release-workflow guardrail.** The build now fails loudly
     if `firmware.bin` exceeds the 1,966,080-byte OTA partition,
     and warns above 98 %. This is the check that should have
     caught v0.8.9 before it shipped. arduino-cli's "Sketch uses
     N %" reports SKETCH size against the partition, not `.bin`
     size — there's ~6 KB of header overhead the report doesn't
     account for.

  The v0.8.9 GitHub Release has been deleted; the Pages manifest
  now serves v0.8.10. Future devices auto-update straight from
  v0.8.8 → v0.8.10, skipping the broken v0.8.9 entirely.

- **Hardware page corrected.** The v0.8.9 claim that "BLE fits
  on Atom Lite with 5 KB headroom" was wrong on the partition-vs-
  sketch axis. Page now says BLE needs the AtomS3 (8 MB) drop-in
  upgrade until either the firmware sheds ~6 KB more, or
  PlatformIO + a trimmed NimBLE sdkconfig lands.

## [0.8.9] — 2026-05-23 — **WITHDRAWN, OTA-unflashable**

> This release shipped a `firmware.bin` that was 288 bytes over the
> 1,966,080-byte OTA partition. Every device that tried to install
> it got `Update.begin: Bad Size Given` and safely rolled back to
> v0.8.8 without writing any flash. The GitHub Release + Pages
> manifest are superseded by v0.8.10. Notes below are kept as
> historical record of what v0.8.9 *intended* to do — the
> ArduinoOTA removal + slider-widget dedup are still in main; only
> the BLE enable was reverted.

### Highlights

- BLE sensor support enabled — pair Xiaomi LYWSD03MMC or Govee H5075
- Pair from Settings → Sensors; the heat pump uses it as room temp
- ArduinoOTA (the unreliable second update path) removed

### Added

- **BLE passive scanner + room-temperature injection are now
  on by default.** The code has been in the firmware since v0.4
  but was compile-gated off to save flash. The
  `🎨 refactor: drop ArduinoOTA + dedup slider widget` commit
  freed ~10 KB, exactly enough to enable
  `HEATSYNC_BLE_ENABLED = 1` in `config.h`. Pair sensors from
  Settings → Sensors. Once paired, the latest reading is
  injected as the heat pump's room-temperature feedback
  (`VAR_in_temp_room_f`), with stale-broadcast watchdogs and
  wired-remote-override fallbacks. Supported hardware: Xiaomi
  LYWSD03MMC (ATC custom firmware) and Govee H5075.
- Hardware page updated to reflect that the 4 MB Atom Lite now
  ships with BLE on (with the caveat that it's ~99.7 % full —
  any large future feature, including the planned F3/F4 second-bus
  support, will require either NimBLE config trimming via
  PlatformIO or an AtomS3 (8 MB) hardware upgrade).

### Changed

- **Slider widget consolidated to a single source.** The
  SmartThings-style ± + range-input slider was previously
  copy-pasted across the dashboard, heating-detail and hot-water-detail
  pages — three near-identical copies of `renderTargetSlider`, the
  input/change/click event handlers, and supporting wiring. Hoisted
  out to a new `UI_HELPERS_JS` PROGMEM blob served at `/heatsync.js`,
  loaded once by every page via `UI_HEAD`. Each page keeps its own
  page-specific `writeTargetWithHold` for the hold-state routing.

### Removed

- **`ArduinoOTA` (espota, UDP port 3232) is gone.** It was the
  legacy second OTA path — `CLAUDE.md` already noted it "fails
  reliably over Tailscale or the iPhone hotspot." The HTTP OTA
  path (`/update`, what `./build.sh ota-http` and the in-app
  auto-updater use) is the supported path and is unaffected. Frees
  ~9.5 KB of flash, which is what allowed enabling BLE on the
  4 MB Atom Lite.

## [0.8.8] — 2026-05-23

### Highlights

- Override inputs (hot water + heating) no longer reset mid-edit
- Error messages now appear as quiet toasts, not blocking pop-ups
- Weather + carbon forecast graphs are now tappable on mobile
- Dashboard goes 2-column on iPads + landscape + desktop
- Banner warns when the page can't reach the device
- Page navigation feels instant — primary tabs are prefetched
- Respects "reduce motion" — animations disable on that OS setting
- Remembers your week-panel unit + faults-page search across sessions

### Added

### Changed

- **`prefers-reduced-motion` support.** All UI animation
  (toast slides, chart-tooltip fades, connection-banner pulse,
  edit-guard transitions, future ones) now respects the OS-level
  "reduce motion" preference. Single canonical override block at
  the bottom of the stylesheet — anything with an `animation` or
  `transition` drops to 0.01 ms duration when the user has motion
  disabled. Accessibility win for vestibular-sensitive users.

- **`localStorage` for UI preferences.** Promoted `weekUnit` and
  `weekRange` from `sessionStorage` (lost on tab close) to
  `localStorage` so explicit choices stick across sessions. Added
  the same memory to the faults-page search query — the catalog
  is dense and users often refine a search over several visits;
  resetting to blank every time was a paper cut. Cleared
  automatically when the user empties the field.

- **Chart polish.** Two small bugs from the tap-to-inspect feature
  that landed in this sweep: chart dots were at `opacity:.32` —
  too faint against the cyan line — bumped to `.45`. And the
  tooltip pill didn't clamp to viewport edges, so tapping the
  rightmost point on a 414 px screen clipped the label off.
  Now clamps to `[tipW/2 + 8, innerWidth - tipW/2 - 8]`.

- **Landscape / tablet layout.** The phone-first single-column UI
  wasted ~80 % of horizontal space on iPads, landscape phones, and
  any desktop browser. At ≥900 px the `.app` column widens from
  32 rem to 58 rem and the dashboard's two hero cards (Hot Water +
  Heating) sit side-by-side via a new `.hero-row` grid. Below
  900 px the layout falls back to the original single-column
  stack, so phones are unchanged.

- **Idle-time prefetch of primary nav.** After first paint, the
  browser prefetches `/heating`, `/hot-water`, `/insights`,
  `/diagnostics`, `/config` via `<link rel='prefetch'>`. Combined
  with the firmware's 30 s HTML cache headers, tab switches feel
  instant instead of 200–500 ms. Skipped on docs `/demo/` paths
  to avoid 404 spam against the static site.

- **Connection-loss banner.** Polling refreshes used to silently
  fail when the device became unreachable — the UI just stopped
  updating. Now `window.fetch` is wrapped so every `/api/*` call
  marks a `lastOk` timestamp; if no API call has succeeded in
  > 10 s, a slim red banner appears below the app bar with a
  pulsing dot and a "last update N s ago" label. Hides
  automatically on the next successful response.

- **Tappable forecast graphs.** The 24 h weather and grid-carbon
  panels on the home page previously relied on SVG `<title>` hover
  hitboxes, which only fired on desktop mice — on touch screens
  the line was inspectable only by its shape. Now every data point
  is a faint dot that brightens on hover/tap; a vertical guide
  tracks the cursor and a pill above the chart shows the bound
  label (e.g. "20:00 · 5.5 °C", "06:30 · 92 gCO₂/kWh"). Mechanism
  is a generic `UI_CHART_INTERACT` script in `UI_HEAD` — any future
  `<svg class='chart' data-chart-points='...'>` becomes interactive
  for free.

- **Replaced 20 `alert()` pop-ups with toast notifications.** Every
  error path across the device UI (DHW/heating target writes, mode
  switches, boost, schedule save, OTA install, etc.) now surfaces
  as a small dismissible toast at the bottom of the screen instead
  of a blocking browser pop-up. Three styles — info, success,
  error — with coloured accents matching the brand palette. Sticks
  for 4–6 s, tap to dismiss early, stacks if multiple fire at once,
  and sits above the mobile bottom nav rather than behind it. Lives
  in `UI_BASE_CSS` (style) + `UI_TOAST` macro in `UI_HEAD` (the
  `toast()` helper).

### Fixed

- **Override inputs no longer reset mid-edit.** The 2 s polling
  refresh on the dashboard, heating detail and hot-water detail
  pages re-rendered every card on every tick — which clobbered any
  slider you were dragging or number field you were typing into,
  including the hot-water target temperature. Generalises the
  earlier `legionellaEditing` / `curveEditing` one-off guards into
  a single `isUserEditing()` predicate (slider mid-drag OR focused
  form input) wired into UI_HEAD so every page benefits. Refresh
  resumes the moment you release / blur.

### Removed

## [0.8.7] — 2026-05-22

### Highlights

- Desktop top tabs now match the mobile bottom-nav: + Insights
- Same four destinations across every viewport

### Changed

- **Desktop top-tab row** updated from `Home / Settings / Engineer`
  to `Home / Insights / Engineer / Settings` — same four
  destinations as the mobile bottom-nav, same order. Insights was
  previously only reachable via the Engineer sub-tabs on desktop
  while mobile users could jump straight to it; that mismatch is
  now gone. preview/extract.py mirror updated too.

## [0.8.6] — 2026-05-22

### Highlights

- Hover the weather + carbon charts to read exact hour-by-hour values
- Firmware page simplified — clearer "up to date" status, fewer cards

### Changed

- **`/config/firmware` reorganised**, 5 cards → 3. Status card now
  shows the version big with a "Check now" button inlined; "up to
  date" chip appears in the title when no update is offered (positive
  feedback instead of the silent hidden panel). The standalone
  "Force a check" card removed (button inlined). "Settings" renamed
  to "Auto-update preferences" with clearer copy. Hero subtitle
  rewritten to lead with the benefit (self-updating, auto-rollback,
  no opaque cloud) rather than the manifest-hosting plumbing.

### Added

- **Hover tooltips on the dashboard weather + carbon charts.** Every
  data point gets an invisible hit-rect with an SVG `<title>` showing
  the value + time. Hover the carbon chart at the 14:00 column →
  browser pops up `14:00 · 180 gCO₂/kWh`. Same on the weather chart.
  24 columns on weather (hourly), 48 on carbon (half-hourly). Updated
  each chart's `aria-label` to mention the interaction so it's
  discoverable for screen readers too. Touch caveat: native SVG
  `<title>` doesn't fire on touch — mobile users still see the
  curve + min/max chip + greenest-window callout.

### Notes

- Flash: 1,680,909 / 1,966,080 bytes (85.5%). +704 bytes since 0.8.5.

## [0.8.5] — 2026-05-22

### Highlights

- In-app release notes — Update card now lists what's new inline
- Less hopping to the docs site to see what an update contains

### Added

- **Inline release notes in the manifest.** The release workflow
  now extracts a per-version `### Highlights` subsection from
  `CHANGELOG.md` and embeds it in `manifest.json` under a new
  `notes` field (newline-separated bullets, JSON-safe via `jq`).

- **Renders in two places.** The dashboard's update banner gains
  a bullet list under the version chips. The
  `/config/firmware` page shows the same bullets in a callout
  next to the existing "Full release notes →" link, which still
  deep-links to the docs-site changelog for the long-form prose.

  Authoring: each `## [X.Y.Z]` CHANGELOG entry can optionally
  open with a `### Highlights` block of `- ` bullets. The
  Unreleased section now carries a template comment with the
  expected style ("under 80 chars, user-facing").

  Backwards-compat: older devices polling the new manifest
  ignore the unknown `notes` field. Newer devices polling an
  older manifest see an empty string and hide the panel. No
  schema migration.

  Flash + RAM: +1.1 KB flash for the HTML/JS render; +512 bytes
  RAM for the `UpdateInfo.notesBody` char buffer.

## [0.8.4] — 2026-05-22

### Highlights

- Heating schedule heatmap — 7-day × 48-half-hour visual grid
- Cells colour-coded by setpoint, "now" line ticks every minute


### Added

- **Heating schedule heatmap.** The `/schedule` page now shows a
  7-day × 48-half-hour grid at the top — each cell coloured by the
  setpoint that would apply at that time (cooler than default →
  blue tint, default → neutral grey, warmer → red tint). Adapts
  its colour scale to the actual setpoint range so a 18–21 °C
  schedule shows visible contrast. A vertical accent line marks
  "now"; hover any cell for a `Mon 06:30 · 19.5 °C` tooltip.

  Same block-matching logic the device uses server-side, so the
  visualization is faithful to runtime behaviour — overlapping
  blocks resolve top-down, wrap-around-midnight windows render
  correctly, and disabled blocks are invisible. Re-renders live
  as you edit the block list below, and ticks the "now" line
  every minute.

  Read-only for v1; drag-to-edit on the grid is a follow-up.

  Flash impact: +2.6 KB (1,676,765 → 1,679,357 / 1,966,080
  = 85.4 %).

## [0.8.3] — 2026-05-22

### Changed

- **Per-mode-per-tariff cost tracking.** v0.8.2 fixed the legend
  arithmetic by deriving an effective £/kWh from the day's actual
  total, but every mode (Heating / Hot water / Defrost / Standby)
  still got priced at the *same* day-blended rate. That meant a
  100 %-off-peak DHW run and a 100 %-on-peak heating run would
  both be priced at the average of the two — over-pricing the
  cheap stuff and under-pricing the expensive stuff in roughly
  equal measure.

  v0.8.3 splits each mode by tariff at the time of use. The
  accounting now has 8 buckets (4 modes × peak / off-peak) instead
  of 4. The dashboard legend prices each mode at its true tariff
  blend — Hot water that ran on Octopus Cosy at 04:00 is priced
  at the 8 p/kWh off-peak rate; Heating that ran at 19:00 pays the
  30 p/kWh peak rate.

  Backwards-compat: the JSON response at `/api/cost/status` still
  exposes the legacy `heatingKwh` / `dhwKwh` / `defrostKwh` /
  `standbyKwh` sums (derived from the 8-cell split), so anything
  reading the old shape keeps working. The 8 new fields
  (`heatingPeakKwh`, `heatingOffPeakKwh`, …) sit alongside.

  Migration: devices upgrading from v0.8.2 or earlier have no
  per-tariff history. On first load, the old per-mode totals are
  split using the day's peak / off-peak proportion as a one-time
  estimate. Self-corrects fully at the next day rollover (within
  24 h).

  NVS impact: +8 keys (4 floats × 2), ~32 bytes. Day-rollover log
  still emits the same shape it always did.

  Flash impact: +2.4 KB (1,674,357 → 1,676,765 / 1,966,080 = 85.3 %).

## [0.8.2] — 2026-05-22

### Fixed

- **Dashboard Today-cost legend** could overshoot the displayed
  total when most usage was off-peak. The per-mode pence
  (Heating / Hot water / Defrost / Standby) was computed using the
  flat midpoint of peak + off-peak rates as a label-cost estimate,
  so a 3.4 kWh DHW run on the cheap rate would display as `65p`
  even though the device's true cost was ~`28p` (legend total of
  `9p + 65p + 2p = 76p` against a `Today £0.28` headline).

  The legend now derives its effective rate as
  `todayPence / totalKwh` — the actual blended £/kWh for the day —
  so the per-mode pence always sums to the headline total and
  cheap-rate buckets are priced honestly. Note: this is still a
  *blended* attribution (per-mode-per-tariff splits aren't tracked
  yet); per-mode pence are proportional to per-mode kWh × the
  day's effective rate, not the true mode-specific tariff blend.
  That deeper accounting needs new persistence and is queued for
  a later release.

## [0.8.1] — 2026-05-22

### Changed

- **Cleaner version labels in the UI.** Untagged dev builds get
  stamped with the full `git describe` output (e.g.
  `v0.7.2-5-ga4e3bec-dirty`) which reads awkwardly inside small
  badges and chips. The display layer now strips the
  `-<commits>-g<sha>(-dirty)?` suffix, so a dev build that was
  previously labelled `v0.7.2-5-ga4e3bec` now reads simply as
  `v0.7.2`. Applied to three places:

  - Settings hub firmware row preview — also now reads
    `v0.8.1 · up to date` when current, or `v0.8.0 → v0.8.1` when
    an update is available (was `v0.8.1 · update available` before).
  - Dashboard's update banner — both "current" and "latest" labels.
  - `/config/firmware` (formerly `/update`) page — current and
    available version chips.

  Underlying APIs (`/api/update/status`) still return the full
  string, and the SemVer compare logic that decides whether a
  newer release exists already ignored the suffix. This change is
  display-only.

### Fixed

- Release pipeline race-safe push (already in v0.7.2 fast-follow,
  noted here for completeness).

### Note on the v0.8.0 tag

The v0.8.0 tag and its release artefact (firmware.bin on GitHub
Pages) are intact and serve a working binary — but the source-side
tag points at an orphan commit from before a workflow-fix rebase.
Any local build from `main` therefore can't `git describe` its way
back to v0.8.0 and falls back to `v0.7.2-N-g<sha>`. v0.8.1 is
tagged at the current `main` HEAD so this fixes itself going
forward; v0.8.0's released binary continues to work for anyone
who installed it.

## [0.8.0] — 2026-05-21

### Added

- **Settings hub at `/config`.** The Settings tab now lands on a
  scannable hub with three sections — Device, Maintenance, Engineer
  tools — plus a prominent Sign out button at the bottom. Each row
  shows a state preview ("v0.7.1 · update available", "1 sensor",
  "Living room") so users can scan without diving in.
- **URL hierarchy under `/config/*`**:
  - `/config/general` — the legacy single-page form (everything that
    was on `/config` before — About, API token, Tariffs, Weather,
    Carbon, HA, MQTT)
  - `/config/firmware` — formerly `/update`
  - `/config/sensors` — formerly `/ble`
  - `/config/device-info` — formerly `/system`
- **"← Settings" back-link** at the top of every `/config/*` subpage
  so desktop users have an explicit return path; browser-back still
  works as expected.

### Changed

- **The `⋯` overflow menu in the top-right is gone.** Six items
  used to live there (FSV reference, Sniffer, System, Update, BLE
  pairing, Sign out) — half of them duplicates of the Engineer
  subtabs, half of them orphans. They now have proper homes under
  `/config/*` (Sign out moved to the bottom of the Settings landing,
  Engineer tools surfaced in their own Settings section).
- **Bottom-nav Settings tab** now highlights on `/config` and every
  `/config/*` subpage. The active-link matcher uses prefix matching
  with a guard so the Home tab (`data-nav='/'`) still only highlights
  on `/` exactly.

### Fixed

- **Dashboard update banner uses the full progress overlay** (also
  in v0.7.2). Clicking Install on the home page now redirects to
  `/config/firmware?install=auto` instead of running a minimal
  inline flow. When an install is already in progress, the banner
  shows "View progress →" and links to the live overlay without
  triggering a second install.

### Notes

- The per-card subpage split for `/config/general` (turning the
  single-page form into proper `/config/device`, `/config/tariffs`,
  etc.) is deferred to a later release. The JS handlers are tightly
  coupled and the per-card extraction is its own focused piece of
  work. The hub UX, ⋯ deletion, page renames and 301 redirects all
  land regardless.
- Old URLs (`/update`, `/ble`, `/system`) return 301 redirects to
  the new `/config/*` URLs. Bookmarks keep working. The `/update`
  POST upload endpoint (used by the release workflow) stays put.
- Firmware flash usage: 1,673,605 / 1,966,080 bytes (85.1%) —
  +1.3 KB over v0.7.2, comfortable runway still.

## [0.7.2] — 2026-05-21

### Fixed

- **Install from dashboard banner now uses the full progress overlay.**
  Previously, tapping Install on the home-page update banner ran a
  minimal inline flow that only updated the button text — bypassing
  the full-screen progress page added in v0.6.2 (Starting →
  Downloading → Flashing → Rebooting → Verifying → Success).
  The banner now redirects to `/update?install=auto` so every
  install path — banner, `/update` page, auto-install — terminates
  in the same observable progress UX. If an install is already
  running, the banner shows "View progress →" and the same redirect
  enters the overlay without restarting the install.

## [0.7.1] — 2026-05-21

### Fixed

- **Release workflow.** The v0.7.0 tag's release run failed at the
  compile step because `arduino-cli` doesn't go through `./build.sh`,
  so the new `scripts/gzip-assets.py` generator wasn't being invoked
  before compile — `web_server.cpp` then `#include`'d a header that
  didn't exist. `.github/workflows/release.yml` now runs the
  generator explicitly between the version-stamp and compile steps.
  Same code as v0.7.0 was intended to ship.

## [0.7.0] — 2026-05-21

### Added

- **Mobile bottom navigation.** On viewports narrower than 720 px,
  the page now shows a sticky icon-and-label nav bar at the bottom
  of the screen with four destinations — Home, Insights, Engineer,
  Settings. Replaces the top tab row (which is hidden on mobile)
  and gives one-thumb access to the flagship pages without the user
  having to scroll back to the masthead. iOS safe-area-inset
  respected; backdrop-blur for readability over content.

### Changed

- **Static web assets gzip-compressed at build time.** CSS, JS,
  icon sprite and every HTML page (15 of 16 — login page stays raw
  because of its runtime %ERR% substitution) are pre-compressed with
  gzip -9 and served with `Content-Encoding: gzip`. The 386 KB of
  source PROGMEM is now 123 KB on the wire and in flash — browsers
  decompress transparently. Page-load times over weak hotspots /
  distant Wi-Fi will be noticeably snappier as a side effect of
  every page being ~30 % the byte count it used to be.

- **Firmware flash usage** dropped from 1,932,813 / 1,966,080 bytes
  (98.3 %) to 1,672,325 / 1,966,080 bytes (85.1 %). Headroom up from
  ~33 KB to ~293 KB — comfortable runway for the cloud-relay work
  planned next.

### Fixed

- **Docs site sidebar overflowed the content area on phones.** A
  previous override forced the left sidebar always-visible at every
  viewport width to keep navigation one glance away. Below ~50 em
  that crushed the reading column. Override is now scoped to
  `min-width: 50 em` only — on phones / narrow viewports the
  Starlight default hamburger menu takes over.

## [0.6.2] — 2026-05-21

### Changed

- **Install-progress view**: clicking Install on `/update` now takes
  over the page with a dedicated progress overlay. State machine
  cycles through Starting → Downloading (with live percent) →
  Flashing → Rebooting → Verifying → Success (or Rolled back /
  Timeout if anything goes wrong). Tolerates the offline window
  during reboot, polls aggressively, and verifies the device comes
  back on the target version (catches silent rollbacks). Also
  picks up automatically if you refresh the page mid-install or
  open `/update` while an auto-install is running.

### Fixed

- Deploy workflow no longer hangs on `apt-get install
  chromium-browser` — uses the pre-installed `google-chrome-stable`
  on `ubuntu-latest` runners directly. The scripts/screenshots
  helper already preferred it; the workflow just wasn't catching up.

## [0.6.1] — 2026-05-21

### Added

- **Carbon-aware DHW scheduling.** New radio choice on the /hot-water
  Schedule card: heat the tank fully during off-peak tariff hours (the
  existing behaviour, kept as default) OR during the daily greenest
  3 h window from the 24 h grid-carbon forecast. The latter is the
  preferred path for homes not on a variable tariff. Carbon mode
  falls back to "holding" if the forecast isn't ready yet, so a
  cold-boot device never over-heats.

## [0.6.0] — 2026-05-21

### Added

- **Carbon-intensity tracker** for UK installs. Pulls the National
  Grid's regional gCO₂/kWh forecast every 30 minutes from
  carbonintensity.org.uk (free, no key) and resolves your weather
  lat/lon to a UK outward postcode via postcodes.io. New "Grid
  carbon" card on the home dashboard shows the current intensity,
  the 24 h forecast as a colour-coded sparkline, and the greenest
  three-hour window of the next day. Toggle in `/config`.
- New `/api/carbon/status` and `/api/carbon/config` endpoints for
  scripted access to the same data.

### Changed

- Firmware-update settings consolidated on `/update` (auto-check,
  auto-install, quiet window). Previously split between `/update`
  and `/config`; the latter no longer hosts update controls.

## [0.5.1] — 2026-05-21

### Fixed

- Release workflow: arduino-cli compile now pins `--output-dir build/`
  so the `firmware.bin` copy step finds the artefact reliably. First
  v0.5.0 release attempt failed because arduino-cli's default cache
  path wasn't searchable from the workflow's working directory.
- Release workflow: now triggers `deploy-site.yml` explicitly at the
  end via `workflow_dispatch`. Pushes made by `GITHUB_TOKEN` don't
  fire downstream `push:` workflows (GitHub's loop-protection), so
  the manifest commit didn't go live automatically on the first run.

No firmware behaviour changes from 0.5.0 — this release exists to
exercise the end-to-end self-update flow on top of the workflow
fixes, and to put the CI commits in a tagged release rather than
floating on top of v0.5.0.

## [0.5.0] — 2026-05-22

First version published with the in-app update mechanism. All work since
the initial commit consolidated here as the baseline release.

### Added

- **Heat-loss + thermal-mass analyser** (`/insights`) — fits a 1R1C
  building model from live bus data. Reports U (W/K), τ (h), C (MJ/K)
  with confidence indicators. Documented at `reference/heat-loss`.
- **Calorimetric thermal power + live COP** on the home page —
  derived in firmware from flow × ΔT × Cp (pure water).
- **Compressor short-cycling detector** + MQTT `cycles_per_hour` sensor.
  Home dashboard trust line flips to warning at >6 starts/hr.
- **`/faults` page** — plain-English lookup for ~35 common Samsung
  F-series error codes, with severity classification and suggested
  remediations.
- **Weather forecast (Open-Meteo)** — 48-hour outdoor temperature
  forecast cached on-device, rendered as a 24 h chart on the home
  dashboard with a cold-snap warning when next 12 h drops below 0 °C.
  Postcode/city lookup via Open-Meteo geocoding.
- **Heating-curve editor** on `/heating` (writes blocked on F3/F4
  access on the test firmware — see [FSV docs](https://dr-harper.github.io/heatsync/reference/fsv/)).
- **API token authentication** — bearer-token auth for programmatic
  access. Generate/revoke from the Settings page.
- **First-paint skeleton placeholders** on home + detail pages so the
  UI isn't visibly empty before the first `/api/live` response.
- **`/fsv` Unknown registers** section — surfaces FSV-range registers
  the bus has broadcast that aren't in our catalog. Helps identify
  firmware-specific register mappings.
- **FSV source-address probe** (`/api/fsv/probe`) — diagnostic
  endpoint that sends one Read with a caller-specified source class.
- **Quiet-mode register reads** (0x4046 / 0x406E / 0x4129) added to
  the FSV poll list. Writable path pending F3/F4 access.
- **Diagnostic instrumentation** — main-loop counter, HTTPS / MQTT /
  NVS-save timing wrappers, persisted warning when any blocking call
  exceeds 2 s.

### Changed

- **Cost-bucket dispatch** uses the indoor 3-way valve state instead
  of outdoor `oduMode` to distinguish DHW from space heating.
  Eliminates a class of mis-attribution where DHW kWh got booked
  against the heating bucket.
- **Docs site** rewritten for a measured, technical register;
  marketing-style framings removed.
- **Sidebar** on the docs site is now always visible regardless of
  viewport width.

### Fixed

- `/hot-water` page rendered only the header on initial load due to
  a missing `tariffWindowsText` helper.
- Anti-legionella editor inputs flipped back to old values mid-edit
  when the 2 s `refresh()` re-rendered the card.
- Empty `weather.fetchedAt` timestamp on cold-boot was being
  serialised as `0` instead of `null`.
