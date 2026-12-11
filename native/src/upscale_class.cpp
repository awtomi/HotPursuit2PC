#include "upscale_class.h"

#include "upscale.h"
#include "wrap_stats.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <vector>

namespace texup {

namespace {
int Ch(std::uint32_t v, int c) { return static_cast<int>((v >> (c * 8)) & 0xFF); }  // c: 0 = B, 1 = G, 2 = R (straight BGRA)
}  // namespace

ClassStats ComputeClassStats(const std::vector<std::uint32_t>& bgra, std::uint32_t w, std::uint32_t h) {
  ClassStats s;
  s.w = w;
  s.h = h;
  if (!w || !h || bgra.size() < static_cast<std::size_t>(w) * h) return s;
  KindStats ks;
  Classify(bgra, w, h, &ks);
  s.equalNeighbours = ks.equalNeighbours;
  s.transparent = ks.transparent;
  s.partial = ks.partial;
  s.glyph = IsGlyph(bgra, w, h);
  s.fewColour = IsFewColourFlat(bgra, w, h);

  std::vector<std::uint8_t> seen(4096, 0);
  double nVis = 0, sat = 0, lum = 0, lum2 = 0, green = 0;
  for (std::size_t i = 0; i < static_cast<std::size_t>(w) * h; ++i) {
    const std::uint32_t v = bgra[i];
    if ((v >> 24) < 16) continue;
    const int b = Ch(v, 0), g = Ch(v, 1), r = Ch(v, 2);
    seen[static_cast<std::size_t>(((r >> 4) << 8) | ((g >> 4) << 4) | (b >> 4))] = 1;
    const int mx = std::max({r, g, b}), mn = std::min({r, g, b});
    sat += mx ? static_cast<double>(mx - mn) / mx : 0.0;
    const double l = 0.299 * r + 0.587 * g + 0.114 * b;
    lum += l;
    lum2 += l * l;
    green += g > std::max(r, b) + 8 ? 1.0 : 0.0;
    nVis += 1.0;
  }
  s.colours = static_cast<int>(std::count(seen.begin(), seen.end(), static_cast<std::uint8_t>(1)));
  if (nVis > 0) {
    s.satMean = sat / nVis;
    s.lumMean = lum / nVis;
    s.lumStd = std::sqrt(std::max(0.0, lum2 / nVis - s.lumMean * s.lumMean));
    s.greenShare = green / nVis;
  }

  // neighbour steps over fully visible pairs
  double pairs = 0, edges = 0, gx = 0, gxPairs = 0;
  const auto sum = [](std::uint32_t v) { return Ch(v, 0) + Ch(v, 1) + Ch(v, 2); };
  const auto luma = [](std::uint32_t v) { return 0.299 * Ch(v, 2) + 0.587 * Ch(v, 1) + 0.114 * Ch(v, 0); };
  for (std::uint32_t y = 0; y < h; ++y)
    for (std::uint32_t x = 0; x < w; ++x) {
      const std::uint32_t v = bgra[static_cast<std::size_t>(y) * w + x];
      if ((v >> 24) < 16) continue;
      if (x + 1 < w) {
        const std::uint32_t o = bgra[static_cast<std::size_t>(y) * w + x + 1];
        if ((o >> 24) >= 16) {
          pairs += 1;
          edges += std::abs(sum(v) - sum(o)) >= 60 ? 1.0 : 0.0;
          gx += std::fabs(luma(v) - luma(o));
          gxPairs += 1;
        }
      }
      if (y + 1 < h) {
        const std::uint32_t o = bgra[static_cast<std::size_t>(y + 1) * w + x];
        if ((o >> 24) >= 16) {
          pairs += 1;
          edges += std::abs(sum(v) - sum(o)) >= 60 ? 1.0 : 0.0;
        }
      }
    }
  s.edgeDensity = pairs > 0 ? edges / pairs : 0;
  s.gradX = gxPairs > 0 ? gx / gxPairs : 0;

  double wrap, inner;
  WrapStats(bgra.data(), w, h, true, wrap, inner);
  s.wrapX = wrap / std::max(inner, 1.0);
  WrapStats(bgra.data(), w, h, false, wrap, inner);
  s.wrapY = wrap / std::max(inner, 1.0);
  return s;
}

Choice PickModelFromStats(const ClassStats& s) {
  // 2. glyph: the CPU vector filters, no model
  if (s.glyph) return {Model::Std, "cpu-art", true};
  // 3. soft-alpha sprites (smoke, glows) and smooth gradients (sky, fog): the built-in filter
  if (s.partial >= kSoftAlphaPartial && s.lumMean >= kSoftLumMin && s.lumStd < kSoftLumStdMax && s.edgeDensity < kSoftEdgeMax)
    return {Model::Lanczos, "soft-alpha", false};
  if (s.colours >= kSmoothColoursMin && s.gradX < kSmoothGradMax && s.edgeDensity < kSmoothEdgeMax) return {Model::Lanczos, "sky", false};
  // 4. Nomos: vegetation, tree-shadow masks, asphalt, car paint (before the few-colour gate: dark road and leaf textures have few colours too)
  if ((s.greenShare >= kVegGreenMin && s.partial >= kVegPartialMin) ||
      (s.transparent >= kVegTransLo && s.transparent <= kVegTransHi && s.greenShare > kVegGreenAlt))
    return {Model::Nomos, "vegetation", false};
  if (s.colours > 0 && s.lumMean < kMaskLumMax && s.transparent + s.partial >= kMaskAlphaMin) return {Model::Nomos, "mask", false};
  if (s.colours > 0 && s.lumMean < kAsphaltLumMax && s.satMean < kAsphaltSatMax && s.edgeDensity < kAsphaltEdgeMax && s.transparent < kAsphaltTransMax)
    return {Model::Nomos, "asphalt", false};
  if (static_cast<std::uint64_t>(s.w) * s.h >= kCarMinTexels && s.equalNeighbours >= kCarEqualMin && s.transparent < kCarTransMax)
    return {Model::Nomos, "paint", false};
  // 5. few-colour flat art: the CPU filters
  if (s.fewColour) return {Model::Std, "cpu-art", true};
  // 6. UI-ness, tilers (Nomos invents patterns on brick tilers): x4plus
  if (s.equalNeighbours >= kUiEqualMin || s.colours <= kUiColoursMax || (s.w <= kUiSmallW && s.h <= kUiSmallH)) return {Model::Std, "ui", false};
  if (s.wrapX <= kTilerWrapMax && s.wrapY <= kTilerWrapMax && s.edgeDensity >= kTilerEdgeMin && s.satMean < kTilerSatMax)
    return {Model::Std, "tiler", false};
  // 7. unknown stays x4plus
  return {Model::Std, "default", false};
}

}  // namespace texup
