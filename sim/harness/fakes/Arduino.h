// Arduino stand-in for the simulator harness. Unlike test/shims/Arduino.h,
// millis() follows the simulation clock (sim::nowMs), and String has the
// few extra members the virtual setpoint module uses.
#ifndef HEATSYNC_SIM_ARDUINO_H
#define HEATSYNC_SIM_ARDUINO_H

#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

namespace sim { inline uint32_t nowMs = 0; }
inline uint32_t millis() { return sim::nowMs; }

// stdout carries the harness protocol, so device logging goes to stderr.
class HostSerial {
public:
    int printf(const char *fmt, ...) {
        va_list ap;
        va_start(ap, fmt);
        int n = std::vfprintf(stderr, fmt, ap);
        va_end(ap);
        return n;
    }
    template <typename T> void print(const T &) {}
    template <typename T> void println(const T &) {}
    void println() {}
};
inline HostSerial Serial;

class String {
public:
    String() = default;
    String(const char *s) : s_(s ? s : "") {}
    String(const std::string &s) : s_(s) {}

    int         length() const { return (int)s_.size(); }
    char        operator[](int i) const { return s_[(size_t)i]; }
    const char *c_str() const { return s_.c_str(); }

    void trim() {
        const char *ws = " \t\r\n";
        size_t a = s_.find_first_not_of(ws);
        if (a == std::string::npos) { s_.clear(); return; }
        size_t b = s_.find_last_not_of(ws);
        s_ = s_.substr(a, b - a + 1);
    }
    float toFloat() const { return std::strtof(s_.c_str(), nullptr); }
    int indexOf(const char *needle) const {
        auto p = s_.find(needle);
        return p == std::string::npos ? -1 : (int)p;
    }

    String &operator+=(const char *s) { if (s) s_.append(s); return *this; }
    String &operator+=(const String &o) { s_.append(o.s_); return *this; }
    friend String operator+(String a, const char *b) { a += b; return a; }
    friend String operator+(String a, const String &b) { a += b; return a; }
    bool operator==(const String &o) const { return s_ == o.s_; }
    bool operator!=(const String &o) const { return s_ != o.s_; }

private:
    std::string s_;
};

#endif
