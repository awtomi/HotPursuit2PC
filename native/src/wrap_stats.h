// Wrap-seam statistics of a texture (pure, header only): shared by the game's seamless-wrap fix (texture_pack.cpp) and the
// upscale classifier (upscale_class.cpp, "is this a tiler").
#pragma once
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace texup {

// Mean RGB-sum step across the wrap (first vs last texel of each line) and inside (first two / last two), along one axis.
// Fewer than 4 texels on the axis: both 0.
inline void WrapStats(const std::uint32_t* p, std::uint32_t w, std::uint32_t h, bool xAxis, double& wrap, double& inner) {
  const std::uint32_t n = xAxis ? w : h, lines = xAxis ? h : w;
  wrap = inner = 0;
  if (n < 4 || !lines) return;
  const auto at = [&](std::uint32_t line, std::uint32_t i) {
    return p[xAxis ? static_cast<std::size_t>(line) * w + i : static_cast<std::size_t>(i) * w + line];
  };
  const auto diff = [](std::uint32_t a, std::uint32_t b) {
    double d = 0;
    for (int c = 0; c < 3; ++c) d += std::fabs(static_cast<double>((a >> (c * 8)) & 0xFF) - static_cast<double>((b >> (c * 8)) & 0xFF));
    return d;
  };
  for (std::uint32_t j = 0; j < lines; ++j) {
    wrap += diff(at(j, 0), at(j, n - 1));
    inner += (diff(at(j, 0), at(j, 1)) + diff(at(j, n - 2), at(j, n - 1))) * 0.5;
  }
  wrap /= lines;
  inner /= lines;
}

// Whether cut-out art goes on across the wrap too, along one axis: the mean alpha step between the first and the last texel of each
// line, counted where one of the two is fully transparent, is no more than twice the step inside (as WrapStats) plus 4 (GS units,
// 128 = opaque). A picture whose art touches one edge only (the speedometer's face: solid at the right, empty at the left) is no
// tiling texture, however alike the colours of its two edges are. Always true for a texture without fully transparent texels (a
// translucent tiling one, ice, keeps tiling). Fewer than 4 texels on the axis: true.
inline bool AlphaWraps(const std::uint32_t* p, std::uint32_t w, std::uint32_t h, bool xAxis) {
  const std::uint32_t n = xAxis ? w : h, lines = xAxis ? h : w;
  if (n < 4 || !lines) return true;
  const auto alpha = [&](std::uint32_t line, std::uint32_t i) {
    return static_cast<double>(p[xAxis ? static_cast<std::size_t>(line) * w + i : static_cast<std::size_t>(i) * w + line] >> 24);
  };
  double wrap = 0, inner = 0;
  for (std::uint32_t j = 0; j < lines; ++j) {
    const double first = alpha(j, 0), last = alpha(j, n - 1);
    if (first == 0 || last == 0) wrap += std::fabs(first - last);
    inner += (std::fabs(alpha(j, 0) - alpha(j, 1)) + std::fabs(alpha(j, n - 2) - alpha(j, n - 1))) * 0.5;
  }
  return wrap <= 2.0 * inner + 4.0 * lines;
}

// A line whose art ends at the wrap: one of its two edge texels is fully transparent, the other at least half opaque (GS units,
// 128 = opaque). SeamlessWrap leaves such a line alone, also on an axis AlphaWraps passes as a whole (noisy leaves pass its mean).
inline bool CutAcrossWrap(std::uint32_t first, std::uint32_t last) {
  const std::uint32_t a = first >> 24, b = last >> 24;
  return (a == 0 && b >= 64) || (b == 0 && a >= 64);
}

}  // namespace texup
