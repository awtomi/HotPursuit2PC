// Packing of a GPU target's pixel into the raw value GS local memory stores for a colour format (colour read-back of GPU targets,
// ADR 0014 follow-up). The GPU read-back delivers one GS pixel as r | g << 8 | b << 16 | a << 24 with a in GS units (0..128).
#pragma once
#include <cstdint>

namespace colorpack {

// psm: 0x00 CT32, 0x01 CT24 (alpha not stored), 0x02 / 0x0A CT16 / CT16S (5-5-5-1: alpha bit set from a >= 64).
inline std::uint32_t Pack(std::uint32_t psm, std::uint32_t rgba) {
  const std::uint32_t r = rgba & 0xFF, g = (rgba >> 8) & 0xFF, b = (rgba >> 16) & 0xFF, a = (rgba >> 24) & 0xFF;
  switch (psm) {
    case 0x00: return rgba;
    case 0x01: return rgba & 0x00FFFFFFu;
    case 0x02:
    case 0x0A: return (r >> 3) | ((g >> 3) << 5) | ((b >> 3) << 10) | ((a >= 64 ? 1u : 0u) << 15);
    default: return rgba;
  }
}

}  // namespace colorpack
