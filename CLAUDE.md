# HeatSync — agent + contributor notes

Project-specific conventions a collaborator (human or AI) needs to
know about before touching the code. Keep this short — when it
grows, prune or split rather than dilute.

## Read these before designing anything substantial

The `docs/architecture/` folder holds the durable record of *why*
HeatSync is built the way it is. Skim the index in
[docs/architecture/README.md](docs/architecture/README.md) before
proposing changes to:

- **Anything that does HTTPS** — heap is tight (still tight on the
  S3 Lite, no PSRAM); the defensive gates in carbon.cpp / weather.cpp
  / octopus*.cpp are load-bearing. See [ADR-001](docs/architecture/ADR-001-heap-budget-and-https.md)
  including the 2026-05-29 status block on the S3 migration.
- **Anything reading the chip temperature** — on the Atom Lite the
  sensor was wildly biased; on the S3 first readings look plausible
  but we're not yet trusting absolute values. Keep using the
  baseline-delta pattern. See [ADR-002](docs/architecture/ADR-002-onboard-temp-sensor-calibration.md).
- **The main `loop()`, BLE scan parameters, or WiFi sleep mode** —
  these are deliberately chosen for thermal/power reasons. The
  CPU-clock cap that was *also* here was reverted in v0.8.21 (chip
  now runs at the 240 MHz default). See [ADR-003](docs/architecture/ADR-003-thermal-posture.md).
- **HTTP authentication** — two-token model (web cookie + Bearer).
  See [ADR-004](docs/architecture/ADR-004-two-token-auth.md).
- **Adding a new Settings page or bucket** — there's a three-page
  IA: device, energy, integrations. See [ADR-005](docs/architecture/ADR-005-settings-information-architecture.md).
- **Anything that touches the on-device LCD** — there's a priority
  state machine planned (4 cycle pages + override states for OTA /
  setup / safe-mode / fault). The display is a glance surface, not a
  UI; the web UI is the configuration surface. See [ADR-009](docs/architecture/ADR-009-on-device-display-ux.md).
- **Anything that changes the archive wire format** (`/api/export/*`,
  the metric enum, the event vocabulary, HMAC signing scheme) — this
  is documented in the schemas + README in `shared/`. There's no
  cloud consumer any more (HeatSync Cloud was retired — see
  CHANGELOG.md and [ADR-010](docs/architecture/ADR-010-cloud-direction.md),
  now marked retired), but the format is still a public contract:
  anyone piping `/api/export/session` into their own storage depends
  on it not changing shape without a version bump.

Add a new ADR when you make a non-obvious decision; the README in
that folder explains when and how.

## Hardware constraints at a glance

- **Board**: M5Stack **AtomS3R** (ESP32-S3-PICO-1-N8R8, 8 MB flash,
  512 KB SRAM, **8 MB OPI PSRAM**) since 2026-06-03. Atom Lite
  hardware is no longer supported — last atom_lite build was v0.8.21.
  S3 Lite is buildable but only as a fallback for owners of the
  earlier-generation unit; primary target is now the S3R.
- **Other boards**: `HEATSYNC_BOARD=devboard ./build.sh` builds for the
  open-hardware HeatSync board (`hardware/devboard/`, ESP32-S3-WROOM-1-N16R8).
  Each board's pins live in one `#if` block in `config.h`; a board whose
  RS-485 transceiver isn't auto-direction sets `RS485_DE_PIN` and the bus
  UART drives it in half-duplex mode. Add a board there, plus a case in
  `build.sh` for its compile target.
- **Toolchain (2026-06-05)**: Arduino-ESP32 **3.3.9** + NimBLE-Arduino
  master HEAD `51d99b37` (via `scripts/install-nimble-master.sh`).
  Upstream stock libs — no custom lib build. **3.3.9 is the right
  3.3.x for our workload** because PR #374 reverted the cache-size
  bumps that 3.3.8 silently shipped, giving us back ~50 KB SRAM.
  Rolling back NimBLE to released 2.5.0 reintroduces a Core 1
  IllegalInstruction panic within ~5 s of boot — keep the master
  pin. See ADR-008 phase 3a + 3b status blocks for full bisect.
