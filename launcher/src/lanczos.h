// Alpha-aware Lanczos3 upscaler for the launcher's local branding artwork (pure, header-only, no allocation outside the result).
// RGBA8 straight alpha in, RGBA8 straight alpha out. The resample runs on premultiplied colour (a transparent texel's hidden colour
// never leaks into its neighbours), then un-premultiplies; results are clamped to 0..255 and colour to alpha, so the filter's
// negative lobes cannot overshoot. Constant images come back constant. Colour of fully transparent output texels is bled from
// the visible ones (gscolor::AlphaBleed) so a later bilinear filter finds no dark fringe.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "gs_colormath.h"

namespace hp2lanczos {

inline double Kernel(double x) {  // Lanczos, a = 3
  constexpr double kPi = 3.14159265358979323846;
  x = std::fabs(x);
  if (x < 1e-9) return 1.0;
  if (x >= 3.0) return 0.0;
  return 3.0 * std::sin(kPi * x) * std::sin(kPi * x / 3.0) / (kPi * kPi * x * x);
}

namespace detail {
struct Tap {
  int first = 0;
  std::vector<float> w;  // normalised, 6 taps
};
// For every output coordinate: the 6 source taps (edge-clamped) and their weights, summing to 1.
inline std::vector<Tap> Taps(int in, int out) {
  std::vector<Tap> t(static_cast<std::size_t>(out));
  const double scale = static_cast<double>(in) / out;
  for (int o = 0; o < out; ++o) {
    const double c = (o + 0.5) * scale - 0.5;
    const int f = static_cast<int>(std::floor(c)) - 2;
    Tap& k = t[static_cast<std::size_t>(o)];
    k.first = f;
    k.w.resize(6);
    double sum = 0;
    for (int i = 0; i < 6; ++i) {
      const double w = Kernel(c - (f + i));
      k.w[static_cast<std::size_t>(i)] = static_cast<float>(w);
      sum += w;
    }
    for (float& w : k.w) w = static_cast<float>(w / sum);
  }
  return t;
}
inline int Clamp(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }
}  // namespace detail

// `rgba` is w*h*4 bytes. Returns (w*factor)*(h*factor)*4 bytes; empty for an empty input or factor < 1.
inline std::vector<std::uint8_t> Upscale(const std::vector<std::uint8_t>& rgba, int w, int h, int factor) {
  if (w <= 0 || h <= 0 || factor < 1 || rgba.size() < static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4) return {};
  const int ow = w * factor, oh = h * factor;
  const std::vector<detail::Tap> tx = detail::Taps(w, ow), ty = detail::Taps(h, oh);
  // Premultiplied float source, 4 channels (r*a, g*a, b*a, a in 0..1).
  std::vector<float> src(static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4);
  for (std::size_t i = 0; i < static_cast<std::size_t>(w) * static_cast<std::size_t>(h); ++i) {
    const float a = rgba[i * 4 + 3] / 255.0f;
    for (std::size_t c = 0; c < 3; ++c) src[i * 4 + c] = rgba[i * 4 + c] / 255.0f * a;
    src[i * 4 + 3] = a;
  }
  // Horizontal pass: h rows of ow texels.
  std::vector<float> mid(static_cast<std::size_t>(ow) * static_cast<std::size_t>(h) * 4);
  for (int y = 0; y < h; ++y)
    for (int x = 0; x < ow; ++x) {
      const detail::Tap& k = tx[static_cast<std::size_t>(x)];
      float acc[4] = {0, 0, 0, 0};
      for (int i = 0; i < 6; ++i) {
        const int sx = detail::Clamp(k.first + i, 0, w - 1);
        const float* p = &src[(static_cast<std::size_t>(y) * static_cast<std::size_t>(w) + static_cast<std::size_t>(sx)) * 4];
        const float wt = k.w[static_cast<std::size_t>(i)];
        for (int c = 0; c < 4; ++c) acc[c] += p[c] * wt;
      }
      float* d = &mid[(static_cast<std::size_t>(y) * static_cast<std::size_t>(ow) + static_cast<std::size_t>(x)) * 4];
      for (int c = 0; c < 4; ++c) d[c] = acc[c];
    }
  // Vertical pass, un-premultiply, clamp.
  std::vector<std::uint8_t> out(static_cast<std::size_t>(ow) * static_cast<std::size_t>(oh) * 4);
  for (int y = 0; y < oh; ++y) {
    const detail::Tap& k = ty[static_cast<std::size_t>(y)];
    for (int x = 0; x < ow; ++x) {
      float acc[4] = {0, 0, 0, 0};
      for (int i = 0; i < 6; ++i) {
        const int sy = detail::Clamp(k.first + i, 0, h - 1);
        const float* p = &mid[(static_cast<std::size_t>(sy) * static_cast<std::size_t>(ow) + static_cast<std::size_t>(x)) * 4];
        const float wt = k.w[static_cast<std::size_t>(i)];
        for (int c = 0; c < 4; ++c) acc[c] += p[c] * wt;
      }
      const float a = std::clamp(acc[3], 0.0f, 1.0f);
      std::uint8_t* d = &out[(static_cast<std::size_t>(y) * static_cast<std::size_t>(ow) + static_cast<std::size_t>(x)) * 4];
      d[3] = static_cast<std::uint8_t>(std::lround(a * 255.0f));
      for (int c = 0; c < 3; ++c) {
        const float v = a > 1e-6f ? std::clamp(acc[c], 0.0f, a) / a : 0.0f;  // premultiplied colour never exceeds alpha
        d[c] = static_cast<std::uint8_t>(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f));
      }
    }
  }
  gscolor::AlphaBleed(out.data(), ow, oh, 4);
  return out;
}

}  // namespace hp2lanczos
