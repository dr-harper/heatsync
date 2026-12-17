# ADR-009 — On-device display as a glance surface, not a UI

**Status:** proposed (2026-06-06) — supersedes the brief "Phase 5"
sketch in ADR-008. Implementation is split into shipping increments
(5a–5e below); each is a separate PR.

## Context

The AtomS3R ships with a 0.85" 128×128 colour LCD (GC9107, driven by
M5GFX). Phase 2 of ADR-008 landed a boot logo, then `display::setup()`
holds the splash and that's it. The screen sits permanently lit at
brightness 140 (~55%), showing the same logo until power-off.

That's wasted real-estate, and it has three problems:

1. **It doesn't earn its thermal cost.** ADR-002 + ADR-003 established
   that the device is thermally tight — the on-die temp sensor reads
   ~9 °C above ambient under WiFi-active idle. A permanently-lit
   backlight adds heat for zero information value.
2. **It doesn't help during the moments the user looks at the device.**
   A heat-pump owner glancing at a wall-mounted box wants "is it OK,
   is it heating, what's it doing right now". The HeatSync logo
   answers none of those questions.
3. **It misses easy onboarding wins.** During first-boot captive-portal
   setup, the screen could show the AP credentials or a QR code so the
   user doesn't have to guess from the supplied manual.

We have a single front button (G41) with three gestures (short / long
/ very-long, per `src/hw/button.cpp`). Short-press is currently a
no-op — that's our cycling input.

### What we are NOT trying to build

This isn't an interactive UI. We will not build:

- A menu system. The web UI is the configuration surface.
- A touch interface. The screen has no digitiser; the button is enough.
- A live-graph dashboard. The web UI's history charts are richer than
  anything we'd render here.
- A persistent-on display. Always-lit is a thermal liability without
  proportionate benefit (see ADR-003).

The screen is a **glance surface**: the user walks past, looks for
≤ 2 seconds, decides whether to ignore or open the web UI. Designing
for that constraint is the whole framing.

### Constraints we can't change

- **128×128 pixels.** Readable text caps at ~16 chars wide at size 1,
  8 chars at size 2, 4 chars at size 3.
- **Heap budget is tight.** Wave-2 observability work (2026-06-05)
  shows steady-state minFree of ~23 KB at 30 min uptime — M5GFX's
  sprite-based double buffer would consume ~32 KB, more than we have.
  Direct draws to the framebuffer are the only viable rendering model.
- **One button, three gestures, two already taken.** Long-press =
  re-enter AP mode (reboots). Very-long = factory reset (reboots).
  Short-press is the only gesture we can use for in-session input;
  we cannot add complex chords or hold-to-select states.
- **CPU is shared with bus + BLE + WiFi + HTTPS worker.** Rendering
  every loop tick would compete for cycles with bus parsing and
  WebServer responsiveness. We need a dirty-flag pattern that only
  renders on state change.
- **Phase-attribution data from wave-2** indicates Core 0 activity
  (NimBLE host, WiFi, lwIP) is the dominant heap consumer in steady
  state. Display work runs on Core 1 (main loopTask); we can't make
  things worse by rendering, but we also can't free much by rendering
  less.

## Decision

Build a small priority-based state machine in `src/ui/display_state.{h,cpp}`,
called once per loop iteration via `display::tick(now)`, with these
elements:

### Default cycle — 4 glance pages

Short-press cycles through them. After 30 s of no button activity,
auto-revert to page 1.

| # | Page | Primary value | Secondary detail | When valuable |
|---|---|---|---|---|
| 1 | **Glance** | Room temp (°C) | Mode (HEATING/COOLING/OFF), flow target, current kW | Walking past, default |
| 2 | **DHW** | Tank temp (°C) | Mode (off/eco/boost), next schedule event | Just turned the hot tap on |
| 3 | **Energy** | Instant kW | Today's cost (£), carbon (gCO₂/kWh), tariff slot price | "Is this expensive right now?" |
| 4 | **System** | Uptime (Dd Hh) | WiFi RSSI bars, IP, firmware version | Diagnostics, "is it on the network?" |

The page index lives in RAM only (not NVS-persisted): every reboot
starts on page 1.

