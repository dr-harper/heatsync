#include "src/ble/room_temp_injector.h"
#include "src/ble/ble_sensor.h"
#include "src/bus/bus.h"
#include "src/nasa/protocol.h"
#include "src/nasa/protocol_nasa.h"
#include <cmath>

using esphome::samsung_ac::ProtocolRequest;
using esphome::samsung_ac::Protocol;
using esphome::samsung_ac::AddressType;
using esphome::samsung_ac::get_protocol;
using esphome::samsung_ac::get_address_type;

namespace {

constexpr uint32_t INJECT_INTERVAL_MS = 30000;     // every 30 s
constexpr uint32_t STALE_MS           = 5 * 60000; // > 5 min stale → back off
constexpr float    MIN_TEMP_C         = 5.0f;
constexpr float    MAX_TEMP_C         = 35.0f;

HvacConfig *cfgPtr  = nullptr;
HaBridge   *brPtr   = nullptr;
InjectStatus status = {InjectState::Disabled, NAN, 0, 0, "", ""};
uint32_t lastTickMs = 0;

// Pick the first indoor unit we've seen on the bus.
std::string resolveTarget() {
    if (!brPtr) return "";
    for (const auto &a : brPtr->addresses()) {
        if (get_address_type(a) == AddressType::Indoor && a.size() != 2) {
            return a;
        }
    }
    return "";
}

bool wiredRemotePresent() {
    if (!brPtr) return false;
    for (const auto &a : brPtr->addresses()) {
        // NASA address "kk.cc.aa" — class 0x50 = wired remote.
        if (a.rfind("50.", 0) == 0) return true;
    }
    return false;
}

} // namespace

void setupRoomTempInjector(HaBridge &haBridge, HvacConfig &cfg) {
    brPtr = &haBridge;
    cfgPtr = &cfg;
    status = {InjectState::Disabled, NAN, 0, 0, "", ""};
}

void loopRoomTempInjector() {
    if (!cfgPtr || !brPtr) return;

    uint32_t now = millis();
    if (now - lastTickMs < INJECT_INTERVAL_MS) return;
    lastTickMs = now;

    if (!cfgPtr->roomTempInject) {
        status.state = InjectState::Disabled;
        return;
    }

    auto fresh = bleFreshest();
    if (!fresh.found) {
        status.state = InjectState::NoSensor;
        return;
    }
    if (fresh.ageMs > STALE_MS) {
        status.state = InjectState::Stale;
        return;
    }

    if (wiredRemotePresent()) {
        status.state = InjectState::RemoteConflict;
        return;
    }

    if (!getWritesEnabled()) {
        status.state = InjectState::WaitingForBus;
        return;
    }

    std::string target = resolveTarget();
    if (target.empty()) {
        status.state = InjectState::WaitingForBus;
        return;
    }

    // Clamp before transmitting — never inject a wild value.
    float t = fresh.temperatureC;
    if (t < MIN_TEMP_C) t = MIN_TEMP_C;
    if (t > MAX_TEMP_C) t = MAX_TEMP_C;

    ProtocolRequest req;
    req.room_temp = t;
    Protocol *p = get_protocol(target);
    if (!p) {
        status.state = InjectState::InjectFailed;
        return;
    }

    // publish_request() only QUEUES the frame; bus.cpp drains the queue
    // ~200 ms later in loopBus(). If writesEnabled flips off in that
    // window (or any other queue-drop path fires), the packet never
    // reaches the wire. Snapshot getTxCount() before and verify after
    // the drain interval — until we see the TX counter move we can't
    // honestly claim state=Active. Loop is ~2 ms per iteration so the
    // 250 ms wait is ~125 main-loop iterations; bus drain runs every
    // 200 ms so the count update lands inside this window.
    uint32_t txBefore = getTxCount();
    p->publish_request(brPtr, target, req);
    uint32_t waitStart = millis();
    while (millis() - waitStart < 250 && getTxCount() == txBefore) {
        delay(5);
    }
    bool actuallyTransmitted = (getTxCount() > txBefore);

    status.state         = actuallyTransmitted
                             ? InjectState::Active
                             : InjectState::InjectFailed;
    status.lastInjectedC = t;
    status.lastInjectMs  = now;
    if (actuallyTransmitted) status.injectCount++;
    status.targetAddress = target;
    status.sourceMac     = fresh.mac;

    // NOTE: state=Active means "bytes left HeatSync's wire". On the
    // tested firmware variant (model code 115, FW 0.9.x) the IDU
    // silently absorbs these writes — empirically verified via
    // /api/bus/probe — so a green "Active" indicator does NOT mean
    // the heat pump is acting on our value. ADR-007's MITM splice
    // path is the route to actually-applied injection. The
    // distinction "transmitted vs applied" warrants a follow-up
    // state once we can sniff the IDU's echo on F1/F2 (we'd
    // correlate our write against the next IDU broadcast of 0x4203
    // and check whether the value matches).
    Serial.printf("[inject] %.1f°C → %s (src %s, %ums ago) — tx=%s\n",
                  t, target.c_str(), fresh.mac.c_str(),
                  (unsigned)fresh.ageMs,
                  actuallyTransmitted ? "confirmed" : "FAILED (queue-drop)");
}

const InjectStatus &getInjectStatus() { return status; }
