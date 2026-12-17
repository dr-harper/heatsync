#include "src/analysis/heat_loss.h"
#include "src/ha/live_state.h"
#include "src/ha/ha_bridge.h"
#include "src/hw/event_log.h"
#include "src/nasa/protocol_nasa.h"
#include <Preferences.h>
#include <math.h>
#include <time.h>

extern HaBridge haBridge;        // defined in samsung_controller.ino

namespace {

constexpr const char *NVS_NS  = "heatsync";
constexpr const char *NVS_BIN = "hlBins";       // ΔT histogram blob
constexpr const char *NVS_EV  = "hlEvents";     // cool-down event ring blob
constexpr const char *NVS_HD  = "hlHead";       // events ring head
constexpr const char *NVS_FE  = "hlFirstEp";    // first-sample epoch
constexpr const char *NVS_TOT = "hlTotal";      // total samples count

// Gating thresholds — see explainer in heat_loss.h. These err on the strict
// side: we'd rather have fewer samples and clean signal than many noisy.
constexpr float MIN_THERMAL_W       =  300.0f;  // ignore standby + tiny modulation
constexpr float MAX_THERMAL_W       = 30000.0f; // sanity cap
constexpr float MIN_INDOOR_C        =   12.0f;  // implausible indoor reading
constexpr float MAX_INDOOR_C        =   30.0f;
constexpr float MAX_INDOOR_DRIFT_K  =    0.3f;  // K of drift in last 15 min (steady gate)
constexpr float MAX_OUTDOOR_DRIFT_K =    2.0f;  // K of drift in last 15 min
constexpr float MIN_DELTA_T         =    3.0f;  // K — below this, signal/noise is bad
constexpr uint32_t POST_DHW_BIAS_S  =  10*60;   // ignore 10 min after a DHW cycle
constexpr uint32_t POST_DEFROST_S   =   5*60;   // ignore 5 min after defrost
constexpr uint32_t MIN_COOLDOWN_S   =  2*3600;  // need 2+ hours of idle for an event
constexpr uint32_t COOLDOWN_SAMPLE_INTERVAL_S = 5*60; // record indoor every 5 min mid-event

// Rolling 15-min window of indoor + outdoor (for drift gates).
constexpr int ROLL_LEN = 15;            // 15 × 60 s = 15 min
struct RollingSample {
    uint32_t tMs;
    float    indoorC;
    float    outdoorC;
};
RollingSample roll[ROLL_LEN];
int rollHead = 0;
int rollCount = 0;

// Cool-down state machine.
enum class CDState { Idle, Cooling, Heating };
CDState cdState = CDState::Idle;
uint32_t cdLastTransitionMs = 0;
uint32_t cdEventStartEpoch = 0;
float    cdEventStartIndoor = NAN;
float    cdEventOutdoorSum = 0;
int      cdEventOutdoorN   = 0;
float    cdEventLastIndoor = NAN;
uint16_t cdEventSamples = 0;
// Up to 32 (t, T) pairs per cool-down for the in-event exp fit. 32 × 5 min =
// 2.6 h coverage which is enough — beyond that the curve flattens against
// outdoor anyway. Older pairs overwritten via head index.
constexpr int CD_PAIRS = 32;
struct CdPair { uint32_t tSec; float indoorC; };
CdPair cdPairs[CD_PAIRS];
int cdPairCount = 0;
uint32_t cdLastSamplePushMs = 0;

// Filters to suppress sampling during DHW/defrost recovery.
uint32_t lastDhwExitMs = 0;
uint32_t lastDefrostExitMs = 0;

// Bookkeeping.
HeatLossBin    bins[HEAT_LOSS_BINS] = {};
CoolDownEvent  events[HEAT_LOSS_EVENTS] = {};
uint8_t        eventsHead = 0;
uint32_t       totalSamples = 0;
uint32_t       firstSampleEpoch = 0;

// Energy-counter differentiation. The indoor unit broadcasts a lifetime
// thermal-kWh counter (0x4427); differentiating it across ticks gives us
// instantaneous thermal output in watts. We need the previous value +
// timestamp to subtract.
float    lastThermalKwh = NAN;
uint32_t lastThermalMs  = 0;

uint32_t lastTickMs       = 0;
uint32_t lastPersistMs    = 0;
uint32_t lastValveState   = 99;
uint32_t lastDefrostState = 99;

// Indoor + outdoor extraction. Searches discovered addresses for first
// indoor (size != 2 — Samsung's two-byte "broadcast" address slots aren't
// real devices) and first outdoor. Returns nullptr if not yet seen.
const LiveDeviceState *findIndoor()  {
    for (const auto &a : haBridge.addresses()) {
        if (esphome::samsung_ac::get_address_type(a) ==
            esphome::samsung_ac::AddressType::Indoor && a.size() != 2) {
            return liveStateGet(a);
        }
    }
    return nullptr;
}
const LiveDeviceState *findOutdoor() {
    for (const auto &a : haBridge.addresses()) {
        if (esphome::samsung_ac::get_address_type(a) ==
            esphome::samsung_ac::AddressType::Outdoor && a.size() != 2) {
            return liveStateGet(a);
        }
    }
    return nullptr;
}

void pushRoll(float indoor, float outdoor) {
    roll[rollHead] = { millis(), indoor, outdoor };
    rollHead = (rollHead + 1) % ROLL_LEN;
    if (rollCount < ROLL_LEN) rollCount++;
}

// Returns max-minus-min over the last 15 entries (or fewer, if we haven't
// filled the buffer yet). NAN if too few samples.
float rollDrift(bool indoor) {
    if (rollCount < 3) return NAN;
    float mn = INFINITY, mx = -INFINITY;
    for (int i = 0; i < rollCount; i++) {
        float v = indoor ? roll[i].indoorC : roll[i].outdoorC;
        if (v < mn) mn = v;
        if (v > mx) mx = v;
    }
    return mx - mn;
}

void persistToNvs() {
    uint32_t _t0 = millis();
    Preferences p;
    if (!p.begin(NVS_NS, false)) return;
    p.putBytes(NVS_BIN, bins,   sizeof(bins));
    p.putBytes(NVS_EV,  events, sizeof(events));
    p.putUChar(NVS_HD,  eventsHead);
    p.putULong(NVS_FE,  firstSampleEpoch);
    p.putULong(NVS_TOT, totalSamples);
    p.end();
    uint32_t dur = millis() - _t0;
    if (dur >= 2000)     EVT_W("nvs · heat-loss save %lu ms (slow)", (unsigned long)dur);
    else if (dur >= 200) EVT_I("nvs · heat-loss save %lu ms",        (unsigned long)dur);
}

void loadFromNvs() {
    Preferences p;
    if (!p.begin(NVS_NS, true)) return;
    size_t binsBytes = p.getBytes(NVS_BIN, bins, sizeof(bins));
    if (binsBytes != sizeof(bins)) memset(bins, 0, sizeof(bins));
    size_t evBytes = p.getBytes(NVS_EV, events, sizeof(events));
    if (evBytes != sizeof(events)) memset(events, 0, sizeof(events));
    eventsHead       = p.getUChar(NVS_HD,  0);
    firstSampleEpoch = p.getULong(NVS_FE,  0);
    totalSamples     = p.getULong(NVS_TOT, 0);
    p.end();
}

// ── Math helpers ──────────────────────────────────────────────────────────

// Regression-through-origin (weighted): slope = Σ(x·y·w) / Σ(x²·w).
// Here y = avg_thermal_W in bin, x = bin midpoint ΔT, w = sample count.
// Returns NaN if not enough data.
float fitU() {
    double num = 0, den = 0;
    uint32_t totalN = 0;
    int populated = 0;
    for (int i = 0; i < HEAT_LOSS_BINS; i++) {
        if (bins[i].count == 0) continue;
        populated++;
        totalN += bins[i].count;
        float dT  = (float)i + 0.5f;     // bin midpoint
        float avgW = (float)(bins[i].sumThermalW / (double)bins[i].count);
        num += (double)dT * avgW * (double)bins[i].count;
        den += (double)dT * (double)dT * (double)bins[i].count;
    }
    if (populated < 3 || totalN < 30 || den < 1e-6) return NAN;
    return (float)(num / den);
}

// Exponential fit on a single cool-down event's (t, T_indoor) pairs.
// Model: T(t) = T_out + (T_start − T_out) · exp(−t/τ)
// Rearrange: ln(T(t) − T_out) = ln(T_start − T_out) − t/τ
// Linear regression on (t, ln(T − T_out)) gives slope = −1/τ.
//
// Returns τ in hours, or NaN if fit is poor / inputs unsafe.
float fitTauHours(const CdPair *pairs, int n, float avgOutdoor) {
    if (n < 6) return NAN;
    double sumT = 0, sumY = 0, sumTT = 0, sumTY = 0;
    int valid = 0;
    for (int i = 0; i < n; i++) {
        float drop = pairs[i].indoorC - avgOutdoor;
        if (drop < 0.5f) continue;         // already at outdoor — discard
        double t = (double)(pairs[i].tSec - pairs[0].tSec);
        double y = log(drop);
        sumT += t; sumY += y;
        sumTT += t * t; sumTY += t * y;
        valid++;
    }
    if (valid < 6) return NAN;
    double meanT = sumT / valid;
    double meanY = sumY / valid;
    double slope = (sumTY - valid * meanT * meanY) /
                   (sumTT - valid * meanT * meanT);
    if (slope >= 0) return NAN;             // wrong sign — building warming up
    double tauSec = -1.0 / slope;
    if (tauSec < 3600 || tauSec > 7 * 24 * 3600) return NAN; // implausible
    return (float)(tauSec / 3600.0);
}

// Median of fitted τs across recent events (more robust than mean).
float medianEventTau() {
    float vals[HEAT_LOSS_EVENTS];
    int n = 0;
    for (int i = 0; i < HEAT_LOSS_EVENTS; i++) {
        if (!isnan(events[i].fittedTauHours) && events[i].fittedTauHours > 0) {
            vals[n++] = events[i].fittedTauHours;
        }
    }
    if (n < 3) return NAN;
    // Tiny insertion sort — n ≤ 16 so it's free.
    for (int i = 1; i < n; i++) {
        float v = vals[i]; int j = i - 1;
        while (j >= 0 && vals[j] > v) { vals[j + 1] = vals[j]; j--; }
        vals[j + 1] = v;
    }
    return (n & 1) ? vals[n / 2] : 0.5f * (vals[n / 2 - 1] + vals[n / 2]);
}

void finalizeCoolDownEvent() {
    if (cdEventSamples < 6 || cdEventOutdoorN == 0) {
        // Not enough mid-event samples to fit. Discard.
        return;
    }
    float avgOutdoor = cdEventOutdoorSum / (float)cdEventOutdoorN;
    float tau = fitTauHours(cdPairs, cdPairCount, avgOutdoor);

    CoolDownEvent &slot = events[eventsHead];
    slot.startEpoch     = cdEventStartEpoch;
    slot.durationSec    = (uint16_t)(millis() / 1000 - cdEventStartEpoch);   // best effort
    slot.startIndoor    = cdEventStartIndoor;
    slot.endIndoor      = cdEventLastIndoor;
    slot.avgOutdoor     = avgOutdoor;
    slot.fittedTauHours = tau;
    slot.samples        = (uint8_t)cdPairCount;
    slot.flags          = isnan(tau) ? 0 : 0x01;
    eventsHead = (eventsHead + 1) % HEAT_LOSS_EVENTS;

    if (!isnan(tau)) {
        EVT_I("heat-loss · cool-down event: %.1f h decay (ΔT=%.1f → %.1f, "
              "outside %.1f °C, %d samples)",
              tau, cdEventStartIndoor - avgOutdoor, cdEventLastIndoor - avgOutdoor,
              avgOutdoor, cdPairCount);
    }
    cdPairCount = 0;
    cdEventSamples = 0;
    cdEventOutdoorSum = 0;
    cdEventOutdoorN = 0;
}

}   // namespace