### Override states — priority queue above the cycle

Any of these, when active, replace the cycle until the condition
clears. Order is strict precedence:

| Priority | State | Trigger | Display | Recovery |
|---|---|---|---|---|
| 1 (highest) | **OTA install** | `info.installing == true` | Progress bar 0–100% | Auto-clears at install end (reboots) |
| 2 | **Setup mode** | No WiFi configured / captive portal active | AP SSID + password, optionally a QR code | Auto-clears when STA connects |
| 3 | **Safe mode** | `safeMode::active()` | Amber background, "Safe mode — go to <ip>/system to roll back" | Cycles available next boot after counter clears |
| 4 | **Fault** | Bus reports an active error code | Red background, fault code, last-good timestamp | Auto-clears when error flag clears for ≥ 60 s |
| 5 (lowest) | **Cycle** | All overrides cleared | Per page above | n/a |

Why a strict priority queue rather than queued notifications: we have
one screen and limited operator attention. An OTA-install screen
beats a fault display — the install IS the fix in many cases. A
fault display beats the cycle because the operator needs to act.

Heap pressure warnings (the `EVT_W "heap · LOW"` from wave-2) do
**not** hijack the screen. They surface in the event log + a tiny
corner indicator on every page. Internal diagnostics shouldn't
preempt operator-visible state.

### Button behaviour

| Gesture | In cycle | In override |
|---|---|---|
| Short press | Next page; reset 30 s revert timer | Acknowledge (override-specific; see below) |
| Long press | AP mode (existing — unchanged) | AP mode (unchanged) |
| Very long press | Factory reset (existing — unchanged) | Factory reset (unchanged) |

Short-press acknowledgements during overrides:

