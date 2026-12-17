#include "src/heat/virtual_setpoint.h"

#include "src/ble/ble_sensor.h"
#include "src/bus/bus.h"
#include "src/core/persistence.h"
#include "src/ha/live_state.h"
#include "src/ha/mqtt_client.h"
#include "src/hw/event_log.h"
#include "src/model/heat_pump.h"
#include "src/nasa/protocol.h"
#include "src/util/json_scan.h"

#include <cmath>
#include <string>

namespace virtual_setpoint {

namespace {

constexpr uint32_t TICK_MS    = 60UL * 1000;        // decide once a minute
constexpr uint32_t UPDATE_MS  = 5UL * 60 * 1000;    // move the offset at most this often
constexpr uint32_t SETTLE_MS  = 10UL * 60 * 1000;   // compressor off this long before sampling
constexpr uint32_t STALE_MS   = 15UL * 60 * 1000;   // reference older than this is ignored
constexpr uint32_t ECHO_MS    = 90UL * 1000;        // our write should be echoed back by then
constexpr float    REF_MIN    = 0.0f;               // plausible room readings
constexpr float    REF_MAX    = 40.0f;
constexpr float    COMP_IDLE_HZ = 1.0f;
constexpr uint32_t IDLE_CHECK_MS = 5000;
constexpr uint32_t START_TICK_MS = 5000;        // while waiting to start
constexpr uint8_t  MAX_LOST_RETRIES   = 3;    // resends before believing the unit
constexpr uint8_t  MAX_RESTORE_WRITES = 10;   // turn-off writes before giving up
constexpr float    ONE_STEP  = QUANTUM - 0.01f;

HvacConfig *cfgPtr = nullptr;
HaBridge   *haPtr  = nullptr;

State    state         = State::Disabled;
float    offset        = 0.0f;
float    lastWritten   = NAN;
uint32_t lastWriteMs   = 0;
float    preWrite      = NAN;    // what the unit held when we last wrote
uint8_t  lostRetries   = 0;
uint32_t startedAtMs   = 0;
float    restoreTo     = NAN;    // turning off: put the unit back to this
float    restoreFrom   = NAN;    // ...from this inflated target
float    restoreAlso   = NAN;    // ...or this, if that write hadn't landed yet
uint32_t lastRestoreMs = 0;
uint8_t  restoreWrites = 0;
uint32_t lastIdleCheckMs = 0;
uint32_t lastTickMs    = 0;
uint32_t lastUpdateMs  = 0;
bool     updatedOnce   = false;
bool     wasEnabled    = false;
bool     firstEnabled  = true;   // the first enabled tick since boot
uint32_t idleSinceMs   = 0;      // 0 = running or unknown
float    lastController = NAN;

float       extC      = NAN;
uint32_t    extAtMs   = 0;
const char *extFrom   = "";

struct Reference { float c; uint32_t ageMs; const char *from; };

Reference pickReference() {
    Reference none{NAN, 0, ""};
    uint8_t src = cfgPtr ? cfgPtr->vsSource : 0;
    Reference ble = none, ext = none;
    if (src != 2) {
        auto b = bleFreshest();
        if (b.found && !std::isnan(b.temperatureC) && b.ageMs <= STALE_MS)
            ble = {b.temperatureC, b.ageMs, "ble"};
    }
    if (src != 1 && !std::isnan(extC)) {
        uint32_t age = millis() - extAtMs;
        if (age <= STALE_MS) ext = {extC, age, extFrom};
    }
    if (std::isnan(ble.c)) return ext;
    if (std::isnan(ext.c)) return ble;
    return ble.ageMs <= ext.ageMs ? ble : ext;
}

// The unit's own heating-target limits (FSV), when it has broadcast them.
// Writing past them gets clamped by the unit, which would then look like
// someone turning the wired remote.
float clampToUnit(const heat_pump::IndoorUnit &indoor, float v) {
    const LiveDeviceState *s = liveStateGet(indoor.address());
    if (!s) return v;
    if (s->fsvHeatTargetMaxSet && !std::isnan(s->fsvHeatTargetMax) && v > s->fsvHeatTargetMax)
        v = std::floor(s->fsvHeatTargetMax / QUANTUM) * QUANTUM;
    if (s->fsvHeatTargetMinSet && !std::isnan(s->fsvHeatTargetMin) && v < s->fsvHeatTargetMin)
        v = std::ceil(s->fsvHeatTargetMin / QUANTUM) * QUANTUM;
    return v;
}

bool writeUnit(float v) {
    if (!getWritesEnabled()) return false;
    auto indoor = heat_pump::current().primaryIndoor();
    if (!indoor.exists()) return false;
    v = clampToUnit(indoor, v);
    esphome::samsung_ac::ProtocolRequest req;
    req.target_temp = v;
    if (!indoor.publish(req)) return false;
    auto before = indoor.targetTemp();
    preWrite = before ? *before : NAN;
    lastWritten = v;
    lastWriteMs = millis();
    return true;
}

void saveDesired(float c) {
    if (!cfgPtr) return;
    cfgPtr->vsDesiredC = c;
    saveHvacConfig(*cfgPtr);
}

void publishHa(const heat_pump::IndoorUnit &indoor, const Reference &ref) {
    if (!haPtr || !indoor.exists()) return;
    std::string a = indoor.address();
    haPtr->publishFieldF(a, "vs_offset", offset, 1);
    if (!std::isnan(ref.c)) haPtr->publishFieldF(a, "vs_reference", ref.c, 1);
    // The climate entity's target and current temperature. HaBridge maps
    // the unit's own echoes through shownTarget()/shownRoom() too.
    if (cfgPtr && !std::isnan(cfgPtr->vsDesiredC))
        haPtr->publishFieldF(a, "target_temp", cfgPtr->vsDesiredC, 1);
    if (!std::isnan(ref.c)) haPtr->publishFieldF(a, "room_temp", ref.c, 1);
}

// Does the unit still hold a target HeatSync put there? Anything else
// means someone changed it after the feature was turned off.
bool holdsOurTarget(float live) {
    if (std::isnan(restoreFrom) && std::isnan(restoreAlso)) return true;
    return (!std::isnan(restoreFrom) && std::fabs(live - restoreFrom) < ONE_STEP) ||
           (!std::isnan(restoreAlso) && std::fabs(live - restoreAlso) < ONE_STEP);
}

// Start from what the unit holds now. After a boot, or a re-enable while
// the turn-off write is still outstanding, it already holds desired +
// offset, so the offset is recovered. Otherwise its target is what's wanted.
void begin(float live, uint32_t now) {
    bool resume = !std::isnan(cfgPtr->vsDesiredC) &&
                  (firstEnabled || (!std::isnan(restoreTo) && holdsOurTarget(live)));
    if (resume) {
        offset = clampf(live - cfgPtr->vsDesiredC, -cfgPtr->vsMaxOffsetC, cfgPtr->vsMaxOffsetC);
    } else {
        offset = 0.0f;
        saveDesired(desiredFromUnit(live, 0.0f));
    }
    restoreTo = restoreFrom = restoreAlso = NAN;
    lastWritten = live;
    lastWriteMs = now - ECHO_MS;
    preWrite = NAN;
    lostRetries = 0;
    updatedOnce = false;
    wasEnabled = true;
    firstEnabled = false;
    startedAtMs = now;
    EVT_I("virtual setpoint on · want %.1f °C, offset %+.1f", cfgPtr->vsDesiredC, offset);
}

// Turned off: keep trying until the unit reports the plain target, so a
// write that couldn't go out or got lost doesn't strand it on the inflated
// one. Stops if someone else changes the target in the meantime.
void serviceRestore(uint32_t now) {
    if (std::isnan(restoreTo)) return;
    if (lastRestoreMs != 0 && now - lastRestoreMs < TICK_MS) return;
    lastRestoreMs = now ? now : 1;
    if (!getWritesEnabled()) return;
    auto indoor = heat_pump::current().primaryIndoor();
    if (!indoor.exists()) return;
    auto live = indoor.targetTemp();
    if (!live) return;

    float want = clampToUnit(indoor, restoreTo);
    bool done = std::fabs(*live - want) < ONE_STEP;
    bool changed = !holdsOurTarget(*live);
    if (done || changed || restoreWrites >= MAX_RESTORE_WRITES) {
        if (done) EVT_I("virtual setpoint off · unit back to %.1f °C", want);
        else if (!changed) EVT_W("virtual setpoint off · unit didn't take %.1f °C", want);
        restoreTo = restoreFrom = restoreAlso = NAN;
        return;
    }
    if (writeUnit(want)) restoreWrites++;
}

bool setExternalReference(float c, const char *from) {
    if (std::isnan(c) || c < REF_MIN || c > REF_MAX) return false;
    extC    = c;
    extAtMs = millis();
    extFrom = from;
    return true;
}

bool parseReading(const String &raw, float &out) {
    String p = raw;
    p.trim();
    if (!p.length()) return false;
    if (p[0] != '{') return parseNumber(p.c_str(), out);
    float v = json_scan::floatField(p, "temperature");
    if (std::isnan(v)) return false;
    out = v;
    return true;
}

void onMqtt(const String &topic, const String &payload) {
    if (!acceptReading(payload, "mqtt"))
        Serial.printf("[vs] ignoring '%s' on %s\n", payload.c_str(), topic.c_str());
}

}   // namespace

void setup(HvacConfig &cfg, HaBridge &ha) {
    cfgPtr = &cfg;
    haPtr  = &ha;
    subscribe();
}

void subscribe() {
    if (!cfgPtr) return;
    static const char *const OWNER = "virtual_setpoint";
    static String lastOwn, lastUser;
    String own  = String(cfgPtr->mqttTopicPrefix) + "/virtual_setpoint/reference";
    String user = String(cfgPtr->vsMqttTopic);
    if (lastOwn.length() && lastOwn != own && lastOwn != user) mqtt::unsubscribe(lastOwn, OWNER);
    if (lastUser.length() && lastUser != user && lastUser != own) mqtt::unsubscribe(lastUser, OWNER);
    mqtt::subscribe(own, onMqtt, OWNER);
    if (user.length()) mqtt::subscribe(user, onMqtt, OWNER);
    lastOwn  = own;
    lastUser = user;
}

bool enabled() { return cfgPtr && cfgPtr->vsEnabled; }

float desiredC() {
    return enabled() ? cfgPtr->vsDesiredC : NAN;
}

bool setDesired(float c) {
    if (!enabled() || std::isnan(c) || c < UNIT_MIN || c > UNIT_MAX) return false;
    c = std::round(c / QUANTUM) * QUANTUM;
    if (!wasEnabled) {
        // A schedule or HA write can land before the first tick. Run the
        // same start-up the tick would, or refuse: saving now would lose
        // the old desired temperature the boot offset is recovered from.
        auto indoor = heat_pump::current().primaryIndoor();
        if (!getWritesEnabled() || !indoor.exists()) return false;
        auto live = indoor.targetTemp();
        if (!live) return false;
        begin(*live, millis());
    }
    if (!writeUnit(unitTarget(c, offset))) return false;
    saveDesired(c);      // only once it's gone out, so a refusal changes nothing
    lostRetries = 0;
    EVT_I("virtual setpoint · want %.1f °C, unit %.1f °C (offset %+.1f)", c, lastWritten, offset);
    return true;
}

float shownTarget(float unit) {
    float d = desiredC();
    return std::isnan(d) ? unit : d;
}

float shownRoom(float controllerRoom) {
    if (!enabled()) return controllerRoom;
    Reference r = pickReference();
    return std::isnan(r.c) ? controllerRoom : r.c;
}

float referenceC() {
    return enabled() ? pickReference().c : NAN;
}

bool acceptReading(const String &raw, const char *from) {
    float v;
    return parseReading(raw, v) && setExternalReference(v, from);
}

void tick() {
    if (!cfgPtr) return;
    uint32_t now = millis();
    auto indoor = heat_pump::current().primaryIndoor();

    // Followed even while off or waiting, so the settle guard never trusts
    // a timer from before a run it didn't see.
    if (lastIdleCheckMs == 0 || now - lastIdleCheckMs >= IDLE_CHECK_MS) {
        lastIdleCheckMs = now ? now : 1;
        auto freq = heat_pump::current().primaryOutdoor().compFreq();
        idleSinceMs = idleSince(idleSinceMs, freq && *freq < COMP_IDLE_HZ, now);
    }

    if (!cfgPtr->vsEnabled) {
        // Just turned off: the unit shouldn't be left on an inflated target.
        if (wasEnabled && !std::isnan(cfgPtr->vsDesiredC)) {
            restoreTo     = unitTarget(cfgPtr->vsDesiredC, 0);
            restoreFrom   = lastWritten;
            restoreAlso   = preWrite;
            lastRestoreMs = 0;
            restoreWrites = 0;
        }
        serviceRestore(now);
        wasEnabled = false;
        firstEnabled = false;   // a later enable is "turned on", not "booted on"
        offset = 0.0f;
        state = State::Disabled;
        return;
    }

    // Once a minute; every 5 s while waiting to start, so it starts promptly.
    uint32_t gap = wasEnabled ? TICK_MS : START_TICK_MS;
    if (lastTickMs != 0 && now - lastTickMs < gap) return;
    lastTickMs = now;

    if (!getWritesEnabled()) { state = State::WritesOff; return; }
    if (!indoor.exists())    { state = State::NoIndoor;  return; }
    auto live = indoor.targetTemp();
    if (!live) { state = State::NoTarget; return; }

    if (!wasEnabled) {
        begin(*live, now);
    } else if (changedElsewhere(*live, lastWritten, now - lastWriteMs, ECHO_MS)) {
        if (writeWasLost(*live, lastWritten, preWrite) && lostRetries < MAX_LOST_RETRIES) {
            // Still on the old value: the write went missing. The check
            // below resends it. If it keeps not landing, believe the unit.
            lostRetries++;
        } else {
            // Someone turned the wired remote (or wrote around HeatSync).
            saveDesired(desiredFromUnit(*live, offset));
            lastWritten = *live;
            preWrite = NAN;
            lostRetries = 0;
            EVT_I("virtual setpoint · unit set to %.1f °C elsewhere, now want %.1f °C", *live, cfgPtr->vsDesiredC);
        }
    } else if (std::fabs(*live - lastWritten) < ONE_STEP) {
        // Landed: a later return to the old value is a person, not a lost write.
        lostRetries = 0;
        preWrite = NAN;
    }

    bool settled = idleSinceMs != 0 && now - idleSinceMs >= SETTLE_MS;

    auto ctrl = indoor.roomTemp();
    lastController = ctrl ? *ctrl : NAN;
    Reference ref = pickReference();

    if (!updatedOnce || now - lastUpdateMs >= UPDATE_MS) {
        float maxOff = cfgPtr->vsMaxOffsetC;
        switch (offsetStep(!std::isnan(ref.c), settled, (bool)ctrl, now - startedAtMs, STALE_MS)) {
            case OffsetStep::Ease:
                offset = nextOffset(offset, 0.0f, maxOff);
                state = State::NoReference;
                break;
            case OffsetStep::Sample:
                offset = nextOffset(offset, *ctrl - ref.c, maxOff);
                state = State::Active;
                break;
            case OffsetStep::Hold:
                state = State::Holding;
                break;
            case OffsetStep::AwaitReference:
                state = State::AwaitingReference;
                break;
        }
        lastUpdateMs = now;
        updatedOnce = true;
    }

    float want = clampToUnit(indoor, unitTarget(cfgPtr->vsDesiredC, offset));
    if (std::isnan(lastWritten) || std::fabs(want - lastWritten) >= ONE_STEP ||
        (std::fabs(*live - want) >= ONE_STEP && now - lastWriteMs >= ECHO_MS)) {
        if (writeUnit(want)) {
            EVT_I("virtual setpoint · unit %.1f °C (want %.1f, offset %+.1f)", want, cfgPtr->vsDesiredC, offset);
        }
    }
    publishHa(indoor, ref);
}

Status status() {
    Status s{};
    s.state         = state;
    s.desiredC      = desiredC();
    s.offsetC       = enabled() ? offset : 0.0f;
    s.unitTargetC   = lastWritten;
    Reference r     = cfgPtr ? pickReference() : Reference{NAN, 0, ""};
    s.referenceC    = r.c;
    s.referenceAgeS = std::isnan(r.c) ? 0 : r.ageMs / 1000;
    s.referenceFrom = r.from;
    s.controllerC   = lastController;
    s.idleS         = idleSinceMs ? (int32_t)((millis() - idleSinceMs) / 1000) : -1;
    return s;
}

const char *stateText(State s) {
    switch (s) {
        case State::Disabled:    return "off";
        case State::WritesOff:   return "bus writes off";
        case State::NoIndoor:    return "no indoor unit seen";
        case State::NoTarget:    return "waiting for the unit's target";
        case State::NoReference: return "no fresh reference: easing to no offset";
        case State::AwaitingReference: return "waiting for a first reference reading: offset held";
        case State::Holding:     return "compressor running: offset held";
        case State::Active:      return "offset sampled";
    }
    return "?";
}

}   // namespace virtual_setpoint
