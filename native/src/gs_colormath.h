// Pure colour math of the GS back end, header-only and dependency-free: COLCLAMP, DIMX dither, the GS blend equation, alpha
// bleeding for texture upscales and premultiplied bilinear filtering. Mirrors the integer maths of gs.cpp (a test pins it).
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace gscolor {

// COLCLAMP: 1 saturates to 0..255, 0 wraps (low 8 bits).
constexpr int ColClamp(int v, bool clamp) { return clamp ? (v < 0 ? 0 : v > 255 ? 255 : v) : (v & 0xFF); }

// DIMX entry for pixel (x, y): index ((y&3)<<2)|(x&3), a 4-bit field whose low 3 bits are a two's complement -4..3 (bit 3 unused).
constexpr int DimxEntry(std::uint64_t dimx, int x, int y) {
  const int i = ((y & 3) << 2) | (x & 3);
  const int v = static_cast<int>((dimx >> (4 * i)) & 7u);
  return v >= 4 ? v - 8 : v;
}

// 8-bit component + dither entry, clamped (the software renderer uses clamp=true) before the cut to 5 bits.
constexpr int Dither16(int c8, int entry, bool clamp) { return ColClamp(c8 + entry, clamp) >> 3; }

// GS alpha blend, one channel: ((A - B) * C >> 7) + D, saturated. A/B/D: 0=Cs 1=Cd 2=zero (3 = zero); C: 0=As 1=Ad 2=FIX (3 = FIX).
constexpr int GsBlendChannel(int A, int B, int C, int D, int fix, int cs, int cd, int as, int ad) {
  const int a = A == 0 ? cs : A == 1 ? cd : 0;
  const int b = B == 0 ? cs : B == 1 ? cd : 0;
  const int d = D == 0 ? cs : D == 1 ? cd : 0;
  const int c = C == 0 ? as : C == 1 ? ad : fix;
  return ColClamp((((a - b) * c) >> 7) + d, true);
}

struct Rgb8 { int r, g, b; };

constexpr Rgb8 BlendRGB(int A, int B, int C, int D, int fix, Rgb8 cs, Rgb8 cd, int as, int ad) {
  return {GsBlendChannel(A, B, C, D, fix, cs.r, cd.r, as, ad), GsBlendChannel(A, B, C, D, fix, cs.g, cd.g, as, ad),
          GsBlendChannel(A, B, C, D, fix, cs.b, cd.b, as, ad)};
}

// Dilates the colour of opaque texels into fully transparent ones (RGBA8, 4 bytes per texel, row-major, no padding): each pass
// gives every texel that has no colour yet the truncated average RGB of its 8-neighbours that had colour in the previous pass.
// Alpha is never written; texels with alpha > 0 are never touched.
inline void AlphaBleed(std::uint8_t* rgba, int w, int h, int passes) {
  if (!rgba || w <= 0 || h <= 0 || passes <= 0) return;
  const std::size_t n = static_cast<std::size_t>(w) * static_cast<std::size_t>(h);
  std::vector<std::uint8_t> valid(n), prevValid, prev;
  for (std::size_t i = 0; i < n; ++i) valid[i] = rgba[i * 4 + 3] > 0 ? 1 : 0;
  for (int pass = 0; pass < passes; ++pass) {
    prevValid = valid;
    prev.assign(rgba, rgba + n * 4);
    bool any = false;
    for (int y = 0; y < h; ++y)
      for (int x = 0; x < w; ++x) {
        const std::size_t i = static_cast<std::size_t>(y) * static_cast<std::size_t>(w) + static_cast<std::size_t>(x);
        if (prevValid[i]) continue;
        int sum[3] = {0, 0, 0}, count = 0;
        for (int dy = -1; dy <= 1; ++dy)
          for (int dx = -1; dx <= 1; ++dx) {
            if (!dx && !dy) continue;
            const int nx = x + dx, ny = y + dy;
            if (nx < 0 || ny < 0 || nx >= w || ny >= h) continue;
            const std::size_t j = static_cast<std::size_t>(ny) * static_cast<std::size_t>(w) + static_cast<std::size_t>(nx);
            if (!prevValid[j]) continue;
            for (int k = 0; k < 3; ++k) sum[k] += prev[j * 4 + static_cast<std::size_t>(k)];
            ++count;
          }
        if (!count) continue;
        for (int k = 0; k < 3; ++k) rgba[i * 4 + static_cast<std::size_t>(k)] = static_cast<std::uint8_t>(sum[k] / count);
        valid[i] = 1;
        any = true;
      }
    if (!any) break;
  }
}

// Bilinear weights from 8-bit fixed-point fx, fy (0..255; the right/bottom texel gets fx/fy of 256): they sum to 65536.
// Every channel is rounded to nearest: (sum + 32768) >> 16.
struct BilinearWeights {
  std::uint32_t tl, tr, bl, br;
};
constexpr BilinearWeights MakeWeights(int fx, int fy) {
  const std::uint32_t x = static_cast<std::uint32_t>(fx < 0 ? 0 : fx > 255 ? 255 : fx);
  const std::uint32_t y = static_cast<std::uint32_t>(fy < 0 ? 0 : fy > 255 ? 255 : fy);
  return {(256 - x) * (256 - y), x * (256 - y), (256 - x) * y, x * y};
}
constexpr std::uint32_t Mix4(std::uint32_t a, std::uint32_t b, std::uint32_t c, std::uint32_t d, const BilinearWeights& w) {
  return (a * w.tl + b * w.tr + c * w.bl + d * w.br + 32768u) >> 16;
}

// Plain per-channel interpolation of four RGBA8 texels (transparent texels drag a dark/gray halo into their neighbours).
inline void BilinearStraight(const std::uint8_t* tl, const std::uint8_t* tr, const std::uint8_t* bl, const std::uint8_t* br, int fx,
                             int fy, std::uint8_t* out) {
  const BilinearWeights w = MakeWeights(fx, fy);
  for (int k = 0; k < 4; ++k) out[k] = static_cast<std::uint8_t>(Mix4(tl[k], tr[k], bl[k], br[k], w));
}

// Premultiplied interpolation: rgb*alpha (rounded, (c*a+127)/255), interpolate all four channels, un-premultiply by the result
// alpha (rounded; alpha 0 -> rgb 0). No halo from transparent texels.
inline void BilinearPremul(const std::uint8_t* tl, const std::uint8_t* tr, const std::uint8_t* bl, const std::uint8_t* br, int fx, int fy,
                           std::uint8_t* out) {
  const BilinearWeights w = MakeWeights(fx, fy);
  const std::uint8_t* t[4] = {tl, tr, bl, br};
  std::uint32_t p[4][3];
  for (int i = 0; i < 4; ++i)
    for (int k = 0; k < 3; ++k) p[i][k] = (static_cast<std::uint32_t>(t[i][k]) * t[i][3] + 127u) / 255u;
  const std::uint32_t a = Mix4(tl[3], tr[3], bl[3], br[3], w);
  for (int k = 0; k < 3; ++k) {
    const std::uint32_t m = Mix4(p[0][k], p[1][k], p[2][k], p[3][k], w);
    out[k] = a == 0 ? 0 : static_cast<std::uint8_t>(std::min<std::uint32_t>(255u, (m * 255u + a / 2) / a));
  }
  out[3] = static_cast<std::uint8_t>(a);
}

}  // namespace gscolor
