#ifndef BUS_F3F4_H
#define BUS_F3F4_H

#include <Arduino.h>
#include "src/bus/bus.h"   // BusStats — same shape, different bus

// Second NASA RS485 bus — F3/F4, the wired-remote↔IDU wire.
//
// Phase 0 (ADR-007): LISTEN-ONLY. HeatSync sniffs the bus passively,
// pushes every decoded frame into the shared sniffer cache with a
// SnifferBus::F3F4 tag, but never transmits. The transmit path lives
// behind a separate guard so it can be enabled (and tested) once we're
// confident the parser handles F3/F4 traffic cleanly.
//
// Hardware: an M5 Atom Tail485 on the M5 Atom S3 Lite's Grove port,
// wired in PARALLEL with the existing remote↔IDU pair. The Tail485's
// SP485-style transceiver does its own DE/RE flip on transmit detect;
// no GPIO needed from us to keep the line in RX mode.
//
// Setup the bus once at boot; pump RX bytes every loop iteration. No
// stats getter for now — overall traffic appears in `getBusStats()`
// alongside F1/F2's via the bytesRx/packetsOk fields below.

void setupBusF3F4();
void loopBusF3F4();
const BusStats &getBusF3F4Stats();

#endif // BUS_F3F4_H
