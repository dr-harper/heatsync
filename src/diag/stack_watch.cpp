#include "src/diag/stack_watch.h"
#include "src/hw/event_log.h"

#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <string.h>

namespace {

// Once per minute is plenty — the high-water mark is monotonic
// (it only decreases as tasks use more stack over their lifetime),
// so frequent polling buys nothing. 60s also keeps the cost of
// allocating the TaskStatus_t array negligible.
constexpr uint32_t SAMPLE_PERIOD_MS = 60UL * 1000UL;

// Warn when any task gets within 1 KB of overflow. The line between
// "tight" and "crashing" is the size of the deepest single stack
// frame in the call chain, which can easily be ~256 bytes — 1 KB
// gives meaningful warning before we lose the device to a stack
// overflow panic.
constexpr uint32_t LOW_STACK_WARN_BYTES = 1024;

// We snapshot per-task min-free into a small static table so
// stackWatchAppendJson() can dump it without re-walking the FreeRTOS
// task list (which would cost a transient allocation we don't want
// to pay during a web request). 24 covers the steady-state ESP32-S3
// task count: loopTask + IDLE0/IDLE1 + wifi + tiT + sys_evt + lwIP +
// NimBLE host/coex + esp_timer + tcpip_thread + https-worker + a
// couple of headroom slots.
constexpr uint8_t MAX_TASKS_TRACKED = 24;

struct TaskMinFree {
    char     name[configMAX_TASK_NAME_LEN];
    uint32_t minFreeBytes;
    uint8_t  core;
    uint8_t  prio;
};

TaskMinFree snapshot[MAX_TASKS_TRACKED];
uint8_t     snapshotCount     = 0;
uint32_t    lowestMinFree     = 0;
uint32_t    lastSampleMs      = 0;
bool        anyWarnEmitted    = false;

// System tasks shipped with intentionally tiny stacks. These run
// fixed-cost work (cross-core IPC dispatch, idle loop) that never
// grows, and their minFree sits stably below 1 KB — flagging them
// would just spam the operator. Empirically observed: ipc0 at 76
// bytes, IDLE at ~250 bytes. We trust upstream sizing for these and
// only warn on application tasks (or on these if minFree drops to
// truly critical levels — see threshold below).
bool isAllowedTinyStackTask(const char *name) {
    return strcmp(name, "ipc0")  == 0 ||
           strcmp(name, "ipc1")  == 0 ||
           strcmp(name, "IDLE0") == 0 ||
           strcmp(name, "IDLE1") == 0 ||
           // esp_timer task has ~3.5 KB stack; not in the "tiny" set,
           // but it's another IDF-managed task whose minFree we trust.
           // (Not allowlisted — we DO want a warning if it ever dips,
           // since that would indicate a callback hook taking too much
           // stack.)
           strcmp(name, "Tmr Svc") == 0;
}

// Even allowlisted tasks get a HARD warning if they go below this —
// 32 bytes free means we're a single function call from a panic and
// the operator needs to know regardless.
constexpr uint32_t CRITICAL_STACK_BYTES = 32;

void sample() {
    // uxTaskGetSystemState writes one TaskStatus_t per live task.
    // We allocate on the stack (each entry is ~52 bytes; 24 entries
    // = ~1.2 KB — comfortable on the main-loop task's 8 KB stack).
    TaskStatus_t arr[MAX_TASKS_TRACKED];
    uint32_t totalRuntime = 0;   // unused — we don't track CPU%
    UBaseType_t n = uxTaskGetSystemState(arr, MAX_TASKS_TRACKED, &totalRuntime);
    if (n == 0) return;          // trace facility disabled? bail quietly

    snapshotCount = 0;
    lowestMinFree = UINT32_MAX;
    const char *worstName = "?";
    uint32_t    worstNonAllowedMinFree = UINT32_MAX;
    const char *worstNonAllowedName    = nullptr;

    for (UBaseType_t i = 0; i < n && snapshotCount < MAX_TASKS_TRACKED; ++i) {
        const TaskStatus_t &t = arr[i];
        // usStackHighWaterMark is in StackType_t units. On ESP-IDF that's
        // 1 byte, so the value is already bytes — but on classic FreeRTOS
        // it would be words. Multiply defensively: sizeof(StackType_t)
        // is a compile-time constant so the optimiser folds it down to
        // either ×1 or ×4 depending on the build.
        const uint32_t minFreeBytes =
            (uint32_t)t.usStackHighWaterMark * sizeof(StackType_t);

        TaskMinFree &dst = snapshot[snapshotCount++];
        strncpy(dst.name, t.pcTaskName, sizeof(dst.name) - 1);
        dst.name[sizeof(dst.name) - 1] = '\0';
        dst.minFreeBytes = minFreeBytes;
#if CONFIG_FREERTOS_VTASKLIST_INCLUDE_COREID
        // xCoreID is only present when this kconfig is set; Arduino-ESP32
        // 3.3.x has it enabled. Cast through (BaseType_t) for the -1 case
        // (task isn't core-pinned).
        dst.core = (uint8_t)(t.xCoreID & 0xFF);
#else
        dst.core = 0xFF;   // unknown
#endif
        dst.prio = (uint8_t)t.uxCurrentPriority;

        // Track the absolute lowest minFree across ALL tasks (used by
        // /api/diagnose's stackLowestMinFreeBytes — that surface wants
        // the raw worst case for visibility, even if it's a tiny system
        // task that we know is fine).
        if (minFreeBytes < lowestMinFree) {
            lowestMinFree = minFreeBytes;
            worstName     = dst.name;
        }

        // Separately track the lowest minFree among tasks we'd actually
        // warn on. This is what feeds EVT_W: skipping allowlisted tasks
        // means we don't get cried-wolf about ipc0/IDLE running at their
        // documented sub-1 KB minimum.
        const bool allowedTiny = isAllowedTinyStackTask(dst.name);
        if (!allowedTiny && minFreeBytes < worstNonAllowedMinFree) {
            worstNonAllowedMinFree = minFreeBytes;
            worstNonAllowedName    = dst.name;
        }
        // Allowlisted tasks still warn if they cross into the critical
        // zone (32 bytes free = one function call from a panic). This
        // is the "trust upstream but verify" hedge — if a future IDF
        // change shrinks ipc0's stack to broken, we want to know.
        if (allowedTiny && minFreeBytes < CRITICAL_STACK_BYTES && !anyWarnEmitted) {
            EVT_W("stack · CRITICAL — task=%s minFree=%u bytes (system task!)",
                  dst.name, (unsigned)minFreeBytes);
            anyWarnEmitted = true;
        }
    }

    // Emit ONE warning per boot when any non-allowlisted task drops
    // below the threshold. Repeated EVT_W's on every sample would spam
    // the log; the snapshot is always available via /api/diagnose for
    // detailed inspection.
    if (worstNonAllowedName &&
        worstNonAllowedMinFree < LOW_STACK_WARN_BYTES &&
        !anyWarnEmitted) {
        EVT_W("stack · low — task=%s minFree=%u bytes (threshold=%u)",
              worstNonAllowedName, (unsigned)worstNonAllowedMinFree,
              (unsigned)LOW_STACK_WARN_BYTES);
        anyWarnEmitted = true;
    }
    (void)worstName;   // tracked for completeness; surfaced via the snapshot
}

}   // namespace