- **OTA install** — ignored (don't let the user accidentally cancel).
- **Setup mode** — cycles through alternate setup info (SSID-only, QR
  code, captive portal URL) for users whose phone can't scan QR.
- **Safe mode** — cycles to a "tap-to-rollback" confirmation page.
  Second tap triggers the existing OTA rollback path.
- **Fault** — cycles between the fault code and the last-known-good
  state snapshot for context.

### Rendering model

Dirty-flag-driven, not frame-driven. The state machine keeps:

- The active `DisplayPage` enum value.
- A 32-bit `contentHash` for the current page (hash of all displayed
  values — temp, mode, kW, …).

On each `display::tick(now)`:

1. Compute the *currently desired* state (cycle index + overrides).
2. If state changed (different page, or override entered/exited) →
   full clear + redraw.
3. If state same but `contentHash` changed → partial redraw of the
   dirty region only (we keep per-region coordinates in the renderer).
4. If neither changed → return.

Render rate cap: at most once per second. The device doesn't track
millisecond-scale changes; a 1 Hz refresh is more than enough for
human reading and saves CPU.

### Visual rules

- **Black background by default.** Lower-power, lower thermal output,
  and looks premium against the AtomS3R's white body.
- **One large primary number per page.** Size 3 (24 px tall) digits
  for the headline value; size 1 (8 px) annotations.
- **Colour by semantic, not decoration.** Green = normal, amber =
  attention, red = fault. No accent colours otherwise. Override
  background colours follow the same rule (amber = safe mode, red =
  fault, no background tint for OTA / setup).
- **No animation on glance pages.** The eye notices movement; that's
  the wrong place to spend the user's attention budget unless we have
  a real reason.
- **Top-right corner reserved** for status pixels:
  - WiFi connected dot (green)
  - MQTT connected dot (green)
  - Heap-LOW indicator (amber, if `heapWatch.warned == true`)
  - Same pattern as the macOS menu bar — peripheral awareness.

### Brightness + idle behaviour

- Default brightness: 140 (as today) when in active state.
- After 5 min of no button activity: dim to 30 (~12%).
- Short-press un-dims, regardless of override state.
- No full sleep — the GC9107 LCD doesn't suffer meaningful burn-in,
  and going dark would defeat the "glance surface" goal.

Future: time-of-day-aware brightness (dimmer at night). Deferred.

## Implementation phases

Each phase is a separate PR. Earlier phases stand on their own — if
we ship 5a–5b and never get to 5c, the device still looks better
than today.

### Phase 5a — State machine scaffolding (~200 lines)

`src/ui/display_state.{h,cpp}`:

- `enum class DisplayPage { Glance, Dhw, Energy, System, _Count }`
- `enum class DisplayOverride { None, OtaInstall, Setup, SafeMode, Fault }`
- `display::tick(uint32_t now)` — called from main loop, internally
  rate-limited (1 Hz max render).
- `display::onButtonShortPress()` — called from the existing
  `onButtonGesture` handler in samsung_controller.ino, dispatched to
  cycle or override based on current state.
- Render functions stub out as just `g_lcd.fillScreen(0x0000)` +
  `g_lcd.drawString("page N", 64, 64, white, 2)`. Real content
  comes in 5b–5c.

Exit criteria: short-press cycles through 4 stub pages; auto-reverts
to glance after 30 s; long-press still triggers AP mode; no crash
under load.

### Phase 5b — Glance page wired to live state (~150 lines)

Pulls data from `liveStateGet(indoorAddress)`:

- Headline: `state.roomTemp` (°C, one decimal place)
- Secondary line 1: mode ("HEATING" / "COOLING" / "DRY" / "FAN" / "OFF")
- Secondary line 2: "→ 38°C  ·  1.2 kW" — flow target + current power
- Status pixels in the top-right corner

Exit criteria: glance page shows live data, updates within 1 s of bus
state changing, doesn't render when values are unchanged.

### Phase 5c — DHW / Energy / System pages (~300 lines)

Each follows the same pattern as the Glance page:

- **DHW**: from `liveStateGet`'s tank fields. Headline tank temp,
  secondary mode + next schedule event from `dhw_scheduler::nextEvent()`.
- **Energy**: from `energy_cost` (today's £), `carbonGet()` (current
  intensity + slot price), `liveState` (instant kW).
- **System**: uptime, `WiFi.RSSI()`, `WiFi.localIP()`, `FW_VERSION`.

Exit criteria: all 4 cycle pages show useful, current data; total
rendering cost < 5 ms per redraw (measured on the worst page).

### Phase 5d — Override states (~200 lines)

Wire each override condition to its display:

- **Setup**: detect captive portal mode from existing onboarding code.
  Render SSID + password as text first; QR code as optional extension.
- **OTA install**: detect via `updaterGetInfo()->installing`. Progress
  bar driven by `info.installPct`.
- **Safe mode**: hooked directly into `safeMode::active()` (already
  exposed in /api/status; no new API needed).
- **Fault**: detect via a new `liveState.hasActiveFault` field; needs
  the bus parser to forward error-code messages. Defer if that hook
  isn't already in place — Fault is the lowest priority override and
  the web UI's /faults page is a working alternative.

Exit criteria: each override state renders correctly when triggered;
priority resolution works (e.g. forcing OTA while in setup mode
shows OTA, not setup); state transitions are clean (no flicker).

### Phase 5e — Idle dimming (~80 lines)

- Track `lastButtonMs` in the state machine.
- After 5 min of inactivity, call `g_lcd.setBrightness(30)`.
- On any button gesture, restore to 140.

Exit criteria: device's idle thermal output measurably lower (chip
temp sensor baseline drops by ≥ 2 °C compared to always-bright).
Bigger thermal impact at brightness ≥ 30 → it might not buy as much
as hoped; ship anyway, it's low cost.

### Optional Phase 5f — Setup-mode QR code

Defers until 5d ships. Generates a QR encoding the captive portal's
WPA join string (`WIFI:S:<ssid>;T:WPA;P:<pass>;;`). M5GFX has built-in
QR drawing. ~50 lines.

## Consequences

### What we accept

- **No menu / config UI on the device.** The web UI is the
  configuration surface; the screen never duplicates it.
- **Reset on reboot.** Page index isn't persisted. If the user is
  mid-cycle and the device reboots, they're back on Glance. Fine —
  consistent with "screen is a glance, not state".
- **One override at a time.** If a fault occurs during an OTA install,
  the install screen wins. Fault re-asserts when install completes
  (which would mean install failed). Operator only sees the most
  important thing at any moment.
