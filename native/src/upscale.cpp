// Classic image upscaling for texture packs (ADR 0018). See upscale.h.
#include "upscale.h"

#include <algorithm>
#include <cmath>

namespace texup {
namespace {

constexpr int kLobes = 3;
constexpr int kChannels = 7;  // b*a, g*a, r*a, a, then b, g, r straight

double Lanczos(double x) {
  if (x == 0) return 1;
  if (std::abs(x) >= kLobes) return 0;
  const double px = 3.14159265358979323846 * x;
  return kLobes * std::sin(px) * std::sin(px / kLobes) / (px * px);
}

// One direction: `count` lines of `n` samples (stride `step` between samples, `lineStep` between lines) to n * scale.
void Pass(const std::vector<float>& in, std::vector<float>& out, int n, int count, int scale, bool horizontal) {
  const int m = n * scale;
  std::vector<std::vector<float>> weights(static_cast<std::size_t>(m));
  std::vector<int> first(static_cast<std::size_t>(m));
  for (int o = 0; o < m; ++o) {  // output o's centre in input coordinates
    const double c = (o + 0.5) / scale - 0.5;
    const int i0 = static_cast<int>(std::floor(c)) - kLobes + 1;
    double sum = 0;
    std::vector<float>& w = weights[static_cast<std::size_t>(o)];
    for (int i = i0; i < i0 + 2 * kLobes; ++i) {
      const double v = Lanczos(c - i);
      w.push_back(static_cast<float>(v));
      sum += v;
    }
    for (float& v : w) v = static_cast<float>(v / sum);
    first[static_cast<std::size_t>(o)] = i0;
  }
  out.assign(static_cast<std::size_t>(m) * count * kChannels, 0.0f);
  for (int line = 0; line < count; ++line)
    for (int o = 0; o < m; ++o) {
      float acc[kChannels] = {};
      const std::vector<float>& w = weights[static_cast<std::size_t>(o)];
      for (std::size_t k = 0; k < w.size(); ++k) {
        const int i = std::clamp(first[static_cast<std::size_t>(o)] + static_cast<int>(k), 0, n - 1);
        const std::size_t at = horizontal ? (static_cast<std::size_t>(line) * n + i) : (static_cast<std::size_t>(i) * count + line);
        for (int ch = 0; ch < kChannels; ++ch) acc[ch] += w[k] * in[at * kChannels + ch];
      }
      const std::size_t to = horizontal ? (static_cast<std::size_t>(line) * m + o) : (static_cast<std::size_t>(o) * count + line);
      for (int ch = 0; ch < kChannels; ++ch) out[to * kChannels + ch] = acc[ch];
    }
}

}  // namespace

std::vector<std::uint32_t> Upscale(const std::vector<std::uint32_t>& bgra, std::uint32_t w, std::uint32_t h, std::uint32_t scale, Filter filter) {
  const std::size_t ow = static_cast<std::size_t>(w) * scale, oh = static_cast<std::size_t>(h) * scale;
  std::vector<std::uint32_t> out(ow * oh);
  if (filter == Filter::Nearest || scale == 1) {
    for (std::size_t y = 0; y < oh; ++y)
      for (std::size_t x = 0; x < ow; ++x) out[y * ow + x] = bgra[(y / scale) * w + x / scale];
    return out;
  }
  std::vector<float> a(static_cast<std::size_t>(w) * h * kChannels), b;
  for (std::size_t i = 0; i < static_cast<std::size_t>(w) * h; ++i) {
    const std::uint32_t v = bgra[i];
    const float al = static_cast<float>(v >> 24) / 255.0f;
    for (int ch = 0; ch < 3; ++ch) {
      const float c = static_cast<float>((v >> (ch * 8)) & 0xFF);
      a[i * kChannels + ch] = c * al;
      a[i * kChannels + 4 + ch] = c;
    }
    a[i * kChannels + 3] = al;
  }
  Pass(a, b, static_cast<int>(w), static_cast<int>(h), static_cast<int>(scale), true);    // (w * scale) x h, rows
  Pass(b, a, static_cast<int>(h), static_cast<int>(ow), static_cast<int>(scale), false);  // columns of the result
  for (std::size_t i = 0; i < ow * oh; ++i) {
    const float* p = &a[i * kChannels];
    const float al = std::clamp(p[3], 0.0f, 1.0f);
    std::uint32_t v = static_cast<std::uint32_t>(std::lround(al * 255.0f)) << 24;
    for (int ch = 0; ch < 3; ++ch) {
      const float c = al >= 1.0f / 255.0f ? p[ch] / al : p[4 + ch];
      v |= static_cast<std::uint32_t>(std::clamp(std::lround(c), 0L, 255L)) << (ch * 8);
    }
    out[i] = v;
  }
  return out;
}

void Mark(std::vector<std::uint32_t>& bgra, std::uint32_t w, std::uint32_t h, std::uint32_t thickness) {
  for (std::uint32_t y = 0; y < h; ++y)
    for (std::uint32_t x = 0; x < w; ++x)
      if (x < thickness || y < thickness || x + thickness >= w || y + thickness >= h) bgra[static_cast<std::size_t>(y) * w + x] = 0xFFFF00FFu;
}

}  // namespace texup
