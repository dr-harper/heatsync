// Energy page renderer (ADR-009 phase 5c).
//
// Headline: instant kW (the most-active metric — varies as the
// compressor cycles). Today's £ below. Bottom row: current carbon
// intensity + current tariff slot rate.

#pragma once

#include <stdint.h>

namespace display {
namespace energy {

uint32_t contentHash();
void     render();

} // namespace energy
} // namespace display
