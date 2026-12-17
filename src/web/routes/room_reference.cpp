#include "src/web/routes/room_reference.h"

#include <cmath>

#include "src/heat/virtual_setpoint.h"
#include "src/web/web_helpers.h"

namespace routes::room_reference {

namespace {

void handleStatus() {
    if (!requireAuth()) return;
    auto st = virtual_setpoint::status();
    auto num = [](float v) { return std::isnan(v) ? String("null") : String(v, 1); };
    String body = "{\"enabled\":";
    body += virtual_setpoint::enabled() ? "true" : "false";
    body += ",\"status\":\"";       body += virtual_setpoint::stateText(st.state);
    body += "\",\"desiredC\":";     body += num(st.desiredC);
    body += ",\"offsetC\":";         body += num(st.offsetC);
    body += ",\"unitTargetC\":";     body += num(st.unitTargetC);
    body += ",\"referenceC\":";      body += num(st.referenceC);
    body += ",\"referenceAgeS\":";   body += String((unsigned long)st.referenceAgeS);
    body += ",\"referenceFrom\":\""; body += st.referenceFrom;
    body += "\",\"controllerC\":";  body += num(st.controllerC);
    body += ",\"compressorIdleS\":"; body += String((long)st.idleS);
    body += "}";
    server.send(200, "application/json", body);
}

// A reading from anything that can make an HTTP call (an HA rest_command,
// a script). Read as fresh for 15 minutes.
void handleReference() {
    if (!requireAuth()) return;
    String value = server.arg("value");
    if (value.length() == 0) {
        server.send(400, "application/json", "{\"ok\":false,\"error\":\"missing value\"}");
        return;
    }
    if (!virtual_setpoint::acceptReading(value, "http")) {
        server.send(400, "application/json",
            "{\"ok\":false,\"error\":\"value must be a number from 0 to 40 °C\"}");
        return;
    }
    server.send(200, "application/json", "{\"ok\":true}");
}

}   // namespace

void registerRoutes(WebServer &server) {
    server.on("/api/virtual-setpoint/status",    HTTP_GET,  handleStatus);
    server.on("/api/virtual-setpoint/reference", HTTP_POST, handleReference);
}

}   // namespace routes::room_reference
