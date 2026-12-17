#include "src/web/routes/bus_probe.h"
#include <cstring>
#include "src/web/web_helpers.h"
#include "src/bus/bus.h"
#include "src/bus/bus_sniffer.h"
#include "src/ha/ha_bridge.h"
#include "src/hw/event_log.h"
#include "src/nasa/protocol.h"
#include "src/nasa/protocol_nasa.h"
#include "src/nasa/register_encoding.h"

namespace routes::bus_probe {

// One-shot register peek/poke against the NASA bus. The original
// handler lived in web_server.cpp as `handleApiBusProbe`; extracted
// here as the pilot for the routes/ migration (see CLAUDE.md
// section "New HTTP endpoints live in src/web/routes/"). Behaviour
// unchanged — pure relocation.
static void handleBusProbe() {
    if (!requireAuth()) return;

    String bus = server.hasArg("bus") ? server.arg("bus") : String("f1");
    String op  = server.hasArg("op")  ? server.arg("op")  : String("read");
    String reg = server.arg("reg");

    // F3/F4 — listen-only as of 2026-05-30. The second UART (Atom Tail485
    // on the Grove port) feeds the sniffer with a bus="f3" tag, but the
    // transmit path isn't built yet (ADR-007 Phase 1+). Writes still 503;
    // reads return the most recently sniffed value if any has been seen.
    if (bus == "f3" || bus == "F3" || bus == "f3f4") {
        if (op == "write") {
            server.send(503, "application/json",
                "{\"ok\":false,\"error\":\"F3/F4 writes not implemented (listen-only) — see ADR-007\",\"bus\":\"f3\",\"hint\":\"sniff for now; transmit path lands when the MITM splice firmware does\"}");
            return;
        }
        if (reg.length() == 0) {
            server.send(400, "application/json",
                "{\"ok\":false,\"error\":\"reg required (hex string like 0x4203)\"}");
            return;
        }
        uint16_t regNum = (uint16_t)strtoul(reg.c_str(), nullptr, 16);
        auto rows = sniffSnapshot();
        for (const auto &e : rows) {
            if (e.bus == SnifferBus::F3F4 && e.msgNo == regNum) {
                char buf[256];
                snprintf(buf, sizeof(buf),
                    "{\"ok\":true,\"bus\":\"f3\",\"reg\":\"0x%04x\",\"source\":\"%s\","
                    "\"value\":%.3f,\"samples\":%lu,\"changes\":%lu,\"sinceChangeMs\":%lu}",
                    (unsigned)regNum, e.source,
                    (double)e.value,
                    (unsigned long)e.samples, (unsigned long)e.changes,
                    (unsigned long)(millis() - e.lastChangedMs));
                server.send(200, "application/json", buf);
                return;
            }
        }
        char buf[256];
        snprintf(buf, sizeof(buf),
            "{\"ok\":true,\"bus\":\"f3\",\"reg\":\"0x%04x\",\"value\":null,"
            "\"hint\":\"register not yet observed on F3/F4 — adapter may be unplugged, polarity reversed, or remote hasn't broadcast this msgNo\"}",
            (unsigned)regNum);
        server.send(200, "application/json", buf);
        return;
    }
    if (!(bus == "f1" || bus == "F1" || bus == "f1f2")) {
        server.send(400, "application/json",
            "{\"ok\":false,\"error\":\"unknown bus — use 'f1' or 'f3'\"}");
        return;
    }
    if (reg.length() == 0) {
        server.send(400, "application/json",
            "{\"ok\":false,\"error\":\"reg required (hex string like 0x4254)\"}");
        return;
    }
    if (!getWritesEnabled()) {
        server.send(400, "application/json",
            "{\"ok\":false,\"error\":\"bus writes disabled — even reads need to transmit a Request frame. Enable in Settings\"}");
        return;
    }
    HaBridge *haPtr = getHaBridge();
    if (!haPtr) {
        server.send(500, "application/json",
            "{\"ok\":false,\"error\":\"bridge unavailable\"}");
        return;
    }
    std::string indoor;
    for (const auto &a : haPtr->addresses()) {
        if (esphome::samsung_ac::get_address_type(a) ==
            esphome::samsung_ac::AddressType::Indoor && a.size() != 2) {
            indoor = a; break;
        }
    }
    if (indoor.empty()) {
        server.send(400, "application/json",
            "{\"ok\":false,\"error\":\"no indoor unit seen on bus yet\"}");
        return;
    }

    uint16_t regNum = (uint16_t)strtoul(reg.c_str(), nullptr, 16);
    bool confirm = server.hasArg("confirm") && server.arg("confirm") == "1";

    // Sniffer cache lookup — last broadcast value for (indoor, reg) on F1/F2.
    // Explicitly filter by bus so an F3/F4 entry with the same msgNo doesn't
    // shadow the F1/F2 one we care about (e.g. 0x4203 broadcast by both the
    // IDU on F1/F2 and the wired remote on F3/F4).
    auto lookupCached = [&](float *outValue, uint32_t *outLastChangedMs,
                            uint32_t *outSamples) -> bool {
        auto rows = sniffSnapshot();
        for (auto &e : rows) {
            if (e.bus == SnifferBus::F1F2 && e.msgNo == regNum && strcmp(e.source, indoor.c_str()) == 0) {
                *outValue = e.value;
                *outLastChangedMs = e.lastChangedMs;
                *outSamples = e.samples;
                return true;
            }
        }
        return false;
    };

    if (op == "read") {
        float preValue = NAN;
        uint32_t preChanged = 0;
        uint32_t preSamples = 0;
        lookupCached(&preValue, &preChanged, &preSamples);

        // Send a Read request so the unit broadcasts its current value.
        esphome::samsung_ac::publish_raw_read(haPtr, indoor, regNum);

        if (!confirm) {
            // Return whatever's in the cache right now (may be stale).
            char buf[256];
            snprintf(buf, sizeof(buf),
                "{\"ok\":true,\"bus\":\"f1\",\"reg\":\"0x%04x\","
                "\"cached\":{\"value\":%g,\"sinceChangeMs\":%lu,\"samples\":%lu},"
                "\"requested\":true,\"hint\":\"add confirm=1 to wait up to 5 s for fresh value\"}",
                regNum, (double)preValue,
                (unsigned long)(preChanged ? millis() - preChanged : 0),
                (unsigned long)preSamples);
            server.send(200, "application/json", buf);
            return;
        }

        // Poll sniffer until a new sample arrives or timeout.
        // Default 10 s — empirically Samsung's echo cadence runs 3-8 s
        // after a write. Caller can override up to 30 s; clamp so a
        // malformed query can't block the web server thread forever.
        uint32_t waitMs = server.hasArg("waitMs")
            ? (uint32_t)server.arg("waitMs").toInt() : 10000u;
        if (waitMs > 30000u) waitMs = 30000u;
        uint32_t deadline = millis() + waitMs;
        while (millis() < deadline) {
            delay(150);
            float v;
            uint32_t lc, samp;
            // Check `samples` not `lastChangedMs` — the sniffer only
            // updates lastChangedMs when the value changes vs the prior
            // sample. Stable broadcasts (write echoed with same value)
            // still bump `samples`. Without this we'd report
            // echoed:false on a successful write that the unit
            // confirms with an identical value back.
            if (lookupCached(&v, &lc, &samp) && samp > preSamples) {
                char buf[256];
                snprintf(buf, sizeof(buf),
                    "{\"ok\":true,\"bus\":\"f1\",\"reg\":\"0x%04x\","
                    "\"value\":%g,\"sinceChangeMs\":%lu,\"samples\":%lu,"
                    "\"echoed\":true,\"waitedMs\":%lu}",
                    regNum, (double)v,
                    (unsigned long)(millis() - lc), (unsigned long)samp,
                    (unsigned long)(waitMs - (deadline - millis())));
                server.send(200, "application/json", buf);
                return;
            }
        }
        char buf[256];
        snprintf(buf, sizeof(buf),
            "{\"ok\":true,\"bus\":\"f1\",\"reg\":\"0x%04x\","
            "\"value\":null,\"echoed\":false,\"waitedMs\":%lu,"
            "\"hint\":\"register never broadcast in window — unit may not broadcast this addr, or echo cadence > waitMs\"}",
            regNum, (unsigned long)waitMs);
        server.send(200, "application/json", buf);
        return;
    }

    if (op == "write") {
        if (!server.hasArg("value")) {
            server.send(400, "application/json",
                "{\"ok\":false,\"error\":\"value required for write op\"}");
            return;
        }
        float val = server.arg("value").toFloat();
        String enc = server.hasArg("encoding") ? server.arg("encoding") : String("raw");
        int32_t encoded;
        if (!nasa_reg::encodeForRegister(val, enc.c_str(), &encoded)) {
            server.send(400, "application/json",
                "{\"ok\":false,\"error\":\"unknown encoding — use int16x10, bool, raw, int16, u8, u16\"}");
            return;
        }

        EVT_W("bus probe · write 0x%04x value=%g (encoding=%s, encoded=%ld)",
              (unsigned)regNum, (double)val, enc.c_str(), (long)encoded);

        // Capture pre-write change timestamp so confirm can spot a
        // fresh broadcast (different lastChangedMs).
        float preValue = NAN;
        uint32_t preChanged = 0;
        uint32_t preSamples = 0;
        lookupCached(&preValue, &preChanged, &preSamples);

        bool sent = esphome::samsung_ac::publish_raw_write(
            haPtr, indoor, regNum, encoded);
        if (!sent) {
            server.send(500, "application/json",
                "{\"ok\":false,\"error\":\"failed to queue packet — malformed address?\"}");
            return;
        }

        if (!confirm) {
            char buf[200];
            snprintf(buf, sizeof(buf),
                "{\"ok\":true,\"bus\":\"f1\",\"reg\":\"0x%04x\","
                "\"sent\":%ld,\"encoding\":\"%s\","
                "\"hint\":\"add confirm=1 to wait up to 5 s for echo\"}",
                regNum, (long)encoded, enc.c_str());
            server.send(200, "application/json", buf);
            return;
        }

        // Default 10 s — empirically Samsung's echo cadence runs 3-8 s
        // after a write. Caller can override up to 30 s; clamp so a
        // malformed query can't block the web server thread forever.
        uint32_t waitMs = server.hasArg("waitMs")
            ? (uint32_t)server.arg("waitMs").toInt() : 10000u;
        if (waitMs > 30000u) waitMs = 30000u;
        uint32_t deadline = millis() + waitMs;
        while (millis() < deadline) {
            delay(150);
            float v;
            uint32_t lc, samp;
            if (lookupCached(&v, &lc, &samp) && samp > preSamples) {
                char buf[256];
                snprintf(buf, sizeof(buf),
                    "{\"ok\":true,\"bus\":\"f1\",\"reg\":\"0x%04x\","
                    "\"sent\":%ld,\"encoding\":\"%s\","
                    "\"echoed\":true,\"echoedValue\":%g,\"waitedMs\":%lu}",
                    regNum, (long)encoded, enc.c_str(), (double)v,
                    (unsigned long)(waitMs - (deadline - millis())));
                server.send(200, "application/json", buf);
                return;
            }
        }
        char buf[256];
        snprintf(buf, sizeof(buf),
            "{\"ok\":true,\"bus\":\"f1\",\"reg\":\"0x%04x\","
            "\"sent\":%ld,\"encoding\":\"%s\","
            "\"echoed\":false,\"waitedMs\":%lu,"
            "\"hint\":\"write sent but no broadcast in window — try waitMs=20000, or the register may be unwritable from F1/F2 (test via F3/F4 master role when wired)\"}",
            regNum, (long)encoded, enc.c_str(), (unsigned long)waitMs);
        server.send(200, "application/json", buf);
        return;
    }

    server.send(400, "application/json",
        "{\"ok\":false,\"error\":\"op must be read or write\"}");
}

void registerRoutes(WebServer &server) {
    server.on("/api/bus/probe", HTTP_POST, handleBusProbe);
}

}   // namespace routes::bus_probe
