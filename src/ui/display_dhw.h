// DHW (hot water) page renderer (ADR-009 phase 5c).
//
// Headline: tank temperature (the "is there hot water?" signal).
// Mode badge below, colour-coded. Secondary line: target temp +
// next scheduler window. Status pixels in top-right per the
// shared visual rules.

#pragma once

#include <stdint.h>

namespace display {
namespace dhw {

uint32_t contentHash();
void     render();

} // namespace dhw
} // namespace display
