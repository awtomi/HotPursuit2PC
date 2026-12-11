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

}  // namespace texup
