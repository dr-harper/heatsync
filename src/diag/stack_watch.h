#ifndef DIAG_STACK_WATCH_H
#define DIAG_STACK_WATCH_H

#include <Arduino.h>

// Per-task stack high-water-mark sampler — runs once a minute, walks
// the FreeRTOS task list, captures the smallest free-stack value
// across all tasks. Logs an EVT_W when any task's free stack drops
// below LOW_STACK_BYTES (1 KB).
//
// The high-water mark is the minimum free-stack value seen since the
// task was created — it's the gold-standard "did this task come close
// to overflowing?" metric. ESP-IDF's `uxTaskGetSystemState()` returns
// it per-task in bytes (the doc says "in StackType_t units"; on
// ESP-IDF StackType_t is uint8_t so the number is already bytes).
//
// Why this matters: before today we had zero visibility into how
// close any task was to overflow. The https-worker just got a 12 KB
// stack sized for the OTA install path — that might be wasteful for
// the carbon/weather paths but we couldn't measure. After one
// production run with this sampler we'll know.
//
// Call stackWatchTick() once per main-loop iteration. The function
// is internally rate-limited; it only does real work once per minute.

void stackWatchTick();

// Snapshot for /api/diagnose. Returns a JSON fragment like:
//   "stacks":[{"name":"loopTask","minFreeBytes":4096,"core":1},...]
// Caller writes the surrounding object. Up to MAX_TASKS_TRACKED tasks.
//
// Returns number of bytes written (excluding trailing null).
size_t stackWatchAppendJson(char *buf, size_t bufSize);

// Lowest minFree across all tasks at the last sample. 0 if no sample
// has been taken yet. Used by the existing /api/status surface.
uint32_t stackWatchLowestMinFreeBytes();

#endif // DIAG_STACK_WATCH_H
