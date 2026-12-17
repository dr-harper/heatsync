#include "src/net/updater.h"
#include "src/net/net_resource.h"
#include "src/net/https_worker.h"
#include "src/diag/watchdog.h"
#include "src/diag/heap_watch.h"
#include "src/util/json_scan.h"
#include "src/core/features.h"
#include "src/hw/event_log.h"
#include "src/ble/ble_sensor.h"          // for BleScanPause RAII helper (install path)
#include "src/analysis/baseline.h"
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include "src/security/tls_ca_bundle.h"
#include <HTTPClient.h>
#include <Update.h>
#include <mbedtls/sha256.h>
#include <esp_ota_ops.h>
#include <time.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <esp_task_wdt.h>

namespace {

constexpr const char *MANIFEST_HOST = "heatsync.dev";
constexpr const char *MANIFEST_PATH = "/firmware/manifest.json";
constexpr uint32_t    POLL_PERIOD_MS = 6UL * 3600UL * 1000UL;   // every 6 h
constexpr uint32_t    RETRY_AFTER_FAIL_MS = 30UL * 60UL * 1000UL; // 30 min

UpdateInfo  info;
HvacConfig *cfgPtr = nullptr;
bool        checkRequested   = false;
bool        installRequested = false;
bool        firstCheckScheduled = false;
bool        otaValidated     = false;        // rollback safety state
uint32_t    bootMs           = 0;

// Async worker — same pattern as carbon.cpp and weather.cpp. The
// manifest check is short (1–3 s) but downloadAndFlash takes 30–60 s
// blocking on TLS + firmware streaming. Running those from the main
// loop would freeze the WebServer / MQTT publishes for the duration
// (and we'd see "Recv failure: Connection reset by peer" on every
// dashboard request during an install). Execution runs on the shared
// HTTPS worker (src/net/https_worker.cpp) — the tick enqueues either
// UpdaterCheck or UpdaterInstall and the worker dispatches.
//
// Job-kind separation lives in the HttpsJobKind enum, not a local
// state variable. The auto-install gate uses httpsWorkerIsPending()
// to avoid stacking work on top of an already-queued check.
SemaphoreHandle_t infoMutex         = nullptr;

struct InfoLock {
    bool held;
    InfoLock() : held(false) {
        if (infoMutex) held = (xSemaphoreTake(infoMutex, pdMS_TO_TICKS(50)) == pdTRUE);
    }
    ~InfoLock() { if (held && infoMutex) xSemaphoreGive(infoMutex); }
};

// Rollback-safety gate. ESP-IDF marks a freshly-installed OTA image as
// PENDING_VERIFY on first boot. If we never call mark_app_valid the
// bootloader assumes the new firmware is broken and reverts on the next
// reset. Calling mark_app_valid too eagerly defeats the safety net —
// so we wait for the main loop to have iterated healthily for some
// seconds before declaring this boot a success. Idempotent; no-op
// when the image is already valid (normal boots).
//
// 5 s strikes the balance: long enough that an init-time crash
// definitely rolls back (loopTask doesn't even reach 5 s before
// crashing in the failure modes we care about — bad WiFi config,
// missing partition, NimBLE init explosion, broken FreeRTOS task
// table). Short enough that back-to-back OTAs during dev iteration
// don't get silently rolled back because the previous boot hadn't
// validated yet.
//
// Was 30 s originally — burned a session of "why isn't my new
// firmware running" during the AtomS3R bring-up. Each OTA before
// 30 s rolled back to the previously-validated image, so the user
// observed stale behaviour despite Update.end() reporting success.
constexpr uint32_t OTA_VALIDATE_DELAY_MS = 5UL * 1000UL;

void maybeMarkOtaValid() {
    if (otaValidated) return;
    if (millis() - bootMs < OTA_VALIDATE_DELAY_MS) return;
    const esp_partition_t *running = esp_ota_get_running_partition();
    if (!running) { otaValidated = true; return; }
    esp_ota_img_states_t state;
    if (esp_ota_get_state_partition(running, &state) != ESP_OK) {
        otaValidated = true;     // can't read state — don't keep retrying
        return;
    }
    if (state == ESP_OTA_IMG_PENDING_VERIFY) {
        if (esp_ota_mark_app_valid_cancel_rollback() == ESP_OK) {
            EVT_W("update · OTA image marked valid after %u s healthy boot",
                  (unsigned)((millis() - bootMs) / 1000));
        } else {
            EVT_E("update · mark_app_valid failed");
        }
    }
    otaValidated = true;
}

void setError(const char *fmt, ...) {
    va_list ap; va_start(ap, fmt);
    vsnprintf(info.lastError, sizeof(info.lastError), fmt, ap);
    va_end(ap);
}

bool performCheck() {
    info.lastCheckMs = millis();

    // Manifest GET via the shared HTTPS resource — gates, mutex,
    // BLE pause, and retry loop all live in net_resource now. Three
    // attempts mirrors the old behaviour; manifest body is <1 KB so
    // the body buffer cost is negligible.
    net_resource::FetchOpts opts{};
    opts.moduleName      = "update";
    opts.host            = MANIFEST_HOST;
    opts.userAgent       = "HeatSync/1.0 (update-check)";
    opts.minLargestBlock = 35 * 1024;
    opts.maxAttempts     = 3;

    String body;
    int    code = 0;
    auto   res  = net_resource::fetchString(opts, MANIFEST_PATH, body, &code);
    if (!net_resource::resultIsOk(res)) {
        setError("manifest fetch failed (%s, code=%d)",
                 net_resource::resultString(res), code);
        return false;
    }

    String version   = json_scan::stringField(body, "version");
    String url       = json_scan::stringField(body, "url");
    String sha       = json_scan::stringField(body, "sha256");
    String notes     = json_scan::stringField(body, "notes_url");
    String notesBody = json_scan::stringField(body, "notes");
    String released  = json_scan::stringField(body, "released");
    String hw        = json_scan::stringField(body, "hardware");
    uint32_t size    = (uint32_t)json_scan::intField(body, "size", 0);

    // notesBody comes back with escaped sequences (\n, \", \\) intact —
    // json_scan::stringField doesn't decode them. Replace \n with literal
    // newlines so the device's web UI can split + render bullet lines.
    notesBody.replace("\\n", "\n");
    notesBody.replace("\\\"", "\"");
    notesBody.replace("\\\\", "\\");

    if (version.length() == 0 || url.length() == 0 || sha.length() != 64) {
        setError("manifest fields missing or malformed");
        EVT_W("update · manifest malformed (v='%s' url=%u sha=%u)",
              version.c_str(), url.length(), sha.length());
        return false;
    }
    // Hardware-variant gate. Belt-and-braces: if the manifest doesn't
    // match our build target, refuse — we don't have a way to detect
    // hardware mismatch from a flashed binary alone.
    if (hw.length() > 0 && hw != "atom_s3") {
        setError("hardware mismatch (manifest=%s, ours=atom_s3)", hw.c_str());
        EVT_W("update · hardware mismatch (manifest=%s)", hw.c_str());
        return false;
    }

    strncpy(info.latestVersion, version.c_str(), sizeof(info.latestVersion) - 1);
    strncpy(info.binaryUrl,     url.c_str(),     sizeof(info.binaryUrl) - 1);
    strncpy(info.sha256,        sha.c_str(),     sizeof(info.sha256) - 1);
    strncpy(info.notesUrl,      notes.c_str(),   sizeof(info.notesUrl) - 1);
    strncpy(info.notesBody,     notesBody.c_str(), sizeof(info.notesBody) - 1);
    info.notesBody[sizeof(info.notesBody) - 1] = '\0';
    strncpy(info.released,      released.c_str(),sizeof(info.released) - 1);
    info.binarySize = size;
    info.lastError[0] = '\0';
    info.lastCheckedEpoch = (uint32_t)time(nullptr);
    info.checked = true;
    info.newAvailable = updaterCompareVersions(info.currentVersion, info.latestVersion) < 0;

    EVT_I("update · current=%s latest=%s new=%d",
          info.currentVersion, info.latestVersion, info.newAvailable);
    return true;
}

// Streams the firmware binary into Update.writeStream while computing
// SHA-256 in parallel. Update.writeStream yields cooperatively so the
// watchdog doesn't fire over a 30-60 s download.
//
// On success: device reboots. On failure: returns false, leaves a
// description in info.lastError. Synchronous + blocks the main loop.
bool downloadAndFlash() {
    info.installing = true;
    info.installPct = 0;
    uint32_t t0 = millis();
    EVT_W("update · install start → %s (%u bytes)", info.latestVersion, info.binarySize);

    if (WiFi.status() != WL_CONNECTED) {
        setError("wifi not ready"); info.installing = false; return false;
    }
    if (info.binarySize == 0 || info.binarySize > 3000000) {
        setError("bad size %u", info.binarySize); info.installing = false; return false;
    }

    // Acquire the shared HTTPS mutex for the full install duration —
    // an install can take 30-60 s and pulling the mutex prevents
    // carbon / weather / octopus from concurrently demanding heap
    // for their own TLS handshakes during that window. We use the
    // long timeout (120 s) because the manifest check we just did
    // may still be holding the mutex if it lingered on a slow GET.
    net_resource::ExclusiveHttps httpsLock(120 * 1000);
    if (!httpsLock.ok()) {
        setError("HTTPS lock held >120s — another fetch is stuck");
        info.installing = false;
        return false;
    }

    // Pause BLE for the entire download. The TLS handshake AND the
    // streaming reads both benefit — frees ~90 KB of NimBLE heap +
    // hands the antenna fully over to WiFi. RAII auto-resumes on
    // any return path; if we successfully complete Update.end() the
    // device reboots, so the resume in the destructor is moot but
    // costs nothing.
    BleScanPause _blePause;
    heapWatch::Phase _hp("updater::install");   // attribution for heap dips

    WiFiClientSecure client;
    security::applyCaBundle(client);
    client.setHandshakeTimeout(12);
    client.setTimeout(30000);

    HTTPClient https;
    https.setConnectTimeout(10000);
    https.setTimeout(60000);
    https.setUserAgent("HeatSync/1.0 (install)");
    https.setFollowRedirects(HTTPC_FORCE_FOLLOW_REDIRECTS);    // releases redirect to S3
    if (!https.begin(client, info.binaryUrl)) {
        setError("https.begin failed"); info.installing = false; return false;
    }
    int code = https.GET();
    if (code != 200) {
        https.end();
        setError("HTTP %d on download", code);
        info.installing = false;
        return false;
    }
    int contentLen = https.getSize();
    if (contentLen <= 0 || (uint32_t)contentLen != info.binarySize) {
        https.end();
        setError("size mismatch (manifest=%u, server=%d)", info.binarySize, contentLen);
        info.installing = false;
        return false;
    }
    if (!Update.begin(contentLen)) {
        https.end();
        setError("Update.begin: %s", Update.errorString());
        info.installing = false;
        return false;
    }

    // Stream + hash in lockstep. Read up to 4 KB at a time, hand to
    // Update.write() AND mbedtls_sha256_update so we can verify after.
    mbedtls_sha256_context ctx;
    mbedtls_sha256_init(&ctx);
    mbedtls_sha256_starts(&ctx, 0);

    WiFiClient *stream = https.getStreamPtr();
    uint8_t buf[1024];
    uint32_t totalRead = 0;
    uint32_t lastProgressLog = millis();
    // The worker task is enrolled with the watchdog at dispatch entry
    // (see https_worker.cpp's WatchdogPetScope). The download loop
    // below runs for 30-60s on typical TLS speeds — well past the
    // 30s WDT timeout — so we pet on every iteration via the IDF
    // API directly. Constructing another WatchdogPetScope here would
    // double-add the task and its dtor would unenrol while we're
    // still meant to be watched.
    while (https.connected() && totalRead < (uint32_t)contentLen) {
        esp_task_wdt_reset();
        size_t avail = stream->available();
        if (avail == 0) { delay(5); continue; }
        size_t toRead = avail > sizeof(buf) ? sizeof(buf) : avail;
        int n = stream->readBytes(buf, toRead);
        if (n <= 0) break;
        if (Update.write(buf, n) != (size_t)n) {
            mbedtls_sha256_free(&ctx);
            https.end();
            Update.abort();
            setError("Update.write: %s", Update.errorString());
            info.installing = false;
            return false;
        }
        mbedtls_sha256_update(&ctx, buf, n);
        totalRead += n;
        info.installPct = (uint8_t)((100ULL * totalRead) / contentLen);
        if (millis() - lastProgressLog > 5000) {
            EVT_I("update · install %u%% (%u/%u bytes)",
                  info.installPct, totalRead, contentLen);
            lastProgressLog = millis();
        }
    }
    https.end();

    if (totalRead != (uint32_t)contentLen) {
        mbedtls_sha256_free(&ctx);
        Update.abort();
        setError("download short (%u/%u)", totalRead, contentLen);
        info.installing = false;
        return false;
    }

    uint8_t  hashRaw[32];
    char     hashHex[65];
    mbedtls_sha256_finish(&ctx, hashRaw);
    mbedtls_sha256_free(&ctx);
    for (int i = 0; i < 32; i++) snprintf(hashHex + i * 2, 3, "%02x", hashRaw[i]);
    hashHex[64] = '\0';

    if (strcasecmp(hashHex, info.sha256) != 0) {
        Update.abort();
        setError("sha256 mismatch");
        EVT_E("update · SHA256 mismatch expected=%s got=%s", info.sha256, hashHex);
        info.installing = false;
        return false;
    }

    if (!Update.end(true)) {
        setError("Update.end: %s", Update.errorString());
        EVT_E("update · Update.end failed: %s", Update.errorString());
        info.installing = false;
        return false;
    }

    uint32_t dur = millis() - t0;
    EVT_W("update · install OK in %lu ms — rebooting into v%s",
          (unsigned long)dur, info.latestVersion);
    info.installPct = 100;
    delay(500);    // let the event log persist
    ESP.restart();
    return true;     // unreachable
}

}   // namespace