// ─── Public API ───────────────────────────────────────────────────────────

void setupHeatLoss() {
    memset(bins, 0, sizeof(bins));
    memset(events, 0, sizeof(events));
    loadFromNvs();
    EVT_I("heat-loss · loaded %lu samples, head=%u",
          (unsigned long)totalSamples, (unsigned)eventsHead);
}

void heatLossReset() {
    memset(bins, 0, sizeof(bins));
    memset(events, 0, sizeof(events));
    eventsHead = 0;
    totalSamples = 0;
    firstSampleEpoch = 0;
    cdState = CDState::Idle;
    cdPairCount = 0;
    persistToNvs();
    EVT_I("heat-loss · reset (all bins + events wiped)");
}

void heatLossTick() {
    uint32_t nowMs = millis();
    if (nowMs - lastTickMs < HEAT_LOSS_TICK_S * 1000) return;

    const LiveDeviceState *idu = findIndoor();
    const LiveDeviceState *odu = findOutdoor();
    if (!idu || !odu) { lastTickMs = nowMs; return; }

    float indoorC  = idu->roomTemp;
    float outdoorC = odu->outdoorTemp;
    if (isnan(indoorC) || isnan(outdoorC)) { lastTickMs = nowMs; return; }
    if (indoorC < MIN_INDOOR_C || indoorC > MAX_INDOOR_C) { lastTickMs = nowMs; return; }

    pushRoll(indoorC, outdoorC);

    // Derive instantaneous thermal power from the lifetime kWh counter delta.
    // First call after boot has lastThermalKwh = NaN — just seed and skip.
    float thermalW = 0;
    if (!isnan(idu->energyGeneratedKwh)) {
        if (!isnan(lastThermalKwh) && lastThermalMs > 0) {
            float dKwh = idu->energyGeneratedKwh - lastThermalKwh;
            uint32_t dMs = nowMs - lastThermalMs;
            if (dMs > 0 && dKwh >= 0 && dKwh < 5.0f) {  // sanity: <5 kWh per tick
                thermalW = (dKwh * 3600.0f * 1000.0f) / ((float)dMs / 1000.0f);
            }
        }
        lastThermalKwh = idu->energyGeneratedKwh;
        lastThermalMs  = nowMs;
    }

    // Track DHW / defrost transitions so we can bias-out the recovery window.
    int valve = idu->valve3WaySet ? idu->valve3Way : -1;
    int defr  = idu->defrostSet   ? idu->defrostState : -1;
    if (lastValveState == 1 && valve == 0) lastDhwExitMs = nowMs;
    if (lastDefrostState != 0 && defr == 0) lastDefrostExitMs = nowMs;
    if (valve >= 0) lastValveState   = valve;
    if (defr  >= 0) lastDefrostState = defr;

    bool compOn  = idu->compOnSet ? idu->compOn : false;
    bool inDhw   = (valve == 1);
    bool inDefr  = (defr  != 0 && defr != -1);
    bool postDhw = (nowMs - lastDhwExitMs)     < POST_DHW_BIAS_S * 1000UL;
    bool postDefr= (nowMs - lastDefrostExitMs) < POST_DEFROST_S  * 1000UL;

    // ── Cool-down event state machine ─────────────────────────────────────
    // We consider the building "cooling" when the compressor is off (or
    // running into DHW only). Outdoor space heating fully paused = clean
    // exponential decay. Heat-up events handled symmetrically.
    bool isIdle = !compOn || inDhw;
    if (cdState == CDState::Idle && isIdle && cdLastTransitionMs == 0) {
        cdLastTransitionMs = nowMs;
    } else if (cdState == CDState::Idle && !isIdle) {
        cdLastTransitionMs = nowMs;
        cdState = CDState::Heating;
    } else if (cdState == CDState::Idle && isIdle) {
        // Been idle for long enough to count as a cool-down? Open an event.
        if (cdLastTransitionMs && (nowMs - cdLastTransitionMs) >= MIN_COOLDOWN_S * 1000UL
            && cdPairCount == 0) {
            cdState = CDState::Cooling;
            cdEventStartEpoch  = (uint32_t)time(nullptr);
            cdEventStartIndoor = indoorC;
            cdEventLastIndoor  = indoorC;
            cdEventOutdoorSum  = outdoorC;
            cdEventOutdoorN    = 1;
            cdEventSamples     = 1;
            cdPairCount        = 1;
            cdPairs[0] = { 0, indoorC };
            cdLastSamplePushMs = nowMs;
        }
    } else if (cdState == CDState::Cooling) {
        if (!isIdle) {
            finalizeCoolDownEvent();
            cdState = CDState::Heating;
            cdLastTransitionMs = nowMs;
        } else if (nowMs - cdLastSamplePushMs >= COOLDOWN_SAMPLE_INTERVAL_S * 1000UL) {
            cdLastSamplePushMs = nowMs;
            if (cdPairCount < CD_PAIRS) {
                cdPairs[cdPairCount++] = {
                    (uint32_t)(time(nullptr) - cdEventStartEpoch),
                    indoorC
                };
            }
            cdEventLastIndoor = indoorC;
            cdEventOutdoorSum += outdoorC;
            cdEventOutdoorN++;
            cdEventSamples++;
        }
    } else if (cdState == CDState::Heating && isIdle) {
        cdState = CDState::Idle;
        cdLastTransitionMs = nowMs;
    }

    // ── Steady-state heat-loss sample ────────────────────────────────────
    // Strict gating: only count this sample toward the U fit if everything
    // is "settled enough" for Q = U·ΔT to hold cleanly.
    float dT = indoorC - outdoorC;
    bool gateOk =
        compOn &&
        !inDhw && !inDefr && !postDhw && !postDefr &&
        valve == 0 &&
        thermalW >= MIN_THERMAL_W && thermalW < MAX_THERMAL_W &&
        dT >= MIN_DELTA_T && dT < (float)HEAT_LOSS_BINS &&
        rollCount >= ROLL_LEN &&
        !isnan(rollDrift(true))  && rollDrift(true)  < MAX_INDOOR_DRIFT_K &&
        !isnan(rollDrift(false)) && rollDrift(false) < MAX_OUTDOOR_DRIFT_K;

    if (gateOk) {
        int bin = (int)dT;
        if (bin >= 0 && bin < HEAT_LOSS_BINS) {
            bins[bin].sumThermalW += thermalW;
            bins[bin].sumSeconds  += HEAT_LOSS_TICK_S;
            bins[bin].count++;
            totalSamples++;
            if (firstSampleEpoch == 0) firstSampleEpoch = (uint32_t)time(nullptr);
        }
    }

    lastTickMs = nowMs;

    // Persist hourly so we don't wear NVS.
    if (nowMs - lastPersistMs >= 3600UL * 1000UL) {
        persistToNvs();
        lastPersistMs = nowMs;
    }
}

