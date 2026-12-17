#include "src/bus/bus_f3f4.h"
#include "src/bus/bus_sniffer.h"
#include "config.h"
#include "src/hw/event_log.h"
#include "src/nasa/protocol.h"
#include <HardwareSerial.h>
#include <vector>

using esphome::samsung_ac::process_data;
using esphome::samsung_ac::DecodeResult;
using esphome::samsung_ac::DecodeResultType;
using esphome::samsung_ac::MessageTarget;
using esphome::samsung_ac::Mode;
using esphome::samsung_ac::WaterHeaterMode;
using esphome::samsung_ac::FanMode;
using esphome::samsung_ac::AltMode;

// ─── Sniff-only MessageTarget ───────────────────────────────────────────
//
// MessageTarget is the abstract interface the NASA parser calls into
// when it successfully decodes a variable. The F1/F2 bus binds it to
// HaBridge (which updates device state, dispatches MQTT discoveries,
// and feeds the sniffer). On F3/F4 we don't want any of HaBridge's
// side effects — the wired remote is *not* a heat-pump device, and
// registering it as one would create ghost MQTT entities. Instead we
// override only set_custom_sensor to push into the sniffer with a
// SnifferBus::F3F4 tag; every other callback is a no-op.

namespace {

class SniffOnlyTarget : public MessageTarget {
public:
    uint32_t get_miliseconds() override { return millis(); }
    void publish_data(uint8_t /*id*/, std::vector<uint8_t> &&/*data*/) override {}
    void ack_data(uint8_t /*id*/) override {}
    void register_address(const std::string &/*address*/) override {}
    void set_power(const std::string &, bool) override {}
    void set_automatic_cleaning(const std::string &, bool) override {}
    void set_water_heater_power(const std::string &, bool) override {}
    void set_room_temperature(const std::string &, float) override {}
    void set_target_temperature(const std::string &, float) override {}
    void set_water_outlet_target(const std::string &, float) override {}
    void set_outdoor_temperature(const std::string &, float) override {}
    void set_indoor_eva_in_temperature(const std::string &, float) override {}
    void set_indoor_eva_out_temperature(const std::string &, float) override {}
    void set_target_water_temperature(const std::string &, float) override {}
    void set_mode(const std::string &, Mode) override {}
    void set_water_heater_mode(const std::string &, WaterHeaterMode) override {}
    void set_fanmode(const std::string &, FanMode) override {}
    void set_altmode(const std::string &, AltMode) override {}
    void set_swing_vertical(const std::string &, bool) override {}
    void set_swing_horizontal(const std::string &, bool) override {}
    void set_custom_sensor(const std::string &addr, uint16_t msg, float val) override {
        sniffRecord(SnifferBus::F3F4, addr, msg, val);
    }
    void set_error_code(const std::string &, int) override {}
    void set_outdoor_instantaneous_power(const std::string &, float) override {}
    void set_outdoor_cumulative_energy(const std::string &, float) override {}
    void set_outdoor_current(const std::string &, float) override {}
    void set_outdoor_voltage(const std::string &, float) override {}
    void set_outdoor_operation_odu_mode_text_sensor(const std::string &, int) override {}
    void set_outdoor_operation_heatcool_text_sensor(const std::string &, int) override {}
};

HardwareSerial f3f4Uart(RS485_F3F4_UART_NUM);
SniffOnlyTarget sniffTarget;
std::vector<uint8_t> f3f4RxBuf;
BusStats f3f4Stats = {0, 0, 0, 0, 0.0f};
bool f3f4Ready = false;

// Reserved for ADR-007 Phase 1+ when this bus gains a transmit path.
// On F1/F2 (bus.cpp) the equivalent is `lastByteMs`, used by
// transmitBytes() to enforce TX_QUIET_MS before driving the wire.
// Tracked here now so the omission is deliberate rather than
// "forgot to mirror it" when MITM rewriting lands.
uint32_t lastByteMs = 0;

constexpr size_t RX_BUF_HARD_CAP = 1024;

void updateRate(uint32_t now) {
    static uint32_t lastWindowMs = 0;
    static uint32_t windowStartPackets = 0;
    if (now - lastWindowMs >= 1000) {
        uint32_t delta = f3f4Stats.packetsOk - windowStartPackets;
        f3f4Stats.packetsPerSec = f3f4Stats.packetsPerSec * 0.9f + delta * 0.1f;
        windowStartPackets = f3f4Stats.packetsOk;
        lastWindowMs = now;
    }
}

} // namespace

void setupBusF3F4() {
    f3f4Uart.begin(RS485_BAUD, SERIAL_8E1,
                   RS485_F3F4_RX_PIN, RS485_F3F4_TX_PIN);
    // Reserve to the hard-cap so push_back never reallocates under heap
    // pressure (see src/bus/bus.cpp for the full reasoning — same crash
    // shape applies here, listen-only just means we hit it slightly less
    // often).
    f3f4RxBuf.reserve(RX_BUF_HARD_CAP);
    f3f4Ready = true;
    Serial.printf("[bus_f3f4] UART%d @ %d 8E1 RX=GPIO%d TX=GPIO%d (listen-only)\n",
                  RS485_F3F4_UART_NUM, RS485_BAUD,
                  RS485_F3F4_RX_PIN, RS485_F3F4_TX_PIN);
}

void loopBusF3F4() {
    if (!f3f4Ready) return;

    while (f3f4Uart.available()) {
        uint8_t b = (uint8_t)f3f4Uart.read();
        f3f4RxBuf.push_back(b);
        f3f4Stats.bytesRx++;
        lastByteMs = millis();

        DecodeResult r = process_data(f3f4RxBuf, &sniffTarget);
        if (r.type == DecodeResultType::Processed) {
            if (f3f4Stats.packetsOk == 0) EVT_I("bus_f3f4 · first packet decoded");
            f3f4Stats.packetsOk++;
            f3f4Stats.lastPacketMs = millis();
            f3f4RxBuf.erase(f3f4RxBuf.begin(), f3f4RxBuf.begin() + r.bytes);
        } else if (r.type == DecodeResultType::Discard) {
            f3f4Stats.packetsDiscarded++;
            f3f4RxBuf.erase(f3f4RxBuf.begin(), f3f4RxBuf.begin() + r.bytes);
        }

        if (f3f4RxBuf.size() > RX_BUF_HARD_CAP) {
            Serial.printf("[bus_f3f4] rxBuf overflow (%u bytes, no decode) — flushing\n",
                          (unsigned)f3f4RxBuf.size());
            f3f4RxBuf.clear();
            f3f4Stats.packetsDiscarded++;
        }
    }

    updateRate(millis());
}

const BusStats &getBusF3F4Stats() { return f3f4Stats; }