// ─── Public API ───────────────────────────────────────────────────────────

// Mark the running OTA image as valid IMMEDIATELY at boot, bypassing
// the rollback-safety delay. Use sparingly — defeats the rollback
// safety. Currently used to break out of dev-iteration cycles where
// rapid back-to-back OTAs would roll back to the last-validated image
// (ADR-008 phase 3 bring-up). Must have external linkage (outside the
// anonymous namespace) so samsung_controller.ino can call it.
void markOtaValidImmediately() {
    if (otaValidated) return;
    const esp_partition_t *running = esp_ota_get_running_partition();
    if (!running) { otaValidated = true; return; }
    esp_ota_img_states_t state;
    if (esp_ota_get_state_partition(running, &state) != ESP_OK) {
        otaValidated = true;
        return;
    }
    if (state == ESP_OTA_IMG_PENDING_VERIFY) {
        esp_ota_mark_app_valid_cancel_rollback();
        EVT_W("update · OTA image marked valid IMMEDIATELY (dev mode)");
    }
    otaValidated = true;
}

void setupUpdater(HvacConfig &cfg) {
    cfgPtr = &cfg;
    memset(&info, 0, sizeof(info));
    strncpy(info.currentVersion, FW_VERSION, sizeof(info.currentVersion) - 1);
    info.lastCheckMs = (uint32_t)-((int32_t)POLL_PERIOD_MS);   // first check ~immediately
    firstCheckScheduled = true;
    bootMs = millis();

    // Shared HTTPS worker (src/net/https_worker.cpp) executes the
    // manifest check + the OTA install — we just register the info
    // mutex here. In USB-only mode (HEATSYNC_OTA_ENABLED=0) the
    // routes that would enqueue work are compiled out, so this is a
    // no-op cost beyond the mutex.
#if HEATSYNC_OTA_ENABLED
    infoMutex = xSemaphoreCreateMutex();
#endif

    // If we booted from a freshly-OTA'd image, the partition is in
    // PENDING_VERIFY state. We don't mark it valid here — the main
    // loop must run for OTA_VALIDATE_DELAY_MS first. If the new
    // firmware crashes / wedges before that, the bootloader reverts
    // to the previous partition on next reset. That's the rollback
    // safety net.
    const esp_partition_t *running = esp_ota_get_running_partition();
    esp_ota_img_states_t state = ESP_OTA_IMG_VALID;
    if (running) esp_ota_get_state_partition(running, &state);
    if (state == ESP_OTA_IMG_PENDING_VERIFY) {
        EVT_W("update · booted into pending-verify image — will validate after %u s",
              (unsigned)(OTA_VALIDATE_DELAY_MS / 1000));
    }
}

