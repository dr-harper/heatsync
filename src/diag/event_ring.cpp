#include "src/diag/event_ring.h"
#include "src/diag/psram_ring.h"

#include <Arduino.h>
#include <string.h>

namespace eventRing {

namespace {

constexpr size_t CAPACITY = 8192;

PsramRing<Record> s_ring;
bool s_initOk = false;

}  // namespace

bool setup() {
    s_initOk = s_ring.init(CAPACITY);
    return s_initOk;
}

void capture(uint8_t level, uint32_t tsMs, const char *msg) {
    if (!s_initOk) return;
    Record r{};
    r.timestampMs = tsMs;
    r.level       = level;
    strncpy(r.msg, msg, sizeof(r.msg) - 1);
    r.msg[sizeof(r.msg) - 1] = 0;
    s_ring.push(r);
}

size_t snapshot(Record *out, size_t maxN) {
    if (!s_initOk) return 0;
    return s_ring.snapshot(out, maxN);
}

size_t recordCount() {
    return s_ring.count();
}

size_t bytesAllocated() {
    return s_ring.bytesAllocated();
}

}  // namespace eventRing