- **PSRAM status (corrected 2026-11-08 — was stale since 2026-06-05):**
  **8 MB OPI PSRAM is working and in active use** — the 2026-06-05
  "unviable" conclusion in ADR-008 (and in this bullet, until today)
  was wrong by 2026-06-16; the real Crash A root cause was the status
  LED's NeoPixel driver corrupting the PSRAM cache, not a WiFi/
  `SPIRAM_TRY` interaction. Fixed via removing `initStatusLed()` from
  `setup()`, `esp_cache_msync()` after bulk PSRAM writes, and a
  dual-knob allocator tune (`CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL=16384`
  + `CONFIG_SPIRAM_MALLOC_RESERVE_INTERNAL=32768`) — see ADR-008's
  "2026-06-16, fourth pass" status block for the full history. Phase 6
  (PSRAM-resident `telemetry`/`event_ring`/`state_timeline` rings) is
  underway, not blocked. **Building with it**: `PSRAM=opi` only
  activates when `scripts/build-custom-libs.sh` has been run once on
  the build machine (~30-60 min, needs a local IDF toolchain —
  `ninja cmake gnu-sed gawk coreutils` via brew); `build.sh`
  auto-detects and falls back to `PSRAM=enabled` (QSPI, stable,
  internal-SRAM-only) otherwise, which is what every fresh clone and
  CI runner gets. `HEATSYNC_DISABLE_PSRAM=1` forces the QSPI fallback
  even when the custom libs are installed, as an emergency escape
  hatch.
- **Usable heap at idle (full firmware running)**: with the custom
  libs + OPI PSRAM active, internal SRAM sits in the 8–30 KB range
  (tight but stable per the 2026-06-16 dual-knob tune) with PSRAM
  absorbing everything above the `ALWAYSINTERNAL` threshold, including
  `tls_mem.cpp`'s PSRAM-backed mbedTLS allocator hook for TLS
  handshakes. On the QSPI fallback (no custom libs), it's the older
  ~189 KB free / ~135 KB largest-contiguous-block internal-SRAM-only
  picture, same as the Atom S3 Lite, and TLS handshakes cost their
  full ~30–40 KB from internal SRAM. Either way, the carbon-intensity
  response body adds ~30–50 KB on top, and the defensive gates in
  `src/net/carbon.cpp` / `src/net/weather.cpp` / `src/net/octopus*.cpp`
  that refuse HTTPS attempts when heap is too low (see ADR-001) are
  load-bearing on the QSPI fallback path.
- **CPU clock**: 240 MHz default (Arduino-ESP32). The 80 MHz cap on
  the old Atom Lite was reverted in v0.8.21 — see ADR-003 Decision §1.
- **Main loop yields**: `vTaskDelay(pdMS_TO_TICKS(2))` at the bottom
  of `loop()`. Don't remove without reading ADR-003.
- **Chip temp sensor**: on the Atom Lite this read ~60 °C above
  ambient (bias on the PICO-D4 die). On the Atom S3 Lite it reads
  closer to plausible (~30 °C above ambient at idle). We *still*
  use the baseline-delta pattern in the UI until we've validated
  the absolute reading under load + across a second device — see
  ADR-002's 2026-05-29 status update.
- **Partition layout**: ships a sketch-local `partitions.csv` with
  2× 3 MB OTA slots + ~2 MB SPIFFS. arduino-cli's prebuild hook
  copies it into the build dir automatically; `build.sh` also
  overrides `upload.maximum_size=3145728` so the "% used" report
  is honest.
