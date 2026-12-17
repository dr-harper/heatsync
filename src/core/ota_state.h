// OTA-in-progress flag. Set by /update + the updater task while
// firmware bytes are being received / written / verified. Read by
// hot heap allocators (HA publishField, MQTT burst-publish, bus
// state-change handlers) so they bail out and stop creating churn
// during the OTA window.
//
// Why: an OTA upload streams ~2 MB of firmware through the WebServer,
// allocating lwIP pbufs + Update.write() internal buffers. If the
// rest of the system keeps publishing MQTT, parsing bus frames, and
// spinning sensors at the same time, the heap can't keep up — we've
// observed multiple OTA-mid-flash crashes on a heap-pressure device.
//
// Pausing non-essential publishers gives the OTA window the heap
// headroom it needs to complete reliably. Bus reads continue (we
// still want to track state internally), they just don't get
// republished to MQTT until the OTA finishes (or reboots — success
// path takes that branch).

#pragma once

namespace ota_state {

// True while a firmware upload is being processed. Volatile so the
// publishField path on Core 1 sees writes from the WebServer handler
// without explicit synchronisation (single byte, atomic on Xtensa).
extern volatile bool g_inProgress;

inline bool inProgress() { return g_inProgress; }

// RAII guard for the upload handler. Sets the flag in the ctor,
// clears it in the dtor — so even on early-return / exception
// paths we never leave the device permanently quiesced.
struct Scope {
    Scope()  { g_inProgress = true; }
    ~Scope() { g_inProgress = false; }
};

}   // namespace ota_state
