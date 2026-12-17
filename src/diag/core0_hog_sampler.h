#pragma once
// Periodic sampler that records WHICH task is RUNNING on core 0 every
// 200 ms. The sampler itself runs as a high-priority task pinned to
// CORE 1 so it survives even if a core-0 task is hogging the CPU.
// Output goes directly via Serial.printf (one line every ~5 s by
// default, showing the last ~25 samples) — the goal is that just
// before a TWDT panic fires, the serial log contains a clear trail
// showing which task was sat in eRunning state on core 0.
//
// Costs:
//   • ~3 KB stack for the sampler task
//   • ~10 µs per sample (FreeRTOS task-status snapshot)
//   • ~200 bytes/s of serial bandwidth at 5 s reporting cadence
//
// Disposable: delete the .h, .cpp, and the call from setup() once
// we've narrowed down the hog.
namespace core0HogSampler {
    void start();
}