- **F3/F4 is bus-powered (12 V DC) and will cook a bare RS-485
  transceiver.** F1/F2 is pure differential — safe for any
  SP485-class adapter (the Atomic RS485 Base we use today). F3/F4
  carries a continuous 12 V DC supply that powers the wired remote,
  confirmed in the MWR-WW10N service manual (p. 2-4) and the hard
  way on 2026-05-31 when a bare Tail485 was destroyed within
  seconds of connection. **Never recommend a non-isolated RS-485
  adapter for F3/F4.** The plug-and-play safe answer in the M5
  ecosystem is the M5Stack Isolated RS485 Unit (SKU U094) —
  CA-IS3082W chip, 5 kV galvanic isolation, ±60 V common-mode
  tolerance, drops into the Grove port unchanged. See ADR-007's
  safety section for the long-form reasoning.

## The docs-site demo is auto-extracted from the firmware

`/heatsync/demo/` on the docs site runs the real web UI. The pipeline
is:

  1. `preview/extract.py` parses `src/web/web_server.cpp`,
     `captive_portal.cpp`, `ui_styles.cpp` and `ui_demo.cpp` and
     pulls out the `const char NAME[] PROGMEM = R"raw(...)"` blobs.
  2. `scripts/build-demo.sh` copies the result into
     `site/public/demo/` with absolute→relative path rewrites.
  3. `.github/workflows/deploy-site.yml` runs both on every push to
     `main` that touches `src/web/**`, then takes screenshots, then
     builds + deploys Astro.

**Implication for any agent editing the web UI:** keep all HTML / CSS
/ JS inside the PROGMEM blobs in the C++ source. Don't move it out
into separate static files, don't generate it at runtime — the
extractor only sees PROGMEM literals.

**ADR-013's unified-UI plan is retired along with the rest of cloud.**
It proposed a shared Preact bundle (`cloud/web-preact/`) served by
both the device (`/app/*`, via `scripts/gen-web-bundle.sh` →
`src/build/web_bundle.h`) and Firebase Hosting for the cloud web app.
The device-side route was parked before cloud was even removed (task
#212 — compiling `routes::embedded_ui.cpp` caused a cold-boot heap
regression), so nothing in the shipped firmware ever served it.
`cloud/web-preact/` is deleted along with the rest of `cloud/`. New
UI work is PROGMEM HTML in `src/web/routes/*.cpp`, same as always —
there is no second UI track to target. See [ADR-013](docs/architecture/ADR-013-unified-ui-and-security.md)
(now marked retired) for the historical reasoning.

## New HTTP endpoints live in src/web/routes/, not web_server.cpp

When adding a new `/api/…` or page route, put the handler + its
`server.on(...)` registration in `src/web/routes/{topic}.cpp` (and
matching `.h`). Wire it into `setupWebServer()` via a one-line
`routes::{topic}::install(server)` call. **Don't add new handlers to
`src/web/web_server.cpp`** — that file has grown past 5,000 lines as
the historical dumping ground; the extraction to `routes/` is the
forcing-function to stop it growing further.

If `{topic}.cpp` doesn't exist for what you're building, create it.
Reasonable topic names: `diagnose`, `cop`, `trends`, `state_timeline`,
`hot_water`, etc. — one file per related cluster of endpoints, not
one per route.

Old handlers in `web_server.cpp` get extracted opportunistically — if
you're already touching one, move it. Don't bulk-refactor. The
arduino-cli cache trap (see git history around 16ce4c4) burned us
once on mass virtual-interface edits in a single commit.

## Every new GET /api/* endpoint MUST have a demo stub

When you add a new `fetch('/api/...')` to the web UI, also add a
matching `'/api/...': () => ({ ... })` entry to the `fake` routes
table in `src/web/ui_demo.cpp`.

Why: the /demo/ site has no real device behind it. The fake table is
what populates every card and panel. If your endpoint isn't in the
table, the JS fetch fails and your feature renders empty or stays
hidden.

The CI gate `scripts/check-demo-coverage.py` enforces this. It runs
as the **Verify demo coverage** step in `deploy-site.yml`, before
any browser/screenshot work, so a missing stub fails the deploy in
~5 seconds with a clear error.

**Running it locally** (do this before pushing):

