#include "src/analysis/dhw_model.h"
#include "src/ha/live_state.h"
#include "src/ha/ha_bridge.h"
#include "src/hw/event_log.h"
#include "config.h"
#include <Preferences.h>
#include <math.h>
#include <time.h>

extern HaBridge haBridge;
extern HvacConfig hvacConfig;

namespace dhw_model {

namespace {

constexpr const char *NVS_NS  = "dhwmodel";
constexpr const char *NVS_VOL = "volL";
constexpr const char *NVS_UA  = "uaWperK";
constexpr const char *NVS_NCY = "ncyc";
constexpr const char *NVS_NCO = "ncool";

// Gates — same spirit as heat_loss.cpp. Errs on strict; better to have
// fewer clean samples than many noisy ones.
constexpr float    MIN_DELTA_T_HEAT   = 4.0f;     // K — need a real rise to back-solve
constexpr float    MIN_THERMAL_W      = 1000.0f;  // ignore standby modulation
constexpr float    MAX_THERMAL_W      = 30000.0f; // sanity
constexpr uint32_t MIN_HEAT_DURATION_S = 5 * 60;  // ≥5 min to count
constexpr uint32_t MAX_HEAT_DURATION_S = 90 * 60; // walk away if it drags
constexpr float    EMA_ALPHA          = 0.30f;    // smooth across cycles

// Cool-down detection
constexpr uint32_t COOL_MIN_DURATION_S = 4UL * 3600UL;  // need 4+ h of clean idle
constexpr float    COOL_MIN_DELTA_T    = 1.5f;          // and ≥1.5 K of fall
constexpr float    ASSUMED_AMBIENT_C   = 18.0f;         // typical airing-cupboard

// Live state. Module-private, accessed only from tick() + status()
// (both on main loop, no locking needed).
State    s_state         = State::Idle;
uint32_t s_lastTickMs    = 0;
uint32_t s_lastSampleMs  = 0;
float    s_lastThermalKwh = NAN;     // for differentiation

// Heating-cycle accumulators
float    s_cycleStartTankC = NAN;
float    s_cycleLastTankC  = NAN;
uint32_t s_cycleStartedMs  = 0;
float    s_cycleEnergyJ    = 0;      // integrated J in

// Cool-down accumulators
float    s_coolStartTankC  = NAN;
uint32_t s_coolStartedMs   = 0;

// Last finalised cycle (for UI)
float    s_lastCycleVolumeL    = NAN;
float    s_lastCycleDurationMin = NAN;
float    s_lastCycleDeltaT     = NAN;

// EMA estimates
float    s_volumeL          = NAN;
float    s_standingLossUA   = NAN;
uint32_t s_cycleCount       = 0;
uint32_t s_coolEventCount   = 0;

// Helpers ------------------------------------------------------------

const LiveDeviceState *findIndoor() {
    for (const auto &addr : haBridge.addresses()) {
        if (esphome::samsung_ac::get_address_type(addr) ==
            esphome::samsung_ac::AddressType::Indoor && addr.size() != 2) {
            return liveStateGet(addr);
        }
    }
    return nullptr;
}

void persist() {
    Preferences p;
    if (!p.begin(NVS_NS, false)) return;
    p.putFloat(NVS_VOL, s_volumeL);
    p.putFloat(NVS_UA,  s_standingLossUA);
    p.putUInt (NVS_NCY, s_cycleCount);
    p.putUInt (NVS_NCO, s_coolEventCount);
    p.end();
}

void startHeating(const LiveDeviceState *idu, uint32_t nowMs) {
    s_state = State::Heating;
    s_cycleStartTankC = idu->tankTemp;
    s_cycleLastTankC  = idu->tankTemp;
    s_cycleStartedMs  = nowMs;
    s_cycleEnergyJ    = 0;
    s_lastThermalKwh  = idu->energyGeneratedKwh;
    s_lastSampleMs    = nowMs;
}

void finaliseHeating(const LiveDeviceState *idu, uint32_t nowMs) {
    uint32_t durMs = nowMs - s_cycleStartedMs;
    if (durMs / 1000 < MIN_HEAT_DURATION_S) {
        s_state = State::Idle;
        return;
    }
    float dT = idu->tankTemp - s_cycleStartTankC;
    if (dT < MIN_DELTA_T_HEAT || s_cycleEnergyJ <= 0) {
        s_state = State::Idle;
        return;
    }
    // m = E / (Cp × ΔT) → kg ≈ litres
    float m = s_cycleEnergyJ / (4186.0f * dT);
    if (m < 30.0f || m > 800.0f) {
        // Implausible — partial cycle or bad telemetry.
        EVT_I("dhw-model · rejecting cycle, est=%.0f L out of range", m);
        s_state = State::Idle;
        return;
    }

    // EMA into the rolling estimate.
    if (std::isnan(s_volumeL)) s_volumeL = m;
    else                       s_volumeL = (1.0f - EMA_ALPHA) * s_volumeL + EMA_ALPHA * m;
    s_cycleCount++;

    // Record latest-cycle details for the UI.
    s_lastCycleVolumeL     = m;
    s_lastCycleDurationMin = durMs / 60000.0f;
    s_lastCycleDeltaT      = dT;
    EVT_I("dhw-model · cycle %u: %.0f L (%.1f kWh, ΔT %.1f °C, %.0f min) → EMA %.0f L",
          (unsigned)s_cycleCount, m, s_cycleEnergyJ / 3.6e6f, dT,
          s_lastCycleDurationMin, s_volumeL);
    persist();
    s_state = State::Idle;
}

void startCooling(const LiveDeviceState *idu, uint32_t nowMs) {
    s_state = State::Cooling;
    s_coolStartTankC = idu->tankTemp;
    s_coolStartedMs  = nowMs;
}

void finaliseCooling(const LiveDeviceState *idu, uint32_t nowMs) {
    uint32_t durSec = (nowMs - s_coolStartedMs) / 1000;
    float dT = s_coolStartTankC - idu->tankTemp;
    if (durSec < COOL_MIN_DURATION_S || dT < COOL_MIN_DELTA_T) {
        s_state = State::Idle;
        return;
    }
    // T(t) - T_amb = (T_0 - T_amb) × exp(-t/τ)  →  τ = t / ln((T_0-T_amb)/(T-T_amb))
    float t0 = s_coolStartTankC - ASSUMED_AMBIENT_C;
    float t1 = idu->tankTemp    - ASSUMED_AMBIENT_C;
    if (t0 <= 0 || t1 <= 0 || t1 >= t0) {
        s_state = State::Idle;
        return;
    }
    float tau = (float)durSec / log(t0 / t1);   // seconds
    // UA = m × Cp / τ  (W/K).  m taken from volume estimate; if unknown,
    // assume 250 L average UK cylinder so we can still log a useful number.
    float m = std::isnan(s_volumeL) ? 250.0f : s_volumeL;
    float ua = (m * 4186.0f) / tau;
    if (ua < 0.5f || ua > 20.0f) {
        s_state = State::Idle;
        return;
    }
    if (std::isnan(s_standingLossUA)) s_standingLossUA = ua;
    else                              s_standingLossUA = (1.0f - EMA_ALPHA) * s_standingLossUA + EMA_ALPHA * ua;
    s_coolEventCount++;
    EVT_I("dhw-model · cool-event %u: τ=%.1f h, UA=%.2f W/K → EMA %.2f W/K",
          (unsigned)s_coolEventCount, tau / 3600.0f, ua, s_standingLossUA);
    persist();
    s_state = State::Idle;
}

}  // namespace

// ─── Public API ─────────────────────────────────────────────────────

void setup() {
    s_state = State::Idle;
}

void tick(uint32_t nowMs) {
    if (nowMs - s_lastTickMs < 5000) return;     // every 5 s
    s_lastTickMs = nowMs;

    const LiveDeviceState *idu = findIndoor();
    if (!idu || std::isnan(idu->tankTemp)) return;

    // What's going on now?
    bool dhwActive = (idu->valve3WaySet && idu->valve3Way == 1) &&
                     (idu->compOnSet  && idu->compOn);
    bool compIdle  = (idu->compOnSet  && !idu->compOn);

    // ── Heating-cycle accumulation ──
    if (s_state == State::Heating) {
        // Integrate thermal_W into energy (J).
        if (!std::isnan(idu->thermalW) &&
            idu->thermalW > MIN_THERMAL_W && idu->thermalW < MAX_THERMAL_W) {
            uint32_t dMs = nowMs - s_lastSampleMs;
            if (dMs > 0 && dMs < 30000) {
                s_cycleEnergyJ += idu->thermalW * (dMs / 1000.0f);
            }
        }
        s_lastSampleMs   = nowMs;
        s_cycleLastTankC = idu->tankTemp;

        // End conditions: DHW done OR ran too long OR tank crossed full target.
        bool done = !dhwActive;
        bool tooLong = (nowMs - s_cycleStartedMs) / 1000 > MAX_HEAT_DURATION_S;
        if (done || tooLong) {
            finaliseHeating(idu, nowMs);
        }
        return;
    }

    // ── Cool-down accumulation ──
    if (s_state == State::Cooling) {
        if (!compIdle) {
            // Compressor came back on — end the cool-down window.
            finaliseCooling(idu, nowMs);
        } else if ((nowMs - s_coolStartedMs) / 1000 > 12 * 3600) {
            // 12 h is more than enough — finalise & restart in case the
            // user genuinely never uses hot water (cabin / holiday let).
            finaliseCooling(idu, nowMs);
        }
        return;
    }

    // ── Idle — decide whether to enter a tracking state ──
    if (s_state == State::Idle) {
        if (dhwActive && idu->tankTemp > 20.0f && idu->tankTemp < 75.0f) {
            startHeating(idu, nowMs);
        } else if (compIdle) {
            // Only start tracking cool-down if the tank is warm enough
            // that subsequent fall is informative.
            if (idu->tankTemp > 40.0f) {
                startCooling(idu, nowMs);
            }
        }
    }
}

void loadFromNvs() {
    Preferences p;
    if (!p.begin(NVS_NS, true)) return;
    s_volumeL        = p.getFloat(NVS_VOL, NAN);
    s_standingLossUA = p.getFloat(NVS_UA,  NAN);
    s_cycleCount     = p.getUInt (NVS_NCY, 0);
    s_coolEventCount = p.getUInt (NVS_NCO, 0);
    p.end();
    if (!std::isnan(s_volumeL)) {
        Serial.printf("[dhw-model] loaded volume=%.0f L (n=%u), UA=%.2f W/K (n=%u)\n",
                      s_volumeL, (unsigned)s_cycleCount,
                      s_standingLossUA, (unsigned)s_coolEventCount);
    }
}

Status status() {
    Status st{};
    st.state              = s_state;
    st.volumeL            = s_volumeL;
    st.standingLossWperK  = s_standingLossUA;
    st.cycleCount         = s_cycleCount;
    st.coolEventCount     = s_coolEventCount;
    st.cycleStartTankC    = s_cycleStartTankC;
    st.cycleLastTankC     = s_cycleLastTankC;
    st.cycleStartedMs     = s_cycleStartedMs;
    st.cycleEnergyWh      = s_cycleEnergyJ / 3600.0f;
    st.lastCycleVolumeL   = s_lastCycleVolumeL;
    st.lastCycleDurationMin = s_lastCycleDurationMin;
    st.lastCycleDeltaT    = s_lastCycleDeltaT;
    return st;
}

float bestVolumeL() {
    // User override always wins.
    if (hvacConfig.dhwTankVolumeL > 0) return (float)hvacConfig.dhwTankVolumeL;
    // Learned value only after 3+ cycles for confidence.
    if (!std::isnan(s_volumeL) && s_cycleCount >= 3) return s_volumeL;
    return NAN;
}

uint16_t bestReheatMin(float fullTargetC, float midTargetC) {
    return reheatMinForVolume(bestVolumeL(), fullTargetC, midTargetC);
}

}  // namespace dhw_model
