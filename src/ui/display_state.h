// Display state machine — ADR-009 implementation.
//
// Single-button glance UI: cycle through 4 pages (Glance / DHW /
// Energy / System) on short-press, auto-revert to Glance after
// 30 s of inactivity. Priority-queue override states preempt the
// cycle for OTA install / setup mode / safe mode / fault.
//
// All entry points are no-ops on the Lite build (HEATSYNC_HAS_DISPLAY=0)
// — the rest of the codebase calls these unconditionally.
//
// Phase 5a — scaffolding only. Pages render placeholder text; only
// Glance and Safe-mode override are partially wired. Phases 5b–5d
// add the real content + remaining overrides.

#pragma once

#include <stdint.h>

struct HvacConfig;

namespace display {
namespace state {

// Bind the persistent config so the state machine can:
//   - skip disabled pages when cycling
//   - apply the user's chosen brightness on boot
//   - pick the right headline value per page
// Call once from setup() AFTER loadHvacConfig but BEFORE the first
// tick(). Safe to call again from config-save handlers to apply
// updates live (e.g. brightness changes, page enable/disable).
void bindConfig(HvacConfig &cfg);

// Re-read config values that the renderer + state machine cache
// (brightness, enabled-page mask). Called from /api/display/config
// POST handlers so changes apply immediately without reboot.
void applyConfig();

// Start a preview window — caller has staged values into HvacConfig
// in-memory (without saving to NVS). startPreview() applies them
// immediately and arms a 30-second timer; if no /api/display/config
// POST lands before the timer expires, tick() reloads HvacConfig
// from NVS and reverts the screen. Keeps the "tried it but never
// pressed save" path from leaking unsaved values past a reboot.
void startPreview();

// Cancel an active preview without reverting from NVS — i.e. the
// caller has just persisted new values and the preview timer no
// longer needs to do anything. Called from the save handler.
void clearPreview();

// True if a preview window is currently active. Used by the API to
// avoid stacking previews and to surface "you're previewing" to the
// UI. Cleared either by save (POST /api/display/config) or by the
// 30-second auto-revert.
bool isPreviewActive();

enum class Page : uint8_t {
    Glance  = 0,
    Dhw     = 1,
    Energy  = 2,
    System  = 3,
    _Count  = 4,
};

enum class Override : uint8_t {
    None        = 0,
    OtaInstall  = 1,
    Setup       = 2,
    SafeMode    = 3,
    Fault       = 4,
};

// Boot-time hand-off: hold the splash logo for SPLASH_HOLD_MS after
// boot before the state machine starts rendering. Gives the user a
// glance at "HeatSync booted cleanly" before the live UI takes over.
constexpr uint32_t SPLASH_HOLD_MS = 2000;

// After this much time with no button input, revert to the Glance
// page. Tuned for the glance-surface model — the user pressed once
// to check something specific, then walked away; 30 s later the
// device assumes they're done.
constexpr uint32_t AUTO_REVERT_MS = 30000;

// Render rate cap. The state machine ticks every loop iteration
// (free) but only writes pixels at most this often.
constexpr uint32_t MIN_RENDER_INTERVAL_MS = 1000;

// Called once per main-loop iteration. Internally:
//   1. Determines the desired override state (highest-priority active).
//   2. If no override + 30 s passed since last button → revert to Glance.
//   3. Computes the page's content hash; renders if state or hash changed.
//   4. Returns immediately on render-rate violations.
//
// Safe to call from anywhere on the main-loop task. Not thread-safe;
// must not be called from another FreeRTOS task concurrently with
// itself.
void tick(uint32_t now);

// Called from the existing onButtonGesture handler when the button
// short-press fires. Cycles to the next page in the default cycle,
// resets the auto-revert timer, and forces a re-render on the next
// tick. Behaviour during overrides is override-specific (see ADR-009
// §"Button behaviour"); for 5a it's a no-op while an override is
// active.
void onButtonShortPress();

// Current state — for /api/diagnose surface + tests.
Page     currentPage();
Override currentOverride();

// Debug: force a full redraw of the current page on the next tick,
// regardless of the dirty-flag / hash check. Used by the
// /api/_test/display-redraw endpoint to verify the render path
// independently of state changes. No-op on the Lite build.
void forceRedraw();

// Debug: jump directly to a specific page, bypassing the button-
// cycle path. Used by /api/_test/display-page to verify the page-
// switch path independently of the button hardware.
void setPage(Page p);

} // namespace state
} // namespace display
