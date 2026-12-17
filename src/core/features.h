#ifndef HEATSYNC_FEATURES_H
#define HEATSYNC_FEATURES_H

// ─── HEATSYNC_OTA_ENABLED ─────────────────────────────────────────────────
// 0 — USB-only mode. Uses the huge_app partition layout (single 3.0 MB
//     app slot, no dual OTA slots). The auto-updater + browser /update
//     paths are compiled out; `/api/update/status` returns a static
//     "OTA disabled" payload so the dashboard's update card still renders.
//
// 1 — OTA-enabled (DEFAULT on the Atom S3 Lite). Uses the sketch-local
//     `partitions.csv` (two 3.0 MB app slots + ~2 MB SPIFFS, total
//     8 MB). Full auto-updater + browser-upload paths active. ~1.32 MB
//     headroom over the current binary, so there's plenty of room for
//     binary growth before we hit the OTA install threshold again.
//
// partitions.csv at sketch root overrides whatever PartitionScheme=
// is passed to arduino-cli, so build.sh's BOARD_OPTS becomes more of a
// fallback for non-sketch-aware tools. KEEP this flag and partitions.csv
// in sync — if you set this to 0 and don't update partitions.csv,
// Update.begin() will silently break on first OTA attempt.
#define HEATSYNC_OTA_ENABLED 1

// ─── HEATSYNC_HAS_DISPLAY ─────────────────────────────────────────────────
// 0 — No onboard LCD. Atom S3 Lite builds. Display module compiles
//     out entirely, no M5GFX dependency.
//
// 1 — 0.85" 128×128 GC9107 onboard LCD present. AtomS3R (see ADR-008).
//     The basic AtomS3 has the screen too but we don't formally
//     support that variant.
//
// Compile-time gate rather than runtime detection because including
// M5GFX pulls in display drivers we don't want in Lite builds
// (~25 KB of flash). Default is 1 from 2026-06-03 (the AtomS3R is
// the primary supported board per ADR-008).
#if defined(HEATSYNC_BOARD_DEVBOARD)
#define HEATSYNC_HAS_DISPLAY 0   // the HeatSync board has no screen
#else
#define HEATSYNC_HAS_DISPLAY 1
#endif

#endif // HEATSYNC_FEATURES_H