// Worker handlers — invoked by the shared HTTPS worker task. The
// HTTPS work blocks only the worker; main loop continues servicing
// WebServer / MQTT. Both gates re-check state inside the handler in
// case it changed between enqueue and dispatch (e.g. user disabled
// OTA in the few hundred ms the job sat in the queue).
void updaterHandleCheckJob() {
    performCheck();
}

void updaterHandleInstallJob() {
    if (!info.installing) {
        downloadAndFlash();   // either reboots or returns with error set
    }
}

void updaterTick() {
    if (!cfgPtr) return;
    if (baseline::isActive()) return;   // pause HTTPS fetches during calibration
    maybeMarkOtaValid();

    // Main-loop side: decide whether to schedule a check or install,
    // then poke the worker. The worker does the blocking HTTPS work.
    uint32_t now = millis();
    bool dueRegular = cfgPtr->updateAutoCheck && (now - info.lastCheckMs) >= POLL_PERIOD_MS;
    bool dueRetry   = info.lastError[0] && (now - info.lastCheckMs) >= RETRY_AFTER_FAIL_MS;

    if (installRequested) {
        installRequested = false;
        httpsWorkerEnqueue(HttpsJobKind::UpdaterInstall);
    } else if (firstCheckScheduled || checkRequested || dueRegular || dueRetry) {
        firstCheckScheduled = false;
        checkRequested = false;
        httpsWorkerEnqueue(HttpsJobKind::UpdaterCheck);
    }

    // Auto-install gate stays on the main loop — it's just a clock-time
    // window check, no HTTPS work. If we're inside the window and a new
    // version is available, fire the install via the worker. Skip if
    // either updater kind is already pending (queued or executing) so
    // we don't stack work — matches the old `pendingJob == Job::None`
    // guard exactly.
    if (info.newAvailable && cfgPtr->updateAutoInstall && !info.installing &&
        !httpsWorkerIsPending(HttpsJobKind::UpdaterCheck) &&
        !httpsWorkerIsPending(HttpsJobKind::UpdaterInstall)) {
        time_t e = time(nullptr);
        if (e > 24 * 3600) {     // NTP synced
            struct tm tmv; localtime_r(&e, &tmv);
            uint8_t h  = tmv.tm_hour;
            uint8_t s0 = cfgPtr->updateWindowStartHour;
            uint8_t e0 = cfgPtr->updateWindowEndHour;
            bool inWindow = (s0 == e0) ? false
                          : (s0 < e0)  ? (h >= s0 && h < e0)
                                       : (h >= s0 || h < e0);   // wraps midnight
            if (inWindow) {
                EVT_W("update · auto-install firing (window %u-%u, now %u)", s0, e0, h);
                httpsWorkerEnqueue(HttpsJobKind::UpdaterInstall);
            }
        }
    }
}

