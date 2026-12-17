// Host-build shim for <Arduino.h>.
//
// Pure-logic modules in src/core, src/dhw, src/heat, src/energy, src/util
// pull in config.h, which (by Arduino-sketch convention) includes
// <Arduino.h>. On the ESP32 build path that header comes from the
// arduino-esp32 core. On the host build path (CI + local g++) there is
// no such header — so this shim takes its place.
//
// Anything the host tests actually call must NOT be stubbed here without
// thought — if a shim needs to fake hardware (millis(), Serial), that's
// a sign the module isn't truly pure and should be split, not papered
// over. The `String` class is the one exception: it's Arduino's standard
// string type, has nothing to do with hardware, and pulling it in lets
// us test the string-parsing modules (json_scan, etc.) without changing
// production code. The wrapper below mirrors the subset of Arduino's
// String API those modules actually use, semantics-matched (not just
// "close enough" — see the comments on substring/indexOf for the
// gotchas).

#ifndef HEATSYNC_TEST_SHIM_ARDUINO_H
#define HEATSYNC_TEST_SHIM_ARDUINO_H

#include <cstdint>
#include <cstring>
#include <cstdlib>
#include <cstdio>
#include <cstdarg>
#include <string>

// Hardware-API stubs — added when test_frame_rewriter needed
// protocol_nasa.cpp host-side. protocol_nasa.cpp uses millis() (timeouts
// on outgoing-packet retry) and the LOG[E/W/I/...] macros which route to
// Serial.printf via compat.h. Both are fine to stub for tests: the
// rewriter tests don't exercise the timeout path, and any LOG output is
// just diagnostic noise that gets dropped to stdout. If a test ever
// needs *real* millis()-driven behaviour, that's a sign the module
// should be split, not papered over.
inline uint32_t millis() {
    return 0;
}

class HostSerialStub {
public:
    int printf(const char *fmt, ...) {
        va_list ap;
        va_start(ap, fmt);
        int n = std::vprintf(fmt, ap);
        va_end(ap);
        return n;
    }
    template <typename T> void print(const T &) {}
    template <typename T> void println(const T &) { std::printf("\n"); }
    void println() { std::printf("\n"); }
};
inline HostSerialStub Serial;

class String {
public:
    String() = default;
    String(const char *s) : s_(s ? s : "") {}
    String(const std::string &s) : s_(s) {}

    // No-op on the host (std::string grows on demand); kept so callers
    // that pre-size their buffers compile unchanged.
    void reserve(size_t) {}

    String &operator=(const char *s) { s_.assign(s ? s : ""); return *this; }
    String &operator+=(const char *s) { if (s) s_.append(s); return *this; }
    String &operator+=(const String &o) { s_.append(o.s_); return *this; }

    int    length() const { return (int)s_.size(); }
    char   operator[](int i) const { return s_[(size_t)i]; }
    const char *c_str() const { return s_.c_str(); }

    // Arduino's indexOf returns -1 on miss. std::string::find returns
    // npos — translate.
    int indexOf(const String &needle, int from = 0) const {
        auto p = s_.find(needle.s_, (size_t)from);
        return p == std::string::npos ? -1 : (int)p;
    }
    int indexOf(char ch, int from = 0) const {
        auto p = s_.find(ch, (size_t)from);
        return p == std::string::npos ? -1 : (int)p;
    }

    // Arduino's substring(start, end) returns chars [start, end) — the
    // SECOND arg is end-exclusive, not a count. std::string::substr takes
    // (start, count). Easy to get wrong; bug class lives forever.
    String substring(int start, int end) const {
        if (start < 0) start = 0;
        if (end   < start) end = start;
        if (end   > (int)s_.size()) end = (int)s_.size();
        return String(s_.substr((size_t)start, (size_t)(end - start)));
    }

    // Arduino's toDouble / toInt return 0 on parse failure (no throw).
    // Mirror that behaviour rather than std::stod's "throws on bad input."
    double toDouble() const {
        char *endp = nullptr;
        double v = std::strtod(s_.c_str(), &endp);
        return endp == s_.c_str() ? 0.0 : v;
    }
    long toInt() const {
        char *endp = nullptr;
        long v = std::strtol(s_.c_str(), &endp, 10);
        return endp == s_.c_str() ? 0 : v;
    }

    bool operator==(const char *rhs) const { return s_ == (rhs ? rhs : ""); }
    bool operator==(const String &rhs) const { return s_ == rhs.s_; }

private:
    std::string s_;
};

#endif   // HEATSYNC_TEST_SHIM_ARDUINO_H
