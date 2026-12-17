#include "src/ui/display_state.h"
#include "src/ui/display_state_logic.h"
#include "src/ui/display.h"
#include "src/ui/display_glance.h"
#include "src/ui/display_dhw.h"
#include "src/ui/display_energy.h"
#include "src/ui/display_system.h"
#include "src/diag/safe_mode.h"
#include "src/net/updater.h"
#include "src/core/features.h"
#include "src/core/persistence.h"
#include "src/util/time_compare.h"
#include "src/hw/event_log.h"
#include "config.h"

#include <Arduino.h>

namespace display {
namespace state {

#if HEATSYNC_HAS_DISPLAY

namespace {

// 16-bit 565 colour helpers. Direct hex would work too but named
// constants survive a future palette tweak without grep-and-replace.
constexpr uint16_t COLOR_BLACK  = 0x0000;
constexpr uint16_t COLOR_WHITE  = 0xFFFF;
constexpr uint16_t COLOR_GREEN  = 0x07E0;
constexpr uint16_t COLOR_AMBER  = 0xFD20;
constexpr uint16_t COLOR_RED    = 0xF800;
constexpr uint16_t COLOR_DIM    = 0x8410;  // 50% grey

Page     s_currentPage      = Page::Glance;
Override s_currentOverride  = Override::None;

// Track the last-rendered state so we know when a full redraw is due.
// Sentinel values cause the first tick to always render.
Page     s_renderedPage     = Page::_Count;
Override s_renderedOverride = static_cast<Override>(255);

// Content hash of the most recently rendered page. Compared against
// the current hash each tick to decide whether the same page needs a
// redraw (room temp updated, mode changed, …). Phase 5b: only the
// Glance page implements contentHash(); other pages return 0 and
// always redraw. Phases 5c–5d will fill in the rest.
uint32_t s_renderedHash     = 0;

uint32_t s_lastButtonMs     = 0;
uint32_t s_lastRenderMs     = 0;

// Bound HvacConfig — read on every tick for visibility flags + on
// applyConfig() for brightness. nullptr until bindConfig() runs.
HvacConfig *s_cfg           = nullptr;

// Preview window state. When the operator clicks "Preview" in
// /config/display, the API stages their pending values into the
// bound HvacConfig (in-memory, NOT saved), applies them via
// applyConfig(), and sets s_previewExpiresMs. tick() reloads from
// NVS when the timer passes, undoing the preview. A real save
// (POST /api/display/config) clears the timer so the change sticks.
constexpr uint32_t PREVIEW_WINDOW_MS = 30000;
bool     s_previewActive    = false;
uint32_t s_previewStartedMs = 0;

// Return true if the given page is currently enabled in config. A
// missing config (s_cfg == nullptr) treats everything as enabled —
// that's the pre-bindConfig boot state, where we want default-on.
bool pageEnabled(Page p) {
    if (!s_cfg) return true;
    switch (p) {
        case Page::Glance: return s_cfg->displayShowGlance;
        case Page::Dhw:    return s_cfg->displayShowDhw;
        case Page::Energy: return s_cfg->displayShowEnergy;
        case Page::System: return s_cfg->displayShowSystem;
        case Page::_Count: return false;
    }
    return true;
}

// Until splash hold expires, tick() returns immediately so the boot
// logo stays visible. Set false on the first tick that crosses the
// SPLASH_HOLD_MS threshold; subsequent ticks render the state machine.
bool s_splashHoldActive     = true;

// True when the user has pressed the button since boot — until then
// the auto-revert timer is not armed (no point reverting from a page
// no one asked to see).
bool s_buttonEverPressed    = false;

// Determine which override (if any) should preempt the cycle. Reads
// the live conditions, flattens to scalars, calls the pure resolver
// (which is testable on the host — see display_state_logic.h).
Override resolveOverride() {
    bool otaInstalling = false;
#if HEATSYNC_OTA_ENABLED
    const UpdateInfo *info = updaterGetInfo();
    otaInstalling = info && info->installing;
#endif
    const bool setupActive    = false;   // 5d work
    const bool safeModeActive = safeMode::active();
    const bool faultActive    = false;   // 5d work
    return resolveOverridePure(otaInstalling, setupActive,
                               safeModeActive, faultActive);
}

// Phase 5a stub renderers. All four cycle pages and four override
// states get a centred placeholder string. Phase 5b replaces the
// Glance renderer with real live-state content; phases 5c–5d
// replace the rest.

void renderPlaceholder(const char *title, uint16_t bgColor,
                       uint16_t textColor) {
    display::fillScreen(bgColor);
    const int cx = display::width()  / 2;
    const int cy = display::height() / 2;
    display::drawCenteredText(title, cx, cy, textColor, 2);
}

void renderPage(Page p) {
    switch (p) {
        case Page::Glance: display::glance::render();      break;
        case Page::Dhw:    display::dhw::render();         break;
        case Page::Energy: display::energy::render();      break;
        case Page::System: display::system_page::render(); break;
        case Page::_Count: break;   // unreachable
    }
}

// Content hash for the currently-active page. All four pages are
// hash-aware as of 5c; redraws happen only when the visible values
// actually change.
uint32_t pageContentHash(Page p) {
    switch (p) {
        case Page::Glance: return display::glance::contentHash();
        case Page::Dhw:    return display::dhw::contentHash();
        case Page::Energy: return display::energy::contentHash();
        case Page::System: return display::system_page::contentHash();
        case Page::_Count: return 0;
    }
    return 0;
}

void renderOverride(Override o) {
    switch (o) {
        case Override::OtaInstall:
            renderPlaceholder("OTA…",     COLOR_BLACK, COLOR_WHITE);
            break;
        case Override::Setup:
            renderPlaceholder("Setup",    COLOR_BLACK, COLOR_WHITE);
            break;
        case Override::SafeMode:
            // Amber background per ADR-009 visual rules.
            renderPlaceholder("SAFE",     COLOR_AMBER, COLOR_BLACK);
            break;
        case Override::Fault:
            // Red background per ADR-009 visual rules.
            renderPlaceholder("FAULT",    COLOR_RED,   COLOR_WHITE);
            break;
        case Override::None: break;     // unreachable here
    }
}

} // namespace

void tick(uint32_t now) {
    if (!display::ready()) return;

    // Preview expiry. If the operator staged values but didn't press
    // Save, revert in-memory HvacConfig from NVS so the screen drops
    // back to the persisted state. Same elapsedAtLeast helper used
    // for auto-revert — safe against the same cross-context underflow
    // (preview is started from a WebServer handler, expires checked
    // from the loop's `now`).
    if (s_previewActive && s_cfg &&
        heatsync::time_compare::elapsedAtLeast(
            now, s_previewStartedMs, PREVIEW_WINDOW_MS)) {
        loadHvacConfig(*s_cfg);
        applyConfig();
        s_previewActive = false;
        EVT_I("display · preview expired — reverted from NVS");
    }

    // Splash hold — keep the logo on screen for SPLASH_HOLD_MS so the
    // user gets to see "device booted cleanly" before the live UI
    // takes over. Once we cross the threshold we never re-enter this
    // branch (s_splashHoldActive latches false).
    if (s_splashHoldActive) {
        if (now < SPLASH_HOLD_MS) return;
        s_splashHoldActive = false;
        // Fall through to first render below.
    }

    // Render rate cap — only consider rendering once per second. The
    // tick still runs every loop iteration (cheap) but pixel writes
    // are throttled. Doesn't apply on the very first render after
    // splash hold, so the screen transitions immediately when the
    // splash clears.
    if (s_lastRenderMs != 0 &&
        heatsync::time_compare::stillWithin(now, s_lastRenderMs,
                                            MIN_RENDER_INTERVAL_MS)) {
        return;
    }

    // Resolve override + auto-revert. The "should we revert?" check
    // is the pure shouldAutoRevert() function from display_state_logic.h
    // — exercised by host-side tests (see test/test_display_state.cpp).
    Override desired = resolveOverride();
    if (shouldAutoRevert(s_currentPage, desired, s_buttonEverPressed,
                         now, s_lastButtonMs, AUTO_REVERT_MS)) {
        s_currentPage = Page::Glance;
    }
    s_currentOverride = desired;

    // Decide whether to redraw. Three triggers:
    //   1. Override entered or exited (different banner / cycle).
    //   2. Page switched (cycle navigation).
    //   3. Same page, but its content hash changed (live values
    //      updated). Pages without a hash impl return 0, which causes
    //      a redraw only on (1) or (2) — fine for placeholder stubs.
    const bool overrideChanged = (desired != s_renderedOverride);
    const bool pageChanged     = (desired == Override::None) &&
                                  (s_currentPage != s_renderedPage);

    uint32_t currentHash = 0;
    if (desired == Override::None) {
        currentHash = pageContentHash(s_currentPage);
    }
    const bool contentChanged =
        (desired == Override::None) &&
        !pageChanged && !overrideChanged &&
        currentHash != s_renderedHash;

    if (!overrideChanged && !pageChanged && !contentChanged) return;

    if (desired != Override::None) {
        renderOverride(desired);
        s_renderedHash = 0;   // overrides don't carry a content hash
    } else {
        renderPage(s_currentPage);
        s_renderedHash = currentHash;
    }
    s_renderedPage     = s_currentPage;
    s_renderedOverride = desired;
    s_lastRenderMs     = now;
}

void onButtonShortPress() {
    s_lastButtonMs       = millis();
    s_buttonEverPressed  = true;

    // Don't cycle while an override owns the screen. ADR-009 §"Button
    // behaviour" details override-specific acknowledgement actions;
    // those are 5d work. For 5a a press during an override is a
    // no-op (just resets the timer, which has no effect during
    // overrides).
    if (s_currentOverride != Override::None) return;

    // Advance to the next ENABLED page via the pure cycle algorithm
    // in display_state_logic.h. Pages are skipped per the user's
    // displayShow* flags; an all-disabled config leaves the current
    // page unchanged (host-tested).
    const bool enabled[4] = {
        pageEnabled(Page::Glance),
        pageEnabled(Page::Dhw),
        pageEnabled(Page::Energy),
        pageEnabled(Page::System),
    };
    s_currentPage = nextEnabledPage(s_currentPage, enabled);
}

Page     currentPage()     { return s_currentPage; }
Override currentOverride() { return s_currentOverride; }

void forceRedraw() {
    // Invalidate the render-cache sentinels + clear the rate-limit
    // timestamp so the next tick() unconditionally redraws.
    s_renderedPage     = Page::_Count;
    s_renderedOverride = static_cast<Override>(255);
    s_renderedHash     = 0;
    s_lastRenderMs     = 0;
    s_splashHoldActive = false;   // also drop the boot-splash gate
}

void setPage(Page p) {
    if (static_cast<uint8_t>(p) >= static_cast<uint8_t>(Page::_Count)) return;
    s_currentPage       = p;
    s_lastButtonMs      = millis();
    s_buttonEverPressed = true;
    // Don't force a redraw here — the dirty-flag path will detect
    // the page change naturally. forceRedraw() exists separately
    // for testing the render path independent of state changes.
}

void bindConfig(HvacConfig &cfg) {
    s_cfg = &cfg;
    applyConfig();
}

void startPreview() {
    if (!s_cfg) return;
    s_previewActive    = true;
    s_previewStartedMs = millis();
    applyConfig();   // apply the staged values to the live screen
    EVT_I("display · preview armed for %u s", (unsigned)(PREVIEW_WINDOW_MS / 1000));
}

void clearPreview() { s_previewActive = false; }

bool isPreviewActive() { return s_previewActive; }

void applyConfig() {
    if (!s_cfg) return;
    // Apply brightness immediately. Future (phase 5e) idle-dim path
    // will track this as the "awake" brightness and dim from here.
    display::setBrightness(s_cfg->displayBrightness);
    // If the currently-displayed page is now disabled, move to the
    // first enabled page (Glance preferred). Forces a redraw via
    // the dirty-flag path on the next tick.
    if (!pageEnabled(s_currentPage)) {
        for (uint8_t i = 0; i < static_cast<uint8_t>(Page::_Count); ++i) {
            Page p = static_cast<Page>(i);
            if (pageEnabled(p)) { s_currentPage = p; return; }
        }
    }
}

#else  // HEATSYNC_HAS_DISPLAY

void     tick(uint32_t)         {}
void     onButtonShortPress()   {}
Page     currentPage()          { return Page::Glance; }
Override currentOverride()      { return Override::None; }
void     forceRedraw()          {}
void     setPage(Page)          {}
void     bindConfig(HvacConfig &) {}
void     applyConfig()          {}
void     startPreview()         {}
void     clearPreview()         {}
bool     isPreviewActive()      { return false; }

#endif

} // namespace state
} // namespace display
