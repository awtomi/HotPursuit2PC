// Heavy dust at half internal resolution (ADR 0046, on by default): which batches qualify, and the rectangle they cover.
// Pure logic; the passes are in gs_gpu.cpp (Flush).
#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>

namespace lowres {

inline constexpr int kMinScale = 4;           // below this the fill is cheap and half resolution would show
inline constexpr double kMinLayers = 8.0;     // screens of overdraw (of the batch's scissor rectangle) that make a batch heavy (HP2_LOWRES_DUST_LAYERS)

// The player's setting ([graphics] lowres_dust, on unless the ini says 0); HP2_LOWRES_DUST=0/1 wins over it.
inline bool Wanted(const char* env, bool setting) { return env && (env[0] == '0' || env[0] == '1') ? env[0] == '1' : setting; }

struct Rect {
  int left = 0, top = 0, right = 0, bottom = 0;
  bool Empty() const { return right <= left || bottom <= top; }
};

// The bounding box of the batch and its overdraw, both clipped to `clip` (pixels). `xy(i)` gives vertex i of the triangle list
// in the same pixels. A triangle that leaves the rectangle counts by the share of its bounding box inside it (an estimate).
struct Cover {
  Rect box;
  double layers = 0;
};
template <class XY>
Cover Measure(std::size_t vertices, const Rect& clip, XY xy) {
  Cover c;
  if (clip.Empty()) return c;
  float minX = 1e9f, minY = 1e9f, maxX = -1e9f, maxY = -1e9f;
  double area = 0;
  for (std::size_t i = 0; i + 2 < vertices; i += 3) {
    const auto a = xy(i), b = xy(i + 1), d = xy(i + 2);
    const float x0 = std::min({a.x, b.x, d.x}), x1 = std::max({a.x, b.x, d.x}), y0 = std::min({a.y, b.y, d.y}), y1 = std::max({a.y, b.y, d.y});
    const float cx0 = std::max(x0, static_cast<float>(clip.left)), cx1 = std::min(x1, static_cast<float>(clip.right));
    const float cy0 = std::max(y0, static_cast<float>(clip.top)), cy1 = std::min(y1, static_cast<float>(clip.bottom));
    if (cx1 <= cx0 || cy1 <= cy0) continue;
    const double whole = static_cast<double>(x1 - x0) * (y1 - y0), inside = static_cast<double>(cx1 - cx0) * (cy1 - cy0);
    area += std::fabs(static_cast<double>(b.x - a.x) * (d.y - a.y) - static_cast<double>(d.x - a.x) * (b.y - a.y)) * 0.5 * (inside / whole);
    minX = std::min(minX, cx0);
    maxX = std::max(maxX, cx1);
    minY = std::min(minY, cy0);
    maxY = std::max(maxY, cy1);
  }
  if (maxX <= minX || maxY <= minY) return c;
  // even edges, so that a low-resolution pixel is wholly inside or outside
  c.box = {static_cast<int>(std::floor(minX)) & ~1, static_cast<int>(std::floor(minY)) & ~1,
           (static_cast<int>(std::ceil(maxX)) + 1) & ~1, (static_cast<int>(std::ceil(maxY)) + 1) & ~1};
  c.layers = area / (static_cast<double>(clip.right - clip.left) * (clip.bottom - clip.top));
  return c;
}

// Whether a pixel's alpha is its vertex alpha, or that scaled by the texel's (TEX0.TCC 0, or TFX 0 = modulate): then a triangle
// whose three vertex alphas are 0 has alpha 0 on every pixel.
inline bool AlphaFollowsVertex(bool textured, unsigned tfx, unsigned tcc) { return !textured || tcc == 0 || tfx == 0; }

// Removes from the triangle list the triangles whose three vertex alphas are 0 (in place, the order of the others kept); returns
// the new vertex count. Only for a batch of the low-resolution pass with AlphaFollowsVertex: there they add nothing to the colour
// ((Cs - Cd) * As + Cd with As = 0) nor to the background's share, and nothing else is written (no depth, no frame alpha). Not for
// a batch drawn at full size, which writes the frame's alpha.
template <class Vertex>
std::size_t DropInvisible(Vertex* v, std::size_t vertices) {
  std::size_t out = 0;
  for (std::size_t i = 0; i + 2 < vertices; i += 3) {
    if (v[i].a == 0 && v[i + 1].a == 0 && v[i + 2].a == 0) continue;
    for (std::size_t k = 0; k < 3; ++k) v[out + k] = v[i + k];
    out += 3;
  }
  return out;
}

}  // namespace lowres