- **Heap-LOW indicator is a single pixel, not a page.** Internal
  diagnostics deserve observability (the event log + /api/diagnose)
  but not operator screen real estate.

### What this enables later

- **Time-of-day brightness** — once 5e ships and the dim path works,
  using NTP-synced time to schedule darker overnight brightness is a
  ~30-line addition.
- **Localisation** — pages use a small set of strings. A `display::strings`
  namespace with language-keyed lookup would make non-English variants
  cheap. Out of scope until anyone asks.
- **Custom user pages** — power users may want to choose which 4 pages
  cycle. The state machine is ready for it; the UI for choosing is the
  blocker. Defer.

### Heap impact

- State-machine bookkeeping: ~200 bytes.
- Per-page contentHash + a few cached strings: ~80 bytes × 4 pages = 320 bytes.
- Direct-draw rendering uses zero off-screen memory (M5GFX writes
  straight to the panel via SPI).
- Total: ~600 bytes static, negligible at runtime. Fits comfortably
  within today's heap budget; no PSRAM required.

### Thermal impact

- Per-page render: ~5 ms CPU at most (estimated; measure in 5c). At
  1 Hz refresh, that's 0.5% Core 1 CPU — invisible.
- Backlight: unchanged in default-active state. 5e's idle dim is the
  only thermal lever.
- Net: thermal posture (ADR-003) unaffected by adding pages; improved
  by 5e's idle dim.

### Things to watch

- **Button conflict perception.** Users may try to "select" via long-
  press, hit AP-mode reboot. The first-boot wizard should explain.
- **Page count creep.** Every page that gets added must justify its
  flash cost (M5GFX strings, fonts) AND its slot in the user's
  attention budget. Default to "no" on additions.
- **Override conditions overlapping.** Particularly fault + OTA — if
  the firmware update is meant to fix the fault, we want the install
  display, not the fault display. Priority order (OTA above fault)
  encodes this.

## What we considered and ruled out

### Option A — Single always-on glance page, no cycling

Simpler. But misses the "is my hot water about to run out?" and "what's
this costing right now?" affordances. The button gesture goes unused.
Rejected — too austere given we have the button.

### Option B — Hold-button-to-switch instead of short-press-to-cycle

Avoids accidental cycling if the device is bumped. But conflicts with
long-press = AP mode (we'd need long > medium > short, harder to
calibrate consistently on a small button). Rejected — short-press
cycling is the standard pattern for one-button watches and works fine
with 30 s auto-revert as a forgiveness window.

### Option C — Notification queue (overrides drop after some seconds)

More forgiving than priority preemption — the user always sees the
current cycle eventually. But OTA install absolutely should NOT drop
back to the glance page mid-flash. Hard priorities are clearer.
Rejected — solves the wrong problem.

### Option D — Touch-emulation via short/long/double press

Adds discoverability cost without adding value. We don't have
multi-button or directional input; trying to fake it doesn't help.
Rejected.

### Option E — Build a sprite-based double-buffered renderer

Cleaner code, but needs ~32 KB heap (M5GFX `LGFX_Sprite`). We have
~23 KB minFree at long uptime — would risk the wave-1 heap gates
firing. Rejected on heap budget. Direct draws to the framebuffer
work; flicker on full clears is acceptable for a 1 Hz refresh.

### Option F — Render on a dedicated FreeRTOS task

Would isolate render cost from the main loop. But:
- Adds a task stack (~4 KB) for work that's <0.5% CPU.
- Concurrent access to M5GFX would need a mutex.
- The existing main-loop tick model is simpler and matches
  the rest of the codebase's idiom.
Rejected — over-engineered for the actual workload.

## References

- ADR-002 — On-die temp sensor calibration (thermal context)
- ADR-003 — Thermal posture (why brightness matters)
- ADR-008 — AtomS3R migration (the hardware migration this ADR
  builds on; replaces ADR-008's brief Phase 5 sketch)
- `src/ui/display.{h,cpp}` — current state (logo splash only)
- `src/hw/button.cpp` — gesture dispatch we hook into
- M5GFX library (https://github.com/m5stack/M5GFX) — rendering
  primitives used throughout
