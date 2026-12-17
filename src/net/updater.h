#ifndef UPDATER_H
#define UPDATER_H

#include <Arduino.h>
#include "config.h"

// In-app firmware updater. Polls a JSON manifest on the docs site,
// compares the advertised version against ours, and (when triggered)
// downloads + flashes the new binary via the ESP32 OTA partition.
//
// Discipline:
//   • Check: cheap (~3 KB GET), runs on a configurable cadence. Off by
//     default until the user opts in.
//   • Install: synchronous (~30-60 s of blocked main loop). Triggered
//     either by the user clicking Install in the UI, or — if auto-
//     install is enabled AND the current local hour falls in the user's
//     "quiet window" — automatically. Defaults to prompted.
//
// Manifest schema (served at https://heatsync.dev/firmware/manifest.json):
//   {
//     "channel": "stable",
//     "version": "0.5.0",
//     "released": "2026-05-22T08:00:00Z",
//     "hardware": "atom_s3",
//     "url": "https://.../v0.5.0/firmware.bin",
//     "sha256": "abc...",
//     "size": 1872384,
//     "min_previous_version": "0.0.0",
//     "notes_url": "https://.../changelog/#050"
//   }

#define UPDATER_VERSION_LEN  24
#define UPDATER_URL_LEN     160
#define UPDATER_NOTES_LEN   120
#define UPDATER_NOTES_BODY  512    // inline highlight bullets (newline-separated)
#define UPDATER_RELEASED_LEN 24
#define UPDATER_HASH_LEN     65    // 64 hex + null
#define UPDATER_ERR_LEN      96

struct UpdateInfo {
    bool     checked;                                  // any check performed?
    bool     newAvailable;
    bool     installing;                               // download in progress
    uint8_t  installPct;                               // 0-100 during install
    char     currentVersion[UPDATER_VERSION_LEN];
    char     latestVersion [UPDATER_VERSION_LEN];
    char     binaryUrl     [UPDATER_URL_LEN];
    char     sha256        [UPDATER_HASH_LEN];
    uint32_t binarySize;
    char     notesUrl      [UPDATER_NOTES_LEN];
    char     notesBody     [UPDATER_NOTES_BODY];       // inline highlight bullets
    char     released      [UPDATER_RELEASED_LEN];
    uint32_t lastCheckedEpoch;                         // unix seconds
    uint32_t lastCheckMs;                              // millis at last attempt
    char     lastError     [UPDATER_ERR_LEN];
};

void setupUpdater(HvacConfig &cfg);
void updaterTick();                  // call from loopWebServer

// Mark the running OTA image as valid right now, bypassing the
// rollback-safety delay. Defeats rollback for THIS boot; the next
// boot's image still goes through PENDING_VERIFY. Currently called
// from setup() during ADR-008 phase 3 bring-up so rapid dev-iteration
// OTAs aren't silently reverted. Idempotent.
void markOtaValidImmediately();

// User-triggered actions. Both are non-blocking — they set a flag that
// the next updaterTick() picks up. Status visible via updaterGetInfo().
void updaterRequestCheck();
void updaterRequestInstall();

const UpdateInfo *updaterGetInfo();

// SemVer comparison. Returns: negative if a < b, 0 if equal, positive
// if a > b. Strips any "-suffix" (prerelease / dirty marker) before
// comparing X.Y.Z numerically. Exported for unit-testing.
int updaterCompareVersions(const char *a, const char *b);

#endif // UPDATER_H
