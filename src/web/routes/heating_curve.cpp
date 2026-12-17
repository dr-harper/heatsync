#include "src/web/routes/heating_curve.h"
#include "src/web/web_helpers.h"
#include "src/bus/bus.h"
#include "src/ha/ha_bridge.h"
#include "src/ha/live_state.h"
#include "src/hw/event_log.h"
#include "src/nasa/protocol.h"

namespace routes::heating_curve {

// POST /api/control/heating-curve
// Writes the four active-curve bounds (FSV2011/2012 ambient, FSV2021/2022
// or FSV2031/2032 flow depending on FSV2041). Same partial-save semantics
// as /api/control/legionella — absent keys preserve the device's value.
//
// Args (all optional, server-side bounds-checked):
//   ambMax  -20..+5   °C — coldest outdoor (FSV2011, 0x4254)
//   ambMin  +10..+20  °C — warmest outdoor (FSV2012, 0x4255)
//   flowMax 17..75    °C — flow at the cold end
//   flowMin 17..75    °C — flow at the warm end
//   type    1|2            — selects WL1 (floor) or WL2 (rads) for flowMax/Min.
//                            Defaults to whatever the device reports today;
//                            an unknown curveType + missing `type` errors out.
//
// Same validation philosophy as the legionella write — bypasses Samsung's
// installer-menu PIN, so we clamp range tightly and audit-log the write.
static void handleHeatingCurve() {
    if (!requireAuth()) return;
    if (!getWritesEnabled()) {
        server.send(400, "application/json",
            "{\"ok\":false,\"error\":\"bus writes disabled — enable in Settings\"}");
        return;
    }
    HaBridge *haPtr = getHaBridge();
    if (!haPtr) {
        server.send(500, "application/json", "{\"ok\":false,\"error\":\"bridge unavailable\"}");
        return;
    }
    std::string target;
    for (const auto &a : haPtr->addresses()) {
        if (esphome::samsung_ac::get_address_type(a) ==
            esphome::samsung_ac::AddressType::Indoor && a.size() != 2) {
            target = a; break;
        }
    }
    if (target.empty()) {
        server.send(400, "application/json",
            "{\"ok\":false,\"error\":\"no indoor unit seen on bus yet\"}");
        return;
    }

    esphome::samsung_ac::ProtocolRequest req;
    String summary;

    if (server.hasArg("ambMax")) {
        float t = server.arg("ambMax").toFloat();
        if (t < -20.0f || t > 5.0f) {
            server.send(400, "application/json",
                "{\"ok\":false,\"error\":\"ambMax out of range [-20,+5] °C\"}");
            return;
        }
        req.heating_curve_amb_max = t;
        summary += String("ambMax=") + String(t, 1) + " ";
    }
    if (server.hasArg("ambMin")) {
        float t = server.arg("ambMin").toFloat();
        if (t < 10.0f || t > 20.0f) {
            server.send(400, "application/json",
                "{\"ok\":false,\"error\":\"ambMin out of range [+10,+20] °C\"}");
            return;
        }
        req.heating_curve_amb_min = t;
        summary += String("ambMin=") + String(t, 1) + " ";
    }

    // flowMax / flowMin route to WL1 or WL2 depending on `type`. If the
    // caller doesn't pass type explicitly, fall back to the curve type
    // we last saw on the bus. Editing the wrong curve is a silent foot-gun
    // (write succeeds, but the unit ignores it because it's running the
    // other curve), so we refuse rather than guess when type is unknown.
    bool hasFlow = server.hasArg("flowMax") || server.hasArg("flowMin");
    int useType = 0;   // 0 = unset, 1 = WL1, 2 = WL2
    if (server.hasArg("type")) {
        int t = server.arg("type").toInt();
        if (t != 1 && t != 2) {
            server.send(400, "application/json",
                "{\"ok\":false,\"error\":\"type must be 1 (WL1) or 2 (WL2)\"}");
            return;
        }
        useType = t;
    } else if (hasFlow) {
        const LiveDeviceState *s = liveStateGet(target);
        if (s && s->curveTypeSet && (s->curveType == 1 || s->curveType == 2)) {
            useType = s->curveType;
        } else {
            server.send(400, "application/json",
                "{\"ok\":false,\"error\":\"curve type unknown — pass type=1 or 2 explicitly\"}");
            return;
        }
    }
    auto validateFlow = [&](const char *key, float &out) -> bool {
        float v = server.arg(key).toFloat();
        if (v < 17.0f || v > 75.0f) {
            String err = String("{\"ok\":false,\"error\":\"") + key + " out of range [17,75] °C\"}";
            server.send(400, "application/json", err);
            return false;
        }
        out = v;
        return true;
    };
    if (server.hasArg("flowMax")) {
        float v;
        if (!validateFlow("flowMax", v)) return;
        if (useType == 1) req.heating_curve_wl1_flow_max = v;
        else              req.heating_curve_wl2_flow_max = v;
        summary += String("flowMax=") + String(v, 1) + " ";
    }
    if (server.hasArg("flowMin")) {
        float v;
        if (!validateFlow("flowMin", v)) return;
        if (useType == 1) req.heating_curve_wl1_flow_min = v;
        else              req.heating_curve_wl2_flow_min = v;
        summary += String("flowMin=") + String(v, 1) + " ";
    }

    // Cross-field sanity: flowMax must exceed flowMin, ambMax (cold) must
    // be below ambMin (warm). The Samsung firmware doesn't reliably reject
    // these on its own and you end up with a flat / inverted curve.
    if (req.heating_curve_amb_max && req.heating_curve_amb_min &&
        req.heating_curve_amb_max.value() >= req.heating_curve_amb_min.value()) {
        server.send(400, "application/json",
            "{\"ok\":false,\"error\":\"ambMax (cold-end outdoor) must be lower than ambMin (warm-end outdoor)\"}");
        return;
    }
    auto flowMaxV = useType == 1 ? req.heating_curve_wl1_flow_max : req.heating_curve_wl2_flow_max;
    auto flowMinV = useType == 1 ? req.heating_curve_wl1_flow_min : req.heating_curve_wl2_flow_min;
    if (flowMaxV && flowMinV && flowMaxV.value() <= flowMinV.value()) {
        server.send(400, "application/json",
            "{\"ok\":false,\"error\":\"flowMax must be greater than flowMin\"}");
        return;
    }

    bool any = req.heating_curve_amb_max || req.heating_curve_amb_min ||
               req.heating_curve_wl1_flow_max || req.heating_curve_wl1_flow_min ||
               req.heating_curve_wl2_flow_max || req.heating_curve_wl2_flow_min;
    if (!any) {
        server.send(400, "application/json",
            "{\"ok\":false,\"error\":\"no fields provided\"}");
        return;
    }

    auto *p = esphome::samsung_ac::get_protocol(target);
    if (!p) {
        server.send(500, "application/json", "{\"ok\":false,\"error\":\"no protocol\"}");
        return;
    }
    p->publish_request(haPtr, target, req);
    EVT_I("heating-curve · wl%d %s→ %s", useType, summary.c_str(), target.c_str());
    // EMPIRICAL FINDING (probed 2026-05-30 via /api/bus/probe):
    //   On this firmware variant (model code 115, AE080/AE120 family)
    //   FSV_2xxx (0x4254-0x4259) is invisible on F1/F2 — read requests
    //   produce no broadcast back (samples stay 0 after 30 s) and
    //   writes are silently rejected. The encoding is correct; the
    //   wire bytes are correct; the unit just doesn't accept reads
    //   or writes from non-master peers on this register family.
    //   Heating-curve writes need the F3/F4 master-role work to
    //   actually land. See docs/architecture/ADR-006 (writability
    //   map) + ADR-007 (the F3/F4 MITM plan).
    //
    // We still return ok:true because the request was successfully
    // queued onto the bus — clients can distinguish "encoded + sent"
    // from "accepted by the unit" via /api/bus/probe's samples-based
    // verification. The `note` field below makes the limitation
    // explicit so callers don't assume success means effect.
    server.send(200, "application/json",
        "{\"ok\":true,\"sent\":true,"
        "\"note\":\"writes encoded + queued on F1/F2 — but FSV_2xxx is not accepted on this firmware via F1/F2 (empirical, 2026-05-30). Writes will only take effect once F3/F4 master-role support lands.\"}");
}

void registerRoutes(WebServer &server) {
    server.on("/api/control/heating-curve", HTTP_POST, handleHeatingCurve);
}

}   // namespace routes::heating_curve