void updaterRequestCheck()   { checkRequested   = true; }
void updaterRequestInstall() { installRequested = true; }

// Snapshot pattern — same as carbonGet / weatherGet. Brief lock,
// copy, return pointer to function-local static. Callers (the web
// handlers) finish using the result before the next call.
const UpdateInfo *updaterGetInfo() {
    static UpdateInfo snap;
    if (infoMutex && xSemaphoreTake(infoMutex, pdMS_TO_TICKS(50)) == pdTRUE) {
        snap = info;
        xSemaphoreGive(infoMutex);
    }
    return &snap;
}

// SemVer compare. Strips "-anything" suffix from each operand and
// compares X.Y.Z as decimal integers. Returns -1 / 0 / 1.
int updaterCompareVersions(const char *a, const char *b) {
    auto stripAndSplit = [](const char *v, int out[3]) {
        out[0] = out[1] = out[2] = 0;
        int idx = 0;
        int cur = 0;
        bool haveDigit = false;
        for (const char *p = v; *p; p++) {
            if (*p == '-') break;
            if (*p >= '0' && *p <= '9') {
                cur = cur * 10 + (*p - '0');
                haveDigit = true;
            } else if (*p == '.') {
                if (haveDigit && idx < 3) out[idx++] = cur;
                cur = 0; haveDigit = false;
                if (idx >= 3) break;
            } else {
                break;   // unknown char, stop
            }
        }
        if (haveDigit && idx < 3) out[idx] = cur;
    };
    int av[3], bv[3];
    stripAndSplit(a, av);
    stripAndSplit(b, bv);
    for (int i = 0; i < 3; i++) {
        if (av[i] < bv[i]) return -1;
        if (av[i] > bv[i]) return 1;
    }
    return 0;
}
