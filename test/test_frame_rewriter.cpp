// Host-runnable tests for nasa_rewriter::rewriteRoomTemp.
//
// The rewriter is the pure-function core of the ADR-007 Phase 3+ MITM
// bridge — given a raw NASA frame from the wired remote, return either
// the same bytes (pass-through) or a modified frame with the room-temp
// payload swapped to our BLE reading. These tests pin the contract:
//
//   1. Frames from a non-0x50 class pass through verbatim.
//   2. Frames from 0x50 that don't contain 0x4203/0x4204 pass through.
//   3. Frames from 0x50 that contain 0x4203 are rewritten — payload
//      reflects the injected value, the resulting frame is valid (CRC,
//      size), and Packet::decode round-trips the new value back out.
//   4. Same for 0x4204 (alternate TEMP_ROOM msgNo).
//   5. NaN injected value short-circuits to pass-through (avoids parse
//      cost when the BLE sensor is stale).
//   6. Malformed input returns ParseError + the original bytes (defense
//      in depth — bridge must forward bytes even if it can't parse).

#include "src/nasa/frame_rewriter.h"
#include "src/nasa/protocol_nasa.h"
#include "src/nasa/protocol.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

namespace {

int g_failures = 0;
int g_checks   = 0;

#define CHECK(cond)                                                    \
    do {                                                               \
        ++g_checks;                                                    \
        if (!(cond)) {                                                 \
            ++g_failures;                                              \
            std::fprintf(stderr,                                       \
                "  FAIL  %s:%d: %s\n", __FILE__, __LINE__, #cond);     \
        }                                                              \
    } while (0)

using namespace esphome::samsung_ac;
using nasa_rewriter::rewriteRoomTemp;
using nasa_rewriter::RewriteAction;

// Build a NASA frame with the given source class, addressed to
// 20.00.00 (indoor), carrying a single Variable message at `msgNo`
// with payload `value`. Uses Packet::create + encode so we get a
// well-formed frame with valid CRC — the exact shape the real wired
// remote sends.
std::vector<uint8_t> makeFrame(uint8_t srcClass, uint16_t msgNo, int value) {
    Address indoor;
    indoor.klass   = AddressClass::Indoor;
    indoor.channel = 0;
    indoor.address = 0;

    Packet pkt = Packet::create(indoor, DataType::Notification,
                                (MessageNumber)msgNo, value);

    pkt.sa.klass   = (AddressClass)srcClass;
    pkt.sa.channel = 0;
    pkt.sa.address = 0x20;   // arbitrary aa byte for the remote

    return pkt.encode();
}

// ─── Pass-through cases ─────────────────────────────────────────────

void test_non_remote_class_passes_through() {
    // Frame from 0x20 (indoor unit) carrying 0x4203 — NOT the wired
    // remote, so the rewriter must leave it alone even though the
    // msgNo matches.
    auto frame = makeFrame(0x20, 0x4203, 250);   // 25.0 °C
    auto out   = rewriteRoomTemp(frame, 18.0f);
    CHECK(out.action == RewriteAction::PassThrough);
    CHECK(out.touchedMsgNo == 0);
    CHECK(out.frame == frame);
}

void test_remote_without_room_temp_passes_through() {
    // Frame from 0x50 (wired remote) carrying 0x4000 OP_POWER — wrong
    // msgNo, must pass through even though source matches.
    auto frame = makeFrame(0x50, 0x4000, 1);
    auto out   = rewriteRoomTemp(frame, 18.0f);
    CHECK(out.action == RewriteAction::PassThrough);
    CHECK(out.frame == frame);
}

void test_nan_short_circuits() {
    // Even a perfect 0x50 + 0x4203 frame must pass through when the
    // BLE reading is NaN. Caller wires "no fresh reading" into pure
    // pass-through this way without a separate branch.
    auto frame = makeFrame(0x50, 0x4203, 250);
    auto out   = rewriteRoomTemp(frame, std::nanf(""));
    CHECK(out.action == RewriteAction::PassThrough);
    CHECK(out.frame == frame);
}

void test_malformed_returns_parse_error_with_original() {
    // Random garbage that doesn't parse — rewriter MUST forward bytes
    // verbatim (action=ParseError, frame unchanged). A bridge that
    // silently dropped malformed frames would break the wired remote
    // ↔ IDU link on any firmware quirk we hadn't seen.
    std::vector<uint8_t> garbage{0xFF, 0xFE, 0xFD, 0xFC, 0xFB, 0xFA};
    auto out = rewriteRoomTemp(garbage, 20.0f);
    CHECK(out.action == RewriteAction::ParseError);
    CHECK(out.frame == garbage);
}

// ─── Rewrite cases ─────────────────────────────────────────────────

// Decode a rewritten frame back to confirm the new value made it
// through end-to-end. Returns the int16 value of the named msgNo,
// or 0x7FFF if not found / decode failed.
int decodeMsgValue(std::vector<uint8_t> frame, uint16_t msgNo) {
    Packet pkt;
    auto r = pkt.decode(frame);
    if (r.type != DecodeResultType::Processed) return 0x7FFF;
    for (auto &m : pkt.messages) {
        if ((uint16_t)m.messageNumber == msgNo) return (int)m.value;
    }
    return 0x7FFF;
}

void test_remote_0x4203_gets_rewritten() {
    // Wired remote broadcasting 25.0 °C; we inject 18.7 °C from a BLE
    // sensor that's reading a colder room than the wall sensor.
    auto original = makeFrame(0x50, 0x4203, 250);
    auto out      = rewriteRoomTemp(original, 18.7f);

    CHECK(out.action == RewriteAction::Rewritten);
    CHECK(out.touchedMsgNo == 0x4203);
    CHECK(out.frame != original);                  // bytes differ
    CHECK(out.frame.size() == original.size());    // but same length (Variable type)

    // Decoded value should be 187 (= 18.7 × 10, int16).
    int v = decodeMsgValue(out.frame, 0x4203);
    CHECK(v == 187);

    // And the rewritten frame must itself be a valid NASA frame —
    // start byte + end byte + CRC checked by decode above.
}

void test_remote_0x4204_gets_rewritten() {
    // Same as above but for the alternate TEMP_ROOM msgNo. Some Samsung
    // firmwares broadcast on 0x4204, others on 0x4203, some on both.
    auto original = makeFrame(0x50, 0x4204, 250);
    auto out      = rewriteRoomTemp(original, 21.3f);

    CHECK(out.action == RewriteAction::Rewritten);
    CHECK(out.touchedMsgNo == 0x4204);
    int v = decodeMsgValue(out.frame, 0x4204);
    CHECK(v == 213);
}

void test_rewritten_frame_round_trips_decoder() {
    // Belt + braces: feed the rewritten frame back through the
    // rewriter. It should now decode cleanly and contain our injected
    // value, and a second rewrite with a different temp should swap it
    // again (idempotent over the operation).
    auto original = makeFrame(0x50, 0x4203, 250);
    auto first    = rewriteRoomTemp(original, 19.0f);
    CHECK(first.action == RewriteAction::Rewritten);

    auto second = rewriteRoomTemp(first.frame, 22.5f);
    CHECK(second.action == RewriteAction::Rewritten);
    CHECK(decodeMsgValue(second.frame, 0x4203) == 225);
}

void test_encoded_bytes_match_int16_big_endian() {
    // Two values that exercise the high byte boundary (255 = 0x00FF
    // crosses into 256 = 0x0100) plus the standard 20.0°C / 30.5°C
    // shape. Bytes are scanned out of the encoded frame directly —
    // sidesteps the upstream decoder's unsigned-int16 interpretation
    // which is asymmetric vs the encoder (see frame_rewriter.cpp's
    // SIGN NOTE). For room temp the values are always positive so
    // this asymmetry never bites us in production, but the test pins
    // that the bytes on the wire are exactly what we wrote.
    struct Case { float input; uint8_t hi; uint8_t lo; };
    Case cases[] = {
        {20.0f, 0x00, 0xC8},   // 200 → 0x00C8
        {25.5f, 0x00, 0xFF},   // 255 → 0x00FF (high-byte boundary)
        {25.6f, 0x01, 0x00},   // 256 → 0x0100 (high-byte just crossed)
        {30.5f, 0x01, 0x31},   // 305 → 0x0131
        { 5.0f, 0x00, 0x32},   //  50 → 0x0032 (low end of clamp)
        {35.0f, 0x01, 0x5E},   // 350 → 0x015E (high end of clamp)
    };
    for (const auto &c : cases) {
        auto original = makeFrame(0x50, 0x4203, 0);
        auto out      = rewriteRoomTemp(original, c.input);
        CHECK(out.action == RewriteAction::Rewritten);
        // Find the 0x42 0x03 msgNo marker and check the next 2 bytes.
        // Skips reliance on the upstream decoder for this assertion.
        bool found = false;
        for (size_t i = 0; i + 3 < out.frame.size(); ++i) {
            if (out.frame[i] == 0x42 && out.frame[i+1] == 0x03) {
                CHECK(out.frame[i+2] == c.hi);
                CHECK(out.frame[i+3] == c.lo);
                found = true;
                break;
            }
        }
        CHECK(found);
    }
}

void test_expected_class_override() {
    // The expectedRemoteClass parameter defaults to 0x50 but lets the
    // caller target a different class (e.g. if a future Samsung accessory
    // uses 0x40 RMC or similar). Verify the override works.
    auto frame = makeFrame(0x40, 0x4203, 250);
    auto out0  = rewriteRoomTemp(frame, 20.0f, 0x50);   // default
    CHECK(out0.action == RewriteAction::PassThrough);   // 0x40 != 0x50
    auto out1  = rewriteRoomTemp(frame, 20.0f, 0x40);   // override
    CHECK(out1.action == RewriteAction::Rewritten);
}

}   // namespace

int main() {
    test_non_remote_class_passes_through();
    test_remote_without_room_temp_passes_through();
    test_nan_short_circuits();
    test_malformed_returns_parse_error_with_original();

    test_remote_0x4203_gets_rewritten();
    test_remote_0x4204_gets_rewritten();
    test_rewritten_frame_round_trips_decoder();
    test_encoded_bytes_match_int16_big_endian();

    test_expected_class_override();

    if (g_failures) {
        std::fprintf(stderr,
            "frame_rewriter: %d/%d checks failed\n", g_failures, g_checks);
        return 1;
    }
    std::printf("frame_rewriter: %d checks passed\n", g_checks);
    return 0;
}
