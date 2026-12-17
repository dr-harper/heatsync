#include "src/analysis/baseline.h"
#include "src/ble/ble_sensor.h"
#include "src/hw/event_log.h"
#include "src/util/time_compare.h"
#include <Arduino.h>
#include <Preferences.h>
#include <WiFi.h>
#include <math.h>
#include <time.h>

namespace baseline {

namespace {

// Window: 8 min settle, 2 min sampling. Total 10 min.
constexpr uint32_t SETTLE_MS    = 8UL * 60UL * 1000UL;
constexpr uint32_t SAMPLING_MS  = 2UL * 60UL * 1000UL;
// 1 Hz sampling → 120 samples across the 2 min window.
constexpr uint32_t SAMPLE_INTERVAL_MS = 1000;
constexpr size_t   MAX_SAMPLES = 130;   // a few extra for slop
// After completion, hold "Persisted" state for 20 s so the UI can
// catch the final result before we drop back to Idle.
constexpr uint32_t PERSISTED_HOLD_MS = 20UL * 1000UL;

State    s_state          = State::Idle;
uint32_t s_startedMs      = 0;
uint32_t s_phaseStartedMs = 0;
uint32_t s_lastSampleMs   = 0;
float    s_samples[MAX_SAMPLES];
size_t   s_sampleCount    = 0;
float    s_lastResultC    = NAN;
float    s_lastResultSd   = NAN;

bool     s_storedValid    = false;
float    s_storedTempC    = NAN;
float    s_storedStddev   = NAN;
uint32_t s_storedEpoch    = 0;
uint32_t s_storedUptime   = 0;

void pauseServices() {
    blePauseScan();
    // BLE is the only one with a direct API call. Carbon/weather/updater
    // /fsv check baseline::isActive() themselves before doing work — we
    // don't need to poke them.
}
void resumeServices() {
    bleResumeScan();
}

float meanOf(const float *a, size_t n) {
    if (n == 0) return NAN;
    double sum = 0;
    for (size_t i = 0; i < n; i++) sum += a[i];
    return (float)(sum / n);
}
float stddevOf(const float *a, size_t n, float mean) {
    if (n < 2) return NAN;
    double sum = 0;
    for (size_t i = 0; i < n; i++) {
        double d = a[i] - mean;
        sum += d * d;
    }
    return (float)sqrt(sum / (n - 1));
}

void persistResult(float mean, float sd) {
    Preferences p;
    if (!p.begin("baseline", false)) {
        EVT_W("baseline · NVS open failed");
        return;
    }
    uint32_t epoch    = (uint32_t)time(nullptr);
    uint32_t uptimeS  = millis() / 1000;
    p.putFloat("temp",   mean);
    p.putFloat("sd",     sd);
    p.putUInt ("epoch",  epoch);
    p.putUInt ("uptime", uptimeS);
    p.end();
    // Refresh in-RAM snapshot so /api/baseline reflects it immediately.
    s_storedValid  = true;
    s_storedTempC  = mean;
    s_storedStddev = sd;
    s_storedEpoch  = epoch;
    s_storedUptime = uptimeS;
}

void finalize() {
    float mean = meanOf(s_samples, s_sampleCount);
    float sd   = stddevOf(s_samples, s_sampleCount, mean);
    s_lastResultC  = mean;
    s_lastResultSd = sd;
    persistResult(mean, sd);
    EVT_I("baseline · captured %.2f °C (sd %.2f, n=%u)",
          mean, sd, (unsigned)s_sampleCount);
    resumeServices();
    s_phaseStartedMs = millis();
    s_state = State::Persisted;
}

}  // namespace

bool isActive() {
    return s_state == State::Settling || s_state == State::Sampling;
}

bool start() {
    if (isActive()) return false;
    s_state          = State::Settling;
    s_startedMs      = millis();
    s_phaseStartedMs = s_startedMs;
    s_sampleCount    = 0;
    pauseServices();
    EVT_I("baseline · capture started (10 min)");
    return true;
}

void cancel() {
    if (!isActive() && s_state != State::Persisted) return;
    resumeServices();
    s_state       = State::Idle;
    s_sampleCount = 0;
    EVT_I("baseline · capture cancelled");
}

void tick(uint32_t nowMs) {
    // s_phaseStartedMs is set both by tick (internal transition) AND
    // by baseline::start() — and start() is called from a WebServer
    // handler (/api/baseline/start) which calls millis() in a fresh
    // context. If the user POSTs to start baseline mid-loop, the
    // next tick(nowMs) sees s_phaseStartedMs > nowMs (the outer
    // loop's `nowMs` was captured earlier). Naive unsigned subtraction
    // underflows; the SETTLE_MS / PERSISTED_HOLD_MS gates fire
    // immediately and the state-machine skips phases. See
    // src/util/time_compare.h.
    switch (s_state) {
        case State::Idle:
            return;

        case State::Settling: {
            if (heatsync::time_compare::elapsedAtLeast(
                    nowMs, s_phaseStartedMs, SETTLE_MS)) {
                s_state = State::Sampling;
                s_phaseStartedMs = nowMs;
                s_lastSampleMs   = nowMs - SAMPLE_INTERVAL_MS;  // sample immediately
                EVT_I("baseline · settle complete, sampling starts");
            }
            return;
        }

        case State::Sampling: {
            // s_lastSampleMs is only ever set inside this tick — same
            // call-path as the comparison — so unsigned subtraction
            // here is safe without the helper.
            if (nowMs - s_lastSampleMs >= SAMPLE_INTERVAL_MS &&
                s_sampleCount < MAX_SAMPLES) {
                s_lastSampleMs = nowMs;
                s_samples[s_sampleCount++] = temperatureRead();
            }
            if (heatsync::time_compare::elapsedAtLeast(
                    nowMs, s_phaseStartedMs, SAMPLING_MS)) {
                finalize();
            }
            return;
        }

        case State::Persisted: {
            if (heatsync::time_compare::elapsedAtLeast(
                    nowMs, s_phaseStartedMs, PERSISTED_HOLD_MS)) {
                s_state = State::Idle;
            }
            return;
        }
    }
}

Status status() {
    Status st{};
    st.state            = s_state;
    st.lastResultC      = s_lastResultC;
    st.lastResultStddev = s_lastResultSd;
    st.storedValid      = s_storedValid;
    st.storedTempC      = s_storedTempC;
    st.storedStddev     = s_storedStddev;
    st.storedEpoch      = s_storedEpoch;
    st.storedUptimeSec  = s_storedUptime;
    if (s_state == State::Settling) {
        uint32_t elapsed = millis() - s_phaseStartedMs;
        st.elapsedSec     = (millis() - s_startedMs) / 1000;
        st.remainingSec   = (SETTLE_MS + SAMPLING_MS - (millis() - s_startedMs)) / 1000;
        (void)elapsed;
    } else if (s_state == State::Sampling) {
        st.elapsedSec        = (millis() - s_startedMs) / 1000;
        st.remainingSec      = (SAMPLING_MS - (millis() - s_phaseStartedMs)) / 1000;
        st.samplesCollected  = (uint32_t)s_sampleCount;
    }
    return st;
}

void loadFromNvs() {
    Preferences p;
    if (!p.begin("baseline", true)) {
        return;
    }
    if (!p.isKey("temp")) {
        p.end();
        return;
    }
    s_storedTempC  = p.getFloat("temp",   NAN);
    s_storedStddev = p.getFloat("sd",     NAN);
    s_storedEpoch  = p.getUInt ("epoch",  0);
    s_storedUptime = p.getUInt ("uptime", 0);
    s_storedValid  = !isnan(s_storedTempC);
    p.end();
    if (s_storedValid) {
        Serial.printf("[baseline] loaded %.2f °C (sd %.2f) from NVS\n",
                      s_storedTempC, s_storedStddev);
    }
}

}  // namespace baseline
