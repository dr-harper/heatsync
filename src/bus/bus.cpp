#include "src/bus/bus.h"
#include "config.h"
#include "src/hw/event_log.h"
#include "src/nasa/protocol.h"
#include <HardwareSerial.h>
#include <vector>

using esphome::samsung_ac::process_data;
using esphome::samsung_ac::DecodeResult;
using esphome::samsung_ac::DecodeResultType;
using esphome::samsung_ac::MessageTarget;
using esphome::samsung_ac::get_protocol;

static HardwareSerial busUart(RS485_UART_NUM);
static MessageTarget *busTarget = nullptr;
static std::vector<uint8_t> rxBuf;
static BusStats stats = {0, 0, 0, 0, 0.0f};
static uint32_t lastByteMs = 0;
static bool     writesEnabled = false;
static uint32_t txCount = 0;
static uint32_t txBlockedCount = 0;

// Minimum quiet time on the bus before we transmit (collision avoidance).
// NASA bus characters take ~1.04 ms each at 9600 8N1; a 20-byte packet is
// ~21 ms — pick 40 ms so we wait through any partially-received frame.
static constexpr uint32_t TX_QUIET_MS = 40;

// Runaway protection: NASA frames are well under 256 bytes. If we accumulate
// more than this without a successful decode, something is wrong (wiring,
// baud rate, framing) and we drop the buffer.
static constexpr size_t RX_BUF_HARD_CAP = 1024;

void setupBus(MessageTarget *target) {
    busTarget = target;
    // Samsung NASA bus is 9600 8E1 (even parity). With 8N1 the UART
    // silently drops every byte as a framing error — presents as
    // bytesRx: 0 even when the bus is live.
    busUart.begin(RS485_BAUD, SERIAL_8E1, RS485_RX_PIN, RS485_TX_PIN);
#if RS485_DE_PIN >= 0
    // Boards whose transceiver isn't auto-direction (the HeatSync board's
    // THVD1450) get DE driven by the UART itself: RS-485 half-duplex mode
    // raises RTS while bytes are on the wire and drops it once the last
    // stop bit is out, so writeBus()'s write()+flush() needs no changes.
    busUart.setPins(RS485_RX_PIN, RS485_TX_PIN, -1, RS485_DE_PIN);
    if (!busUart.setMode(UART_MODE_RS485_HALF_DUPLEX)) {
        Serial.println("[bus] RS-485 half-duplex mode failed — F1/F2 writes won't reach the bus");
    }
#endif
    // Reserve the full hard-cap so push_back NEVER reallocates. Previously
    // reserve(256) meant the vector would grow to ~512 then ~1024 via
    // std::vector reallocation — each grow needs a contiguous heap block
    // of the new size. Under heap fragmentation (lowestLargest=12 observed
    // in normal operation, see crashdumps/), that allocation fails →
    // std::bad_alloc → C++ exceptions disabled in IDF → panic.
    // RX_BUF_HARD_CAP bytes (1 KB) at boot fixes this without changing
    // behaviour: we never use more than that anyway.
    rxBuf.reserve(RX_BUF_HARD_CAP);
    Serial.printf("[bus] UART%d @ %d 8E1 RX=GPIO%d TX=GPIO%d\n",
                  RS485_UART_NUM, RS485_BAUD, RS485_RX_PIN, RS485_TX_PIN);
}

static void updateRate(uint32_t now) {
    static uint32_t lastWindowMs = 0;
    static uint32_t windowStartPackets = 0;
    if (now - lastWindowMs >= 1000) {
        uint32_t delta = stats.packetsOk - windowStartPackets;
        // 10-second exponential moving average — smooths the per-second rate.
        stats.packetsPerSec = stats.packetsPerSec * 0.9f + delta * 0.1f;
        windowStartPackets = stats.packetsOk;
        lastWindowMs = now;
    }
}

void loopBus() {
    if (!busTarget) return;

    while (busUart.available()) {
        uint8_t b = (uint8_t)busUart.read();
        rxBuf.push_back(b);
        stats.bytesRx++;
        lastByteMs = millis();

        DecodeResult r = process_data(rxBuf, busTarget);
        if (r.type == DecodeResultType::Processed) {
            if (stats.packetsOk == 0) EVT_I("bus · first packet decoded");
            stats.packetsOk++;
            stats.lastPacketMs = millis();
            rxBuf.erase(rxBuf.begin(), rxBuf.begin() + r.bytes);
        } else if (r.type == DecodeResultType::Discard) {
            stats.packetsDiscarded++;
            rxBuf.erase(rxBuf.begin(), rxBuf.begin() + r.bytes);
        }
        // Fill — keep accumulating.

        if (rxBuf.size() > RX_BUF_HARD_CAP) {
            Serial.printf("[bus] rxBuf overflow (%u bytes, no decode) — flushing\n",
                          (unsigned)rxBuf.size());
            rxBuf.clear();
            stats.packetsDiscarded++;
        }
    }

    // Drain outgoing write queue. publish_request() in the NASA protocol
    // only QUEUES into outgoing_queue_; nothing else calls protocol_update,
    // so without this writes never reach the wire (txCount stayed at 0).
    static uint32_t lastTxDrain = 0;
    if (millis() - lastTxDrain >= 200) {
        lastTxDrain = millis();
        auto *p = get_protocol("");   // address ignored — NASA has one global protocol
        if (p) p->protocol_update(busTarget);
    }

    updateRate(millis());
}

const BusStats &getBusStats() {
    return stats;
}

void     setWritesEnabled(bool on) { writesEnabled = on; }
bool     getWritesEnabled()        { return writesEnabled; }
uint32_t getLastByteMs()           { return lastByteMs; }
uint32_t getTxCount()              { return txCount; }
uint32_t getTxBlockedCount()       { return txBlockedCount; }

bool transmitBytes(const uint8_t *data, size_t len, uint32_t txWaitMs) {
    if (!writesEnabled) {
        txBlockedCount++;
        EVT_W("tx · blocked (writes disabled) %u bytes", (unsigned)len);
        return false;
    }
    if (!data || len == 0) return false;

    // Wait for the bus to be quiet for TX_QUIET_MS, polling RX while we wait.
    uint32_t waitStart = millis();
    while (millis() - lastByteMs < TX_QUIET_MS) {
        if (millis() - waitStart > txWaitMs) {
            Serial.println(F("[bus] tx timed out waiting for quiet bus"));
            return false;
        }
        // Keep draining UART so the decoder stays current.
        if (busUart.available()) {
            uint8_t b = (uint8_t)busUart.read();
            rxBuf.push_back(b);
            stats.bytesRx++;
            lastByteMs = millis();
            if (busTarget) process_data(rxBuf, busTarget);
        }
        delay(1);
    }

    size_t written = busUart.write(data, len);
    busUart.flush();
    txCount++;
    EVT_I("tx · %u/%u bytes", (unsigned)written, (unsigned)len);
    return written == len;
}
