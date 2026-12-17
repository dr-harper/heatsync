#ifndef HEATSYNC_NASA_FRAME_REWRITER_H
#define HEATSYNC_NASA_FRAME_REWRITER_H

#include <cstdint>
#include <vector>

// Pure-function NASA frame rewriter for the F3/F4 MITM bridge (ADR-007
// Phase 3+). Takes a raw NASA frame received on the remote-facing side
// of the bridge, returns the bytes to transmit on the IDU-facing side.
//
// The bridge state machine (not in this file — lives in src/bus/
// once the second transceiver lands) does the actual UART I/O; this
// module is pure logic and host-testable. No globals, no Arduino API.
//
// Behaviour:
//   • If the input frame is from address class `expectedRemoteClass`
//     (default 0x50 — the wired-remote class on Samsung NASA), AND it
//     contains a TEMP_ROOM message (0x4203 or 0x4204 — Samsung uses
//     either depending on firmware variant), the payload is rewritten
//     to `newTempC` (rounded to int16 × 10). CRC + size are recomputed
//     automatically by Packet::encode.
//   • If newTempC is NaN, the frame passes through verbatim. Lets the
//     caller wire "no fresh BLE reading" into pure pass-through without
//     a separate branch.
//   • If the frame's source isn't class 0x50, OR doesn't contain a
//     TEMP_ROOM message, OR fails to parse, it's returned byte-perfect.
//     Defense-in-depth: a parse error is treated as "forward verbatim"
//     rather than "drop", so a future firmware quirk can't silently
//     break the wired remote ↔ IDU link.
//
// See ADR-007 for the rationale + the broader bridge plan.

namespace nasa_rewriter {

enum class RewriteAction : uint8_t {
    PassThrough = 0,   // Frame not modified — forward verbatim
    Rewritten   = 1,   // 0x4203 or 0x4204 payload was swapped
    ParseError  = 2,   // Frame couldn't be parsed; still forward verbatim
};

struct RewriteResult {
    std::vector<uint8_t> frame;          // Bytes to forward
    RewriteAction        action;
    uint16_t             touchedMsgNo;   // 0 if PassThrough/ParseError, else 0x4203/0x4204
};

// Rewrite a single NASA frame's TEMP_ROOM payload, if present.
// Caller is responsible for clamping/validating newTempC before calling
// (typical: 5–35 °C from the BLE sensor).
RewriteResult rewriteRoomTemp(
    const std::vector<uint8_t> &input,
    float                       newTempC,
    uint8_t                     expectedRemoteClass = 0x50);

}   // namespace nasa_rewriter

#endif   // HEATSYNC_NASA_FRAME_REWRITER_H
