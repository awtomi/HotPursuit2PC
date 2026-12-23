// Packing of a GPU target's pixel into the raw value GS local memory stores for a colour format (colour read-back of GPU targets,
// ADR 0014 follow-up). The GPU read-back delivers one GS pixel as r | g << 8 | b << 16 | a << 24 with a in GS units (0..128).
#pragma once
#include <cmath>
#include <cstdint>

namespace colorpack {

// Alpha of a GPU target (ADR 0043): normal targets keep a / 128 saturated (0x80 = 1.0, DEST_ALPHA's scale), wide-alpha targets keep
// a / 255 (the whole byte, for a draw that reads alpha as a palette index). These mirror the shader's write and the read-back's decode.
inline float AlphaStored(std::uint32_t raw, bool wide) {
  const float a = wide ? static_cast<float>(raw) / 255.0f : static_cast<float>(raw) / 128.0f;
  return a < 0.0f ? 0.0f : (a > 1.0f ? 1.0f : a);
}
inline std::uint32_t AlphaRaw(float stored, bool wide) {
  const float v = std::floor(stored * (wide ? 255.0f : 128.0f) + 0.5f);
  return v > 255.0f ? 255u : static_cast<std::uint32_t>(v);
}

// psm: 0x00 CT32, 0x01 CT24 (alpha not stored), 0x02 / 0x0A CT16 / CT16S (5-5-5-1: alpha bit set from a >= 64; wide: a >= 128).
inline std::uint32_t Pack(std::uint32_t psm, std::uint32_t rgba, bool wide = false) {
  const std::uint32_t r = rgba & 0xFF, g = (rgba >> 8) & 0xFF, b = (rgba >> 16) & 0xFF, a = (rgba >> 24) & 0xFF;
  switch (psm) {
    case 0x00: return rgba;
    case 0x01: return rgba & 0x00FFFFFFu;
    case 0x02:
    case 0x0A: return (r >> 3) | ((g >> 3) << 5) | ((b >> 3) << 10) | ((a >= (wide ? 128u : 64u) ? 1u : 0u) << 15);
    default: return rgba;
  }
}

// FRAME.FBMSK as a mask over the raw value memory stores. The register always masks an 8-8-8-8 pixel; a 16-bit buffer keeps bits
// 3-7, 11-15, 19-23 and 31 of it. (The game's copies through 16-bit views rely on it: 0x3FFF there leaves exactly the byte that is
// the alpha of the 32-bit pixel, 0x7FFF its upper seven bits.)
constexpr std::uint32_t FrameMask(std::uint32_t psm, std::uint32_t fbmsk) {
  if (psm != 0x02 && psm != 0x0A) return fbmsk;
  return ((fbmsk >> 3) & 0x1F) | (((fbmsk >> 11) & 0x1F) << 5) | (((fbmsk >> 19) & 0x1F) << 10) | (((fbmsk >> 31) & 1) << 15);
}

}  // namespace colorpack
