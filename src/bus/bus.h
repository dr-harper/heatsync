#ifndef BUS_H
#define BUS_H

#include <Arduino.h>
#include "src/nasa/protocol.h"

// Stats are read by the dashboard and (later) the onboarding wizard's
// "bus health" check — packet rate alone tells the installer the wiring
// is correct before they touch WiFi or MQTT.
struct BusStats {
    uint32_t bytesRx;       // Total bytes received since boot
    uint32_t packetsOk;     // Successfully decoded NASA packets
    uint32_t packetsDiscarded;  // Frames the decoder rejected (CRC, framing)
    uint32_t lastPacketMs;  // millis() at last successful decode
    float    packetsPerSec; // 10 s windowed rate
};

void setupBus(esphome::samsung_ac::MessageTarget *target);
void loopBus();
const BusStats &getBusStats();

// Write a NASA frame to the bus.
//   - Returns false immediately if writesEnabled is false in HvacConfig
//   - Waits up to txWaitMs for inter-frame silence (collision avoidance)
//   - Returns true if the bytes were written to UART (does not wait for ack)
bool transmitBytes(const uint8_t *data, size_t len, uint32_t txWaitMs = 500);

void setWritesEnabled(bool on);
bool getWritesEnabled();
uint32_t getLastByteMs();   // millis() of most recent RX byte (for tx gating)
uint32_t getTxCount();
uint32_t getTxBlockedCount(); // tx requests rejected because writes are off

#endif // BUS_H
