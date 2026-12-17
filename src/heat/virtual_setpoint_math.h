#ifndef HEATSYNC_HEAT_VIRTUAL_SETPOINT_MATH_H
#define HEATSYNC_HEAT_VIRTUAL_SETPOINT_MATH_H

#include <cmath>
#include <cstdlib>
#include <cstdint>

// The arithmetic behind the virtual setpoint (virtual_setpoint.h), kept
// free of Arduino, config and bus types so the host tests can pin it.
//
// The wired controller's room sensor is often somewhere unrepresentative
// (a hallway cupboard, next to the cylinder). The user picks a reference
// sensor in the room they care about and a target for that room. The
// unit is then given
//
//     unit target = desired + offset,   offset = controller − reference
//
// so when the reference room reaches the desired temperature, the
// controller's own sensor reads the unit target and it stops calling
// for heat. Example: want 21 °C, reference reads 18 °C, cupboard reads
// 25 °C → offset +7 → the unit is given 28 °C.

namespace virtual_setpoint {

constexpr float UNIT_MIN   = 14.0f;  // unit target range HeatSync writes
constexpr float UNIT_MAX   = 32.0f;
constexpr float QUANTUM    = 0.5f;   // the register's step
constexpr float SMOOTHING  = 0.5f;   // share of the new sample per update
constexpr float SLEW       = 1.0f;   // most the offset moves per update, °C
constexpr float MAX_LIMIT  = 8.0f;   // the setting's upper bound, °C

inline float clampf(float v, float lo, float hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}

// The offset one update moves towards. `sample` is controller − reference
// when both are fresh and the compressor has settled, or 0 when the
// reference has gone stale (fall back to no offset). Smoothed, slew
// limited and clamped to ±maxAbs. A NaN prev starts from 0.
inline float nextOffset(float prev, float sample, float maxAbs) {
    if (std::isnan(prev)) prev = 0.0f;
    if (std::isnan(sample)) return prev;
    maxAbs = clampf(maxAbs, 0.0f, MAX_LIMIT);
    float step = clampf(SMOOTHING * (sample - prev), -SLEW, SLEW);
    // Never stall short of a sample that is within one smoothing step.
    if (std::fabs(sample - prev) <= 0.1f) step = sample - prev;
    return clampf(prev + step, -maxAbs, maxAbs);
}

// What to write to the unit for a desired reference-room temperature.
inline float unitTarget(float desired, float offset) {
    if (std::isnan(offset)) offset = 0.0f;
    float v = clampf(desired + offset, UNIT_MIN, UNIT_MAX);
    return std::round(v / QUANTUM) * QUANTUM;
}

// The desired temperature a unit target stands for (the wired remote
// was turned, or HeatSync booted and found a target already there).
inline float desiredFromUnit(float unit, float offset) {
    if (std::isnan(offset)) offset = 0.0f;
    return std::round((unit - offset) / QUANTUM) * QUANTUM;
}

// Did someone other than HeatSync change the unit's target? True when
// the unit reports a value at least one step away from what we last
// wrote, and our write has had time to echo back.
inline bool changedElsewhere(float reported, float lastWritten,
                             unsigned long msSinceWrite,
                             unsigned long echoMs) {
    if (std::isnan(reported) || std::isnan(lastWritten)) return false;
    if (msSinceWrite < echoMs) return false;
    return std::fabs(reported - lastWritten) >= QUANTUM - 0.01f;
}

// A write the unit never acted on: it still reports what it held before
// the write. Retried rather than mistaken for the wired remote.
inline bool writeWasLost(float reported, float lastWritten, float before) {
    if (std::isnan(reported) || std::isnan(lastWritten) || std::isnan(before)) return false;
    return std::fabs(reported - before) < QUANTUM - 0.01f &&
           std::fabs(lastWritten - before) >= QUANTUM - 0.01f;
}

enum class OffsetStep : uint8_t {
    Ease,             // reference gone: move towards no offset
    Sample,           // measure controller − reference
    Hold,             // compressor running or not settled
    AwaitReference,   // just started, no reading heard yet: keep the offset
};

// What one update should do. A reading missing since start-up isn't stale
// yet, so the offset recovered at boot is kept for the same window a
// reading would have stayed fresh for.
inline OffsetStep offsetStep(bool hasReference, bool settled, bool hasController,
                             unsigned long msSinceStart, unsigned long graceMs) {
    if (!hasReference) return msSinceStart < graceMs ? OffsetStep::AwaitReference : OffsetStep::Ease;
    return (settled && hasController) ? OffsetStep::Sample : OffsetStep::Hold;
}

// When the compressor stopped: 0 while it runs or is unknown. A stop at
// millis() == 0 is stored as 1, since 0 means "not idle".
inline uint32_t idleSince(uint32_t prev, bool idle, uint32_t now) {
    if (!idle) return 0;
    if (prev != 0) return prev;
    return now ? now : 1;
}

// Strict number parse for a reference reading: the whole text must be a
// finite decimal. String::toFloat() returns 0 for "unavailable", which
// would be a believable and very wrong room temperature.
inline bool parseNumber(const char *text, float &out) {
    if (!text) return false;
    while (*text == ' ' || *text == '\t' || *text == '\r' || *text == '\n') ++text;
    if (!*text) return false;
    for (const char *p = text; *p; ++p) {
        char c = *p;
        bool numeric = (c >= '0' && c <= '9') || c == '.' || c == '-' || c == '+' ||
                       c == 'e' || c == 'E';
        bool space = c == ' ' || c == '\t' || c == '\r' || c == '\n';
        if (!numeric && !space) return false;
    }
    char *end = nullptr;
    float v = std::strtof(text, &end);
    if (end == text) return false;
    while (*end == ' ' || *end == '\t' || *end == '\r' || *end == '\n') ++end;
    if (*end || !std::isfinite(v)) return false;
    out = v;
    return true;
}

// A plain MQTT topic that is also safe to print inside the config JSON:
// no wildcards, quotes, backslashes or control characters. Empty is
// allowed, and means "no topic".
inline bool validReferenceTopic(const char *topic) {
    if (!topic) return false;
    for (const char *p = topic; *p; ++p) {
        unsigned char c = (unsigned char)*p;
        if (c < 0x20 || c == 0x7f || c == '+' || c == '#' || c == '"' || c == '\\') return false;
    }
    return true;
}

}   // namespace virtual_setpoint

#endif   // HEATSYNC_HEAT_VIRTUAL_SETPOINT_MATH_H
