#include "src/nasa/frame_rewriter.h"
#include "src/nasa/protocol_nasa.h"
#include "src/nasa/protocol.h"

#include <cmath>

using esphome::samsung_ac::Packet;
using esphome::samsung_ac::DecodeResultType;
using esphome::samsung_ac::MessageNumber;
using esphome::samsung_ac::MessageSetType;

namespace nasa_rewriter {

// TEMP_ROOM has two known msgNo aliases depending on Samsung firmware
// variant. 70p4z's table names 0x4203 as TEMP_ROOM and 0x4204 as
// MOD_CURRENT_TEMP; ESPHome's upstream enum uses VAR_in_temp_room_f =
// 0x4204. On the test unit (model code 115) both msgNos broadcast with
// identical values. Rewrite both — whichever the IDU's load-comp /
// thermostat path consumes, we've covered it.
static constexpr uint16_t TEMP_ROOM_MSGNO_A = 0x4203;
static constexpr uint16_t TEMP_ROOM_MSGNO_B = 0x4204;

RewriteResult rewriteRoomTemp(
    const std::vector<uint8_t> &input,
    float                       newTempC,
    uint8_t                     expectedRemoteClass)
{
    // No fresh reading → pure pass-through. Avoids the parse cost too.
    if (std::isnan(newTempC)) {
        return {input, RewriteAction::PassThrough, 0};
    }

    // Packet::decode takes a mutable vector reference (the API was
    // designed for the streaming RX path which trims processed bytes).
    // We don't actually want it to trim our caller's data, so work on
    // a copy. The decode is a parse-only operation against the bytes
    // — no I/O — so the cost is just the copy itself (~tens of bytes
    // for a typical NASA frame).
    std::vector<uint8_t> copy(input);
    Packet pkt;
    auto r = pkt.decode(copy);
    if (r.type != DecodeResultType::Processed) {
        // Parse failure → defensive pass-through. The bridge MUST
        // forward bytes even if it can't make sense of them, otherwise
        // a firmware quirk we haven't seen yet could silently break
        // the remote ↔ IDU link. Surfacing the parse failure via the
        // action enum lets the caller log it.
        return {input, RewriteAction::ParseError, 0};
    }

    // Only rewrite frames from the expected remote class. NASA addresses
    // are kk.cc.aa — the high byte (klass) identifies the device type.
    // 0x50 is the wired-remote class. Other classes pass through.
    if ((uint8_t)pkt.sa.klass != expectedRemoteClass) {
        return {input, RewriteAction::PassThrough, 0};
    }

    // Walk the message list. Both 0x4203 and 0x4204 are Variable-type
    // (2-byte payload representing °C × 10) — the MessageSet constructor
    // infers this from msgNo bits 9-10 (== 0b01). We assert that here
    // as a defensive check; if a future firmware ever broadcasts these
    // as a different type the rewrite would corrupt the frame so we'd
    // rather pass-through than fail loudly.
    //
    // SIGN NOTE: the upstream MessageSet::encode writes the low 16 bits
    // sign-correctly (so -50 → 0xFF 0xCE on the wire) but the matching
    // MessageSet::decode reads the bytes as unsigned (so 0xFF 0xCE
    // round-trips back as 65486, not -50). That asymmetry doesn't bite
    // us for room temp — the bridge clamps the BLE reading to 5–35 °C
    // before calling us, so the encoded value is always positive. If
    // this rewriter is ever reused for `0x420c INDOOR_OUTER_TEMP` (can
    // be negative in winter) the decoder asymmetry needs addressing.
    const int16_t encoded = (int16_t)lroundf(newTempC * 10.0f);
    uint16_t touched = 0;
    for (auto &msg : pkt.messages) {
        const uint16_t mn = (uint16_t)msg.messageNumber;
        if (mn == TEMP_ROOM_MSGNO_A || mn == TEMP_ROOM_MSGNO_B) {
            if (msg.type == MessageSetType::Variable) {
                msg.value  = encoded;
                touched    = mn;
            }
            // If a future firmware ships these as Enum/LongVariable/
            // Structure we silently skip — pass-through wins over
            // corrupting the frame.
        }
    }

    if (touched == 0) {
        // Frame was from the wired remote but didn't carry a TEMP_ROOM.
        // Many MWR-WW10N frames are mode/power/setpoint commands that
        // don't include the room reading.
        return {input, RewriteAction::PassThrough, 0};
    }

    // Re-encode: Packet::encode recomputes the size field + the CRC16
    // over the [src..messages-end] region. Output is byte-equivalent to
    // the input except for the swapped 2-byte payload and the 2-byte
    // CRC tail.
    auto rewritten = pkt.encode();
    return {std::move(rewritten), RewriteAction::Rewritten, touched};
}

}   // namespace nasa_rewriter