HeatLossSnapshot heatLossGetSnapshot() {
    HeatLossSnapshot s = {};
    s.U_WperK    = fitU();
    s.tau_hours  = medianEventTau();
    s.C_MJperK   = (!isnan(s.U_WperK) && !isnan(s.tau_hours))
                  ? (s.U_WperK * s.tau_hours * 3600.0f) / 1.0e6f
                  : NAN;
    s.firstSampleEpoch = firstSampleEpoch;
    s.totalSamples     = totalSamples;
    // Count populated bins for confidence_U — coverage matters more than
    // raw sample count (a single bin with 1000 samples ≠ a useful fit).
    int populated = 0, totalN = 0;
    for (int i = 0; i < HEAT_LOSS_BINS; i++) {
        if (bins[i].count > 0) populated++;
        totalN += bins[i].count;
    }
    s.confidence_U = 0;
    if (populated >= 3 && totalN >= 30) {
        float cov = (float)populated / 8.0f;     // 8 populated bins = ideal
        float vol = (float)totalN / 500.0f;      // 500 samples = ideal
        s.confidence_U = fminf(1.0f, 0.5f * cov + 0.5f * vol);
    }
    // confidence_tau scales with usable event count, saturating at 8.
    // Zeroed event slots (un-used ring positions) have startEpoch=0 — those
    // shouldn't count as "good" even though a zeroed float is technically
    // not NaN.
    int goodEvents = 0;
    for (int i = 0; i < HEAT_LOSS_EVENTS; i++) {
        if (events[i].startEpoch != 0 && !isnan(events[i].fittedTauHours)
            && events[i].fittedTauHours > 0) {
            goodEvents++;
        }
    }
    s.eventCount  = goodEvents;
    s.confidence_tau = fminf(1.0f, (float)goodEvents / 8.0f);
    s.ready = (populated > 0) || (goodEvents > 0);
    return s;
}

const HeatLossBin *heatLossGetBins(int *outCount) {
    if (outCount) *outCount = HEAT_LOSS_BINS;
    return bins;
}

const CoolDownEvent *heatLossGetEvents(int *outCount, int *outHead) {
    if (outCount) *outCount = HEAT_LOSS_EVENTS;
    if (outHead)  *outHead  = eventsHead;
    return events;
}