```bash
./scripts/check-demo-coverage.py
```

Exit 0 = green. Exit 1 prints exactly which endpoints are missing
and how to fix them.

**Stub shape:** read the rendering code where the response gets
consumed (e.g. `const j = await (await fetch('/api/foo')).json();
$('bar').textContent = j.baz;`) and shape the demo payload to match
the fields actually accessed. Missing fields → empty UI.

**POSTs / PUTs / DELETEs** are fine — `ui_demo.cpp` has a catch-all
`if (path.startsWith('/api/')) return ok({ok:true,saved:1})` at the
end of the fetch shim, so writes always succeed without a per-route
stub.

**Genuine exceptions** (an endpoint that can't be demoed — e.g. a
hardware self-test) go in the `ALLOW_MISSING` dict at the top of
`scripts/check-demo-coverage.py` with a short justification.

## When you add UI, run the screenshot script

`scripts/screenshots.sh` regenerates the docs-site screenshots from
the same demo. The deploy workflow runs it automatically, but for a
local sanity check before pushing:

```bash
./scripts/build-demo.sh && ./scripts/screenshots.sh
```

If the new page isn't in the screenshot list, add it to `screenshots.sh`
so the docs site shows it.

## Version / changelog

- `scripts/gen-version.sh` writes `src/build/version.h` from
  `git describe`. Don't hand-edit version.h — it's gitignored.
- Update `CHANGELOG.md` (Keep-a-Changelog format) **as part of**
  the change that ships a user-visible feature or fix, not as a
  separate "release prep" commit. Group entries under `### Added`,
  `### Changed`, `### Fixed`, `### Removed`. The `### Highlights`
  block at the top is what CI extracts into the device's Update
  card — keep each line ≤ 80 chars.

## Releases

Tagging `vX.Y.Z` on `main` is what kicks off
`.github/workflows/release.yml`: the workflow builds the firmware,
attaches `firmware.bin` to a GitHub Release, mirrors the binary to
GitHub Pages (the repo is private, so the standard release-asset
URLs return 404 — the on-device updater fetches via Pages), writes
the manifest, and triggers `deploy-site.yml`.

**Procedure — strict order matters:**

```bash
# 0. PRE-FLIGHT: catch the failure classes that only surface in CI
#    (bad SemVer tag) or on the device (bin over OTA install
#    threshold). Refuses to print "READY" if anything is off.
./build.sh release-check X.Y.Z

# 1. CHANGELOG: rename [Unreleased] → [X.Y.Z] — YYYY-MM-DD,
#    keep the Highlights bullets, commit.
git commit -am "🚀 release: vX.Y.Z — <one-line summary>"

# 2. Push the release commit to main FIRST. Verify it landed.
git push origin main
git fetch origin main && git rev-parse origin/main   # confirms the SHA

# 3. ONLY NOW tag, on the exact commit that's on origin/main.
git tag -a vX.Y.Z -m "vX.Y.Z — <one-line summary>" $(git rev-parse origin/main)
git push origin vX.Y.Z
```

**Never tag a commit that isn't yet on `origin/main`.** The
release workflow includes a guardrail step (*Guardrail — tagged
commit must be on main*) that fails the build with a clear error
if the tagged commit isn't an ancestor of `origin/main`. This was
added after the v0.8.7 incident where a manual release commit was
tagged before being pushed: the workflow ran from the detached
tag, built firmware from the wrong tree, the manifest never got
updated, and `git describe` saw the tag as off-main forever after.

**Never skip `./build.sh release-check`.** Two failure classes only
surface after a tag is pushed:

- **Four-part versions** like `0.8.17.1` — the release workflow's
  SemVer guard rejects them at step 1.
