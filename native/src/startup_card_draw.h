// Drawing of the startup controls card (ADR 0037 C): the card is rendered ONCE with GDI+ at its real pixel size (never scaled by the GPU),
// into its own premultiplied BGRA buffer; the presenter draws it as a second layer and animates opacity / position only.
#pragma once
#include <cstdint>
#include <vector>

#include "controls.h"
#include "input_glyphs.h"
#include "startup_card.h"

namespace startupcard {

struct Image {
  std::vector<std::uint32_t> pixels;  // premultiplied BGRA, w x h
  int w = 0, h = 0;
};

// The card's height in design px (the 1280x720 space of the overlay; the width is kCardW).
float DesignHeight();

// Draws the card for `device` with the bindings of `cfg` into `out` at the size of `place` (place.w x place.h pixels).
bool Render(const Placement& place, glyphs::Device device, const ctl::Config& cfg, Image& out);

}  // namespace startupcard
