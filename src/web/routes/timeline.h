#ifndef ROUTES_TIMELINE_H
#define ROUTES_TIMELINE_H

#include <WebServer.h>

namespace routes::timeline {

// Registers GET /api/defrost/stats and GET /api/timeline. Both derive
// from the PSRAM state-event ring (src/diag/state_timeline.{h,cpp}):
//   • /api/defrost/stats  — aggregated today/week counts + last-event
//     age, consumed by the dashboard "Today's defrosts" card.
//   • /api/timeline       — JSONL stream of raw state events, consumed
//     by the /trends page for overlay markers.
void registerRoutes(WebServer &server);

}   // namespace routes::timeline

#endif   // ROUTES_TIMELINE_H