- **`.bin` over the OTA install threshold** — `arduino-cli`'s
  "Sketch uses N bytes" line is a SECTION SUM, not the final `.bin`
  size. The real `.bin` (with ESP32 image header + segment metadata
  + sector padding + SHA appendix) is ~6 KB larger. A build at "99 %"
  can still ship a binary that's too big for `Update.begin()` to
  accept. Devices silently watchdog-reboot, bootloader rolls back to
  the previous version. Caught us on v0.8.9 (288 bytes over) and
  v0.8.17 (2,672 bytes over). The CI guardrail (*Guardrail —
  firmware.bin must fit the OTA install threshold*) now blocks this
  too, but it costs you a ~3-minute CI run to find out. `release-check`
  catches it in ~30 s locally.

**If you ever do need to move a published tag** (e.g. fixing a
mistake like the above), the procedure is:

```bash
git tag -f vX.Y.Z <correct-sha>
git push origin vX.Y.Z --force
```

Force-pushing a tag is destructive — anyone who fetched the old
tag will get a divergence warning. Only do this when no GitHub
Release exists yet (otherwise the release's download URL still
points at the old SHA via the Release's archived commit pointer).

**Version bump guidance** (the project follows SemVer pre-1.0
loosely — backwards-compat is best-effort while we're still in
the 0.x range):

- **Patch** (`0.x.y+1`): bug fix, doc tweak, internal refactor,
  CSS polish — anything not user-visible as a new capability.
- **Minor** (`0.x+1.0`): new page, new MQTT entity, new writable
  register, new module, new dashboard card. Most "feat:" commits.
- **Major** (`0.x+1.0` until 1.0, then `x+1.0.0`): breaking change
  to NVS config schema, MQTT topic format, or HTTP API URL.

## Flashing the device

Three modes, pick the first one that fits:

| Command | Path | When to use |
|---|---|---|
| `./build.sh upload` | USB serial | **Default when the ATOM is plugged into the Mac.** Auto-detects `/dev/cu.usbserial*` / `cu.wchusbserial*` / `cu.usbmodem*`. Fastest + most reliable. |
| `./build.sh ota` | espota / UDP 3232 | Same LAN, device unplugged. Fast when it works, but fails reliably over Tailscale or the iPhone hotspot. |
| `./build.sh ota-http` | HTTP `/update` | Last-resort OTA — espota / mDNS blocked. Goes through the device's normal `/update` endpoint, works on every network it's been tested on but slower and known to stall at ~8 % on some hardware. |

The `ota` / `ota-http` variants default to `HOST=heatsync.local`,
`PASSWORD=heatsync`. Override with `HOST=192.168.x.y ./build.sh ota`
when mDNS isn't resolving (e.g. on a guest network or via Tailscale).

For HTTP API calls against a running device, the token in
`~/.heatsync-token` is the bearer. `scripts/live-smoke.sh` is the
canonical example and respects `HEATSYNC_HOST` the same way.

## Local secrets baked into developer builds

A partition-table rewrite during a USB flash wipes the NVS-stored WiFi
credentials and bearer-token hash, dropping the device into captive
portal mode at 192.168.4.1. To make repeated reflashing painless
(important during the ADR-008 phase-3a toolchain work), `build.sh`
runs two generators before every compile:

| Source file (gitignored, mode 600) | Generator | Header (gitignored) | Consumed by |
|---|---|---|---|
| `~/.heatsync-wifi` (shell `SSID=` + `PASSWORD=`) | `scripts/gen-wifi-secret.sh` | `src/build/wifi_secret.h` | `src/net/wifi_setup.cpp` — strategy-3 fallback when NVS is empty |
| `~/.heatsync-token` (plaintext bearer, single line) | `scripts/gen-api-token-secret.sh` (hashes host-side via `shasum -a 256`) | `src/build/api_token_secret.h` (hash + 8-char prefix only — plaintext never reaches the binary) | `src/web/web_server.cpp` `loadApiToken()` — syncs NVS to the bake on every boot |

If either source file is absent the generator deletes its stale
header. **CI release runners therefore never carry developer creds**
even though both generators are unconditional in `build.sh`.

To opt out as a developer: `rm ~/.heatsync-wifi ~/.heatsync-token`,
re-build. The device falls back to captive portal + UI-generated
tokens as before.