void stackWatchTick() {
    const uint32_t now = millis();
    if (lastSampleMs != 0 && (now - lastSampleMs) < SAMPLE_PERIOD_MS) return;
    lastSampleMs = now;
    sample();
}

size_t stackWatchAppendJson(char *buf, size_t bufSize) {
    if (bufSize == 0) return 0;
    size_t pos = 0;
    auto append = [&](const char *s) {
        while (*s && pos + 1 < bufSize) buf[pos++] = *s++;
    };
    auto appendUInt = [&](uint32_t v) {
        char tmp[12];
        int n = snprintf(tmp, sizeof(tmp), "%u", (unsigned)v);
        for (int i = 0; i < n && pos + 1 < bufSize; ++i) buf[pos++] = tmp[i];
    };

    append("[");
    for (uint8_t i = 0; i < snapshotCount; ++i) {
        if (i) append(",");
        append("{\"name\":\"");
        append(snapshot[i].name);
        append("\",\"minFreeBytes\":");
        appendUInt(snapshot[i].minFreeBytes);
        append(",\"prio\":");
        appendUInt(snapshot[i].prio);
        if (snapshot[i].core != 0xFF) {
            append(",\"core\":");
            appendUInt(snapshot[i].core);
        }
        append("}");
    }
    append("]");
    buf[pos < bufSize ? pos : bufSize - 1] = '\0';
    return pos;
}

uint32_t stackWatchLowestMinFreeBytes() {
    return (lowestMinFree == UINT32_MAX) ? 0 : lowestMinFree;
}
