// Sharp HUD art (report 107): the track maps, the star / X strips and the dial's numbers, drawn sharp on the same path as the sharp
// fonts (report 93): a helper texture at t2 and a branch of the pixel shader. By the exact content hash of the game's picture (the
// name of its dump), so nothing else is touched. HP2_ART_SHARP=0 turns it off. Three kinds:
//   Line  - the track maps (white road, black outline): a B-spline cut of coverage and fill of the original texels.
//   Shape - the strips, the star and the X: flat shapes redrawn as polygons fitted to the original texels, one flat colour.
//   Icon  - the button pictures (report 115, sharp_icons.h): rebuilt larger from their own texels, the dither smoothed away.
//   Paint - the dial: only inside each number's box, the number redrawn with strokes of one width; everything else (ring, shadow,
//           alpha) stays as it is drawn today.
//   Frame - the rear-view mirror's frame: the outer edge one smooth outline, the inner edge the half-way contour of its texels (so the
//           line keeps the original's width, 2.8 to 3.4 texels), its highlights smoothed along the line; the tinted glass keeps its alpha.
// Shape and Paint are kept as a signed distance field, kArtScale field texels per texture texel.
#pragma once

#include <algorithm>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <cstdlib>
#include <deque>
#include <functional>
#include <mutex>
#include <thread>
#include <utility>
#include <initializer_list>
#include <vector>

#include "sharp_icons.h"
#include "upscale.h"

namespace texup {

enum class ArtKind : std::uint8_t { Line, Shape, Paint, Frame, Icon };

struct SharpArt {
  std::uint64_t hash;
  std::uint16_t w, h;  // the picture's own size (the GS texture is the next powers of two)
  ArtKind kind;
};

constexpr SharpArt kSharpArt[] = {
    // track maps (every 256x256 outline picture of the disc's dump)
    {0x02EE007E692E298Eull, 256, 256, ArtKind::Line}, {0x14C348AF1BBA7DDAull, 256, 256, ArtKind::Line},
    {0x158F05BA2AFB2443ull, 256, 256, ArtKind::Line}, {0x237C8BEC30B6F06Aull, 256, 256, ArtKind::Line},
    {0x403E5FD385FF730Eull, 256, 256, ArtKind::Line}, {0x50D5CB139EE2BE30ull, 256, 256, ArtKind::Line},
    {0x5A213DC875226EF2ull, 256, 256, ArtKind::Line}, {0x604FE830BCFAD2A7ull, 256, 256, ArtKind::Line},
    {0x7B13625193F30608ull, 256, 256, ArtKind::Line}, {0xB18CBB29054034FDull, 256, 256, ArtKind::Line},
    {0xC821AFA191921E1Bull, 256, 256, ArtKind::Line}, {0xC91684BADC8FF883ull, 256, 256, ArtKind::Line},
    {0xC9406596E303299Bull, 256, 256, ArtKind::Line}, {0xD697E36417B3E9EDull, 256, 256, ArtKind::Line},
    {0xFA9B63935DDD73AFull, 256, 256, ArtKind::Line},
    // the panel of stars and X marks
    {0x1C7EDDB5473499E0ull, 96, 16, ArtKind::Shape}, {0x023D43F3E9C39225ull, 104, 16, ArtKind::Shape},
    {0xA3A1A6AD3A1CA86Dull, 176, 16, ArtKind::Shape}, {0xC80B39751C694E24ull, 176, 16, ArtKind::Shape},
    {0x1D9D27CF110AD71Aull, 176, 16, ArtKind::Shape}, {0xEBC1E80E4A87D609ull, 24, 16, ArtKind::Shape},
    {0xC08F322C21826095ull, 16, 16, ArtKind::Shape},
    {0x7C224C38B7E05DE4ull, 128, 64, ArtKind::Frame},  // rear-view mirror
    // dial faces, 0..8, 0..7, 0..10, 0..9, 0..6
    {0x0D45F91E3B372F3Cull, 128, 128, ArtKind::Paint}, {0x3CAFACD222D62D64ull, 128, 128, ArtKind::Paint},
    {0x4C2EEF81A31D38F0ull, 128, 128, ArtKind::Paint}, {0x93D4A7B242ACC51Dull, 128, 128, ArtKind::Paint},
    {0xBF28B2D58067D2D1ull, 128, 128, ArtKind::Paint},
    // the button icons atlas
    {0x9F7EA023C25F3F04ull, 128, 256, ArtKind::Icon},
};
constexpr int kSharpArtCount = static_cast<int>(sizeof kSharpArt / sizeof kSharpArt[0]);
constexpr int kArtScale = 8;         // field texels per texture texel
constexpr float kArtStrokeHalf = 0.8f;  // half the width of every stroke of the dial's numbers, in texels
constexpr float kStarApex = 0.35f;     // texel row of a star's upper tip
constexpr float kFrameGlass = 32.0f;  // GS alpha of the tinted glass inside it

inline std::uint32_t ArtPow2(std::uint32_t v) {
  std::uint32_t p = 1;
  while (p < v) p *= 2;
  return p;
}
// Whether a GS texture of this size can hold one of them (only those are hashed).
inline bool IsSharpArtSize(std::uint32_t texW, std::uint32_t texH) {
  for (const SharpArt& a : kSharpArt)
    if (ArtPow2(a.w) == texW && ArtPow2(a.h) == texH) return true;
  return false;
}
// Index into kSharpArt of the picture with this hash and size, -1 for every other one.
inline int SharpArtIndex(std::uint64_t hash, std::uint32_t w, std::uint32_t h) {
  for (int i = 0; i < kSharpArtCount; ++i)
    if (kSharpArt[i].hash == hash && kSharpArt[i].w == w && kSharpArt[i].h == h) return i;
  return -1;
}

// The helper texture. Line: the picture's size, r fill weight, g 255, a coverage (255 = the body's alpha). Shape / Paint: kArtScale
// times the size, r = 128 + 64 x signed distance to the outline in texels (inside positive), g 255 where the field counts.
// Icon: kIconScale times the size, the finished colour and in alpha the silhouette's distance, 0 = today's (sharp_icons.h).
// Frame: the same field, r for the outline, b for the line's inner edge; g the line's grey.
struct ArtImage {
  ArtKind kind = ArtKind::Line;
  std::uint32_t w = 0, h = 0;
  std::vector<std::uint32_t> px;
  float opaque = 128.0f;                                        // GS alpha of the body
  float dark[3] = {0, 0, 0}, light[3] = {255, 255, 255};        // Line: outline and fill; Shape: light = its colour; Paint: ring and number
};

namespace art {

struct Pt { float x, y; };
using Poly = std::vector<Pt>;

// Signed distance to a polygon, inside positive.
inline float SdPoly(const Poly& p, float x, float y) {
  bool in = false;
  float m = 1e18f;
  for (std::size_t k = 0, n = p.size(); k < n; ++k) {
    const Pt a = p[k], b = p[(k + 1) % n];
    const float ex = b.x - a.x, ey = b.y - a.y, wx = x - a.x, wy = y - a.y;
    const float t = std::clamp((wx * ex + wy * ey) / std::max(ex * ex + ey * ey, 1e-12f), 0.0f, 1.0f);
    const float dx = wx - ex * t, dy = wy - ey * t;
    m = std::min(m, dx * dx + dy * dy);
    if ((a.y <= y) != (b.y <= y) && x < a.x + (y - a.y) * ex / ey) in = !in;
  }
  return in ? std::sqrt(m) : -std::sqrt(m);
}

struct Shapes {
  std::vector<Poly> fill, holes;  // inside = in any of fill and in none of holes
  float grow = 0;                 // the fill's outline moved outwards, texels
  float Sd(float x, float y) const {
    float d = -1e9f;
    for (const Poly& p : fill) d = std::max(d, SdPoly(p, x, y) + grow);
    for (const Poly& p : holes) d = std::min(d, -SdPoly(p, x, y));
    return d;
  }
};

// apex: the row the upper tip may not pass (the star's tip stays inside the picture, so a strip's top edge stays whole).
inline Poly Star(float cx, float cy, float outer, float inner, float apex) {
  Poly p;
  for (int k = 0; k < 10; ++k) {
    const float t = (-90.0f + 36.0f * static_cast<float>(k)) * 3.14159265f / 180.0f, r = (k & 1) ? inner : outer;
    p.push_back({cx + r * std::cos(t), k == 0 ? std::max(cy + r * std::sin(t), apex) : cy + r * std::sin(t)});
  }
  return p;
}
// The two bars of an X: centre cx, ends cx -/+ a at rows y0 and y1, each `w` to either side (measured along the row).
inline void Cross(std::vector<Poly>& out, float cx, float a, float w, float y0, float y1) {
  for (const float s : {a, -a}) out.push_back({{cx - s - w, y0}, {cx - s + w, y0}, {cx + s + w, y1}, {cx + s - w, y1}});
}
inline Poly Rect(float x0, float y0, float x1, float y1) { return {{x0, y0}, {x1, y0}, {x1, y1}, {x0, y1}}; }

// The panel pictures, in their own texels (fitted to the dumps, report 107). Edges that lie on the picture's border are drawn far
// outside it, so two pieces side by side leave no seam.
inline Shapes PanelShapes(std::uint64_t hash) {
  Shapes s;
  if (hash == 0x1C7EDDB5473499E0ull) {  // slanted left edge and four stars cut out
    s.fill.push_back({{29.08f, -12}, {140, -12}, {140, 28}, {-10.18f, 28}});
    for (const float cx : {25.7f, 43.7f, 62.7f, 81.7f}) s.holes.push_back(Star(cx, 7.8f, 8.8f, 3.1f, kStarApex));
  } else if (hash == 0x023D43F3E9C39225ull) {  // three X cut out and slanted right edge
    s.fill.push_back({{4, -12}, {111.4f, -12}, {71.7f, 28}, {4, 28}});
    for (const float cx : {43.3f, 58.4f, 74.3f}) Cross(s.holes, cx, 4.0f, 1.07f, 2.1f, 13.6f);
  } else if (hash == 0xA3A1A6AD3A1CA86Dull || hash == 0xC80B39751C694E24ull || hash == 0x1D9D27CF110AD71Aull) {
    s.fill.push_back(Rect(-12, -12, 188, 28));
    const bool full = hash != 0x1D9D27CF110AD71Aull;
    const float xa = full ? 96.1f : 95.9f, xb = full ? 84.9f : 85.0f, k = (xa - xb) / 16.0f;
    s.holes.push_back({{xa + 12 * k - 0.8f, -12}, {xa + 12 * k + 0.8f, -12}, {xb - 12 * k + 0.8f, 28}, {xb - 12 * k - 0.8f, 28}});
    if (full) {
      for (const float x : {4.0f, 20.0f, 36.0f, 52.0f, 68.0f}) s.holes.push_back(Rect(x, 3, x + 11, 14));
      for (const float cx : {127.0f, 145.0f, 163.0f}) Cross(s.holes, cx, 5.7f, 1.2f, 2.3f, 13.9f);
      if (hash == 0xC80B39751C694E24ull) Cross(s.holes, 109.0f, 5.7f, 1.2f, 2.3f, 13.9f);
    }
  } else if (hash == 0xEBC1E80E4A87D609ull) {
    s.fill.push_back(Star(11.8f, 7.8f, 8.8f, 3.1f, kStarApex));  // the strip's hole, a hair larger: no seam round it
    s.grow = 0.2f;
  } else if (hash == 0xC08F322C21826095ull) {
    Cross(s.fill, 8.4f, 5.4f, 2.6f, 1.2f, 16.0f);
  }
  return s;
}

// --- the dial's numbers ---------------------------------------------------------------------------------------------------------
// Each number is redrawn inside the box of the original pixel number (6 x 10 or 6 x 9 texels, the "1" 4 wide) from the strokes below,
// in a 6 x 10 frame. Curved strokes go smoothly through their points.
struct Stroke {
  bool curved;
  Poly pts;
};
inline std::vector<Stroke> Glyph(int digit) {
  switch (digit) {
    case 0: return {{true, {{1, 3}, {1, 7}, {1.4f, 8.2f}, {3, 9}, {4.6f, 8.2f}, {5, 7}, {5, 3}, {4.6f, 1.8f}, {3, 1}, {1.4f, 1.8f}, {1, 3}}}};
    case 1: return {{false, {{3, 0}, {3, 10}}}, {false, {{3, 1}, {0.9f, 3.1f}}}};
    case 2: return {{true, {{1, 3}, {1.4f, 1.7f}, {3, 1}, {4.6f, 1.7f}, {5, 3}, {4.6f, 4.3f}, {3.8f, 5.4f}}}, {false, {{3.8f, 5.4f}, {1, 9}}},
                    {false, {{0, 9}, {6, 9}}}};
    case 3: return {{true, {{1, 2.7f}, {1.6f, 1.5f}, {3, 1}, {4.4f, 1.5f}, {4.9f, 2.9f}, {4.2f, 4.3f}, {2.6f, 4.8f}}},
                    {true, {{2.6f, 4.8f}, {4.3f, 5.4f}, {5, 7}, {4.5f, 8.4f}, {3, 9}, {1.7f, 8.6f}, {1, 7.4f}}}};
    case 4: return {{false, {{4, 0}, {4, 10}}}, {false, {{3.9f, 0.9f}, {0.9f, 7.3f}}}, {false, {{0, 7.3f}, {6, 7.3f}}}};
    case 5: return {{false, {{6, 1}, {2.1f, 1}, {1.2f, 4.8f}}},
                    {true, {{1.2f, 4.8f}, {3, 4.1f}, {4.5f, 4.8f}, {5, 6.5f}, {4.5f, 8.3f}, {3, 9}, {1.7f, 8.6f}, {1, 7.4f}}}};
    case 6:
    case 9: {
      std::vector<Stroke> g = {
          {true, {{4.9f, 2.6f}, {4.3f, 1.4f}, {3, 1}, {1.8f, 2}, {1.1f, 4}, {1, 7}, {1.5f, 8.4f}, {3, 9}, {4.5f, 8.4f}, {5, 7}, {4.5f, 5.6f}, {3, 5}, {1.9f, 5.2f}, {1.2f, 5.9f}}}};
      if (digit == 9)  // the 6 turned upside down
        for (Stroke& s : g)
          for (Pt& p : s.pts) p = {6 - p.x, 10 - p.y};
      return g;
    }
    case 7: return {{false, {{0, 1}, {6, 1}}}, {true, {{5, 1.1f}, {3.7f, 3.8f}, {2.6f, 6.6f}, {2, 10}}}};
    case 8: return {{true, {{3, 1}, {4.4f, 1.5f}, {4.9f, 2.9f}, {4.4f, 4.3f}, {3, 4.85f}, {1.6f, 4.3f}, {1.1f, 2.9f}, {1.6f, 1.5f}, {3, 1}}},
                    {true, {{3, 4.85f}, {4.5f, 5.5f}, {5, 6.95f}, {4.5f, 8.4f}, {3, 9}, {1.5f, 8.4f}, {1, 6.95f}, {1.5f, 5.5f}, {3, 4.85f}}}};
    default: return {};
  }
}

struct DialNumber { std::uint8_t x, y, h, digit; };  // the original number's box
inline std::vector<DialNumber> DialNumbers(std::uint64_t hash) {
  switch (hash) {
    case 0x0D45F91E3B372F3Cull:
      return {{29, 104, 10, 0}, {17, 86, 10, 1}, {12, 62, 10, 2}, {17, 38, 10, 3}, {30, 19, 10, 4}, {49, 9, 9, 5}, {67, 4, 10, 6}, {87, 6, 10, 7}, {103, 13, 10, 8}};
    case 0x3CAFACD222D62D64ull:
      return {{29, 104, 10, 0}, {16, 81, 10, 1}, {13, 53, 10, 2}, {22, 29, 10, 3}, {38, 13, 10, 4}, {61, 5, 9, 5}, {83, 5, 10, 6}, {104, 14, 10, 7}};
    case 0x4C2EEF81A31D38F0ull:
      return {{29, 104, 10, 0}, {20, 90, 10, 1}, {14, 74, 10, 2}, {12, 55, 10, 3}, {18, 39, 9, 4}, {28, 25, 9, 5},
              {40, 13, 10, 6},  {54, 7, 10, 7},  {69, 4, 10, 8},  {85, 5, 10, 9},  {100, 14, 9, 1}, {106, 14, 10, 0}};
    case 0x93D4A7B242ACC51Dull:
      return {{29, 104, 10, 0}, {18, 88, 10, 1}, {12, 67, 10, 2}, {14, 45, 10, 3}, {24, 27, 9, 4}, {38, 15, 9, 5}, {53, 6, 10, 6}, {71, 4, 10, 7}, {87, 6, 10, 8}, {103, 13, 10, 9}};
    case 0xBF28B2D58067D2D1ull:
      return {{29, 104, 10, 0}, {16, 81, 10, 1}, {13, 48, 10, 2}, {27, 23, 10, 3}, {49, 8, 10, 4}, {78, 5, 9, 5}, {103, 13, 10, 6}};
    default: return {};
  }
}

// The mirror frame's outer outline in the texture's texels: the left half fitted to the dump, the right half its mirror image.
inline Poly MirrorOutline() {
  const Poly left = {{14, 54},       {11.7f, 53.5f}, {9.05f, 52.5f}, {7.6f, 51.5f},  {6.6f, 50.5f},  {5.42f, 48.5f}, {4.03f, 44.5f},
                     {3.15f, 40.5f}, {2.61f, 36.5f}, {1.99f, 32.5f}, {1.49f, 28.5f}, {1.07f, 24.5f}, {0.83f, 20.5f}, {0.7f, 16.5f},
                     {0.75f, 14},    {1.1f, 12.5f},  {2, 11.4f},     {3.6f, 10.4f},  {6, 10}};
  Poly p;  // a Catmull-Rom curve through the fitted points: no facets at the corners
  for (std::size_t i = 0; i + 1 < left.size(); ++i) {
    const Pt a = left[i == 0 ? 0 : i - 1], b = left[i], c = left[i + 1], d = left[std::min(i + 2, left.size() - 1)];
    for (int k = 0; k < 4; ++k) {
      const float t = static_cast<float>(k) / 4, t2 = t * t, t3 = t2 * t;
      const auto cr = [&](float p0, float p1, float p2, float p3) {
        return 0.5f * (2 * p1 + (p2 - p0) * t + (2 * p0 - 5 * p1 + 4 * p2 - p3) * t2 + (3 * p1 - p0 - 3 * p2 + p3) * t3);
      };
      p.push_back({cr(a.x, b.x, c.x, d.x), cr(a.y, b.y, c.y, d.y)});
    }
  }
  p.push_back(left.back());
  for (std::size_t i = p.size(); i-- > 0;) p.push_back({128 - p[i].x, p[i].y});
  return p;
}

// The mirror frame's two inner fields are read from its own texels (128x64, GS alpha: line 127, glass 32, outside 0).
// The signed distance (texels, within +-2) to the half-way contour of the cubic B-spline of a per-texel field.
inline float SplineSd(const std::vector<float>& f, float u, float v) {
  const float fu = u - 0.5f, fv = v - 0.5f, flx = std::floor(fu), fly = std::floor(fv);
  const auto spline = [](float t, float* w, float* d) {
    const float t2 = t * t, t3 = t2 * t;
    w[0] = (1 - t) * (1 - t) * (1 - t) / 6, w[1] = (3 * t3 - 6 * t2 + 4) / 6, w[2] = (-3 * t3 + 3 * t2 + 3 * t + 1) / 6, w[3] = t3 / 6;
    d[0] = -(1 - t) * (1 - t) / 2, d[1] = (3 * t2 - 4 * t) / 2, d[2] = (-3 * t2 + 2 * t + 1) / 2, d[3] = t2 / 2;
  };
  float wx[4], wy[4], dx[4], dy[4], value = 0, gx = 0, gy = 0;
  spline(fu - flx, wx, dx);
  spline(fv - fly, wy, dy);
  for (int j = 0; j < 4; ++j)
    for (int i = 0; i < 4; ++i) {
      const int x = std::clamp(static_cast<int>(flx) - 1 + i, 0, 127), y = std::clamp(static_cast<int>(fly) - 1 + j, 0, 63);
      const float t = f[static_cast<std::size_t>(y * 128 + x)];
      value += wx[i] * wy[j] * t;
      gx += dx[i] * wy[j] * t;
      gy += wx[i] * dy[j] * t;
    }
  const float g = std::sqrt(gx * gx + gy * gy);
  if (g < 0.05f) return value > 0.5f ? 2.0f : -2.0f;
  return std::clamp((value - 0.5f) / g, -2.0f, 2.0f);
}

inline float Bilinear(const std::vector<float>& f, float u, float v) {
  const float fu = u - 0.5f, fv = v - 0.5f, flx = std::floor(fu), fly = std::floor(fv), a = fu - flx, b = fv - fly;
  const auto at = [&](int x, int y) { return f[static_cast<std::size_t>(std::clamp(y, 0, 63) * 128 + std::clamp(x, 0, 127))]; };
  const int x = static_cast<int>(flx), y = static_cast<int>(fly);
  return (at(x, y) * (1 - a) + at(x + 1, y) * a) * (1 - b) + (at(x, y + 1) * (1 - a) + at(x + 1, y + 1) * a) * b;
}

// The line's light by place along the outline and depth under it (-1..5 texels), averaged left with right and smoothed along the
// outline over one texel to each side: a smooth gradient with the original's profile across the line.
struct Shine {
  static constexpr int kDepths = 25;
  std::vector<float> len, light;  // the outline's length up to each of its points; samples along x depths
  int along = 0;
  Pt Point(const Poly& p, float s) const {
    const float total = len.back();
    s = std::fmod(std::fmod(s, total) + total, total);
    const std::size_t next = static_cast<std::size_t>(std::upper_bound(len.begin(), len.end(), s) - len.begin());
    const std::size_t q = std::min(next, p.size()) - 1;
    const float seg = len[q + 1] - len[q], t = seg > 1e-6f ? (s - len[q]) / seg : 0.0f;
    const Pt a = p[q], b = p[(q + 1) % p.size()];
    return {a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t};
  }
  // At the outline point nearest to (x, y), `depth` texels inside it.
  float At(const Poly& p, float x, float y, float depth) const {
    float best = 1e18f, s = 0;
    for (std::size_t k = 0; k < p.size(); ++k) {
      const Pt a = p[k], b = p[(k + 1) % p.size()];
      const float ex = b.x - a.x, ey = b.y - a.y, wx = x - a.x, wy = y - a.y;
      const float t = std::clamp((wx * ex + wy * ey) / std::max(ex * ex + ey * ey, 1e-12f), 0.0f, 1.0f);
      const float d = (wx - ex * t) * (wx - ex * t) + (wy - ey * t) * (wy - ey * t);
      if (d < best) best = d, s = len[k] + t * (len[k + 1] - len[k]);
    }
    const float fi = s / len.back() * static_cast<float>(along), fj = std::clamp((depth + 1) * 4, 0.0f, kDepths - 1.001f);
    const int i = static_cast<int>(fi), j = static_cast<int>(fj);
    const float a = fi - static_cast<float>(i), b = fj - static_cast<float>(j);
    const auto g = [&](int ii, int jj) { return light[static_cast<std::size_t>((ii % along) * kDepths + jj)]; };
    return (g(i, j) * (1 - a) + g(i + 1, j) * a) * (1 - b) + (g(i, j + 1) * (1 - a) + g(i + 1, j + 1) * a) * b;
  }
};

inline Shine MakeShine(const Poly& p, const std::vector<float>& texels) {
  Shine out;
  out.len.push_back(0);
  for (std::size_t k = 0; k < p.size(); ++k) {
    const Pt a = p[k], b = p[(k + 1) % p.size()];
    out.len.push_back(out.len.back() + std::sqrt((b.x - a.x) * (b.x - a.x) + (b.y - a.y) * (b.y - a.y)));
  }
  out.along = static_cast<int>(std::ceil(out.len.back() * 4));
  std::vector<float> raw(static_cast<std::size_t>(out.along) * Shine::kDepths);
  for (int i = 0; i < out.along; ++i) {
    const float s = static_cast<float>(i) * out.len.back() / static_cast<float>(out.along);
    const Pt at = out.Point(p, s), a = out.Point(p, s - 0.75f), b = out.Point(p, s + 0.75f);
    const float l = std::max(std::sqrt((b.x - a.x) * (b.x - a.x) + (b.y - a.y) * (b.y - a.y)), 1e-6f);
    float nx = -(b.y - a.y) / l, ny = (b.x - a.x) / l;  // across the line
    if (SdPoly(p, at.x + nx * 0.5f, at.y + ny * 0.5f) < 0) nx = -nx, ny = -ny;  // inwards
    for (int j = 0; j < Shine::kDepths; ++j) {
      const float t = -1 + static_cast<float>(j) * 0.25f, u = at.x + nx * t, v = at.y + ny * t;
      raw[static_cast<std::size_t>(i * Shine::kDepths + j)] = (Bilinear(texels, u, v) + Bilinear(texels, 128 - u, v)) * 0.5f;
    }
  }
  out.light.resize(raw.size());
  for (int i = 0; i < out.along; ++i)
    for (int j = 0; j < Shine::kDepths; ++j) {
      float sum = 0;
      for (int k = -4; k <= 4; ++k) sum += static_cast<float>(5 - std::abs(k)) * raw[static_cast<std::size_t>(((i + k + out.along) % out.along) * Shine::kDepths + j)];
      out.light[static_cast<std::size_t>(i * Shine::kDepths + j)] = sum / 25;
    }
  return out;
}

struct Segment { Pt a, b; };
struct Number {
  float x0, y0, x1, y1;  // the box the number may repaint: the original's, 1.5 texels wider on every side
  std::vector<Segment> segs;
  std::vector<Pt> joints;
  float Sd(float x, float y) const {
    float d = -1e9f;
    for (const Segment& s : segs) {  // a bar with flat ends, kArtStrokeHalf to each side
      const float ex = s.b.x - s.a.x, ey = s.b.y - s.a.y, len = std::max(std::sqrt(ex * ex + ey * ey), 1e-6f);
      const float along = ((x - s.a.x) * ex + (y - s.a.y) * ey) / len, across = std::fabs((x - s.a.x) * ey - (y - s.a.y) * ex) / len;
      const float qx = std::fabs(along - len * 0.5f) - len * 0.5f, qy = across - kArtStrokeHalf;
      const float ox = std::max(qx, 0.0f), oy = std::max(qy, 0.0f);
      d = std::max(d, -(std::sqrt(ox * ox + oy * oy) + std::min(std::max(qx, qy), 0.0f)));
    }
    for (const Pt& j : joints) d = std::max(d, kArtStrokeHalf - std::sqrt((x - j.x) * (x - j.x) + (y - j.y) * (y - j.y)));
    return d;
  }
};

inline Number MakeNumber(const DialNumber& n) {
  const float w = n.digit == 1 ? 4.0f : 6.0f, h = static_cast<float>(n.h), ox = static_cast<float>(n.x), oy = static_cast<float>(n.y);
  Number out{ox - 1.5f, oy - 1.5f, ox + w + 1.5f, oy + h + 1.5f, {}, {}};
  const std::vector<Stroke> glyph = Glyph(n.digit);
  // a 9-row number: the rows between the top and bottom strokes move together, the stroke width stays
  const auto place = [&](Pt p) {
    const float y = p.y <= 1 ? p.y : p.y >= 9 ? h - 10 + p.y : 1 + (p.y - 1) * (h - 2) / 8;
    return Pt{ox + p.x, oy + y};
  };
  std::vector<Pt> ends;
  for (const Stroke& s : glyph) {
    Poly line;
    const int c = static_cast<int>(s.pts.size());
    const bool closed = c > 2 && s.pts.front().x == s.pts.back().x && s.pts.front().y == s.pts.back().y;
    for (int i = 0; i + 1 < c; ++i) {
      const Pt p1 = s.pts[static_cast<std::size_t>(i)], p2 = s.pts[static_cast<std::size_t>(i + 1)];
      if (!s.curved) {
        line.push_back(place(p1));
        continue;
      }
      const Pt p0 = i > 0 ? s.pts[static_cast<std::size_t>(i - 1)] : closed ? s.pts[static_cast<std::size_t>(c - 2)] : p1;
      const Pt p3 = i + 2 < c ? s.pts[static_cast<std::size_t>(i + 2)] : closed ? s.pts[1] : p2;
      for (int k = 0; k < 4; ++k) {  // Catmull-Rom through p1 and p2
        const float t = static_cast<float>(k) / 4.0f, t2 = t * t, t3 = t2 * t;
        const auto cr = [&](float a, float b, float cc, float d) {
          return 0.5f * (2 * b + (cc - a) * t + (2 * a - 5 * b + 4 * cc - d) * t2 + (3 * b - a - 3 * cc + d) * t3);
        };
        line.push_back(place({cr(p0.x, p1.x, p2.x, p3.x), cr(p0.y, p1.y, p2.y, p3.y)}));
      }
    }
    line.push_back(place(s.pts.back()));
    for (std::size_t i = 0; i + 1 < line.size(); ++i) out.segs.push_back({line[i], line[i + 1]});
    for (std::size_t i = 1; i + 1 < line.size(); ++i) out.joints.push_back(line[i]);
    if (closed) out.joints.push_back(line.front());
    else ends.insert(ends.end(), {line.front(), line.back()});
  }
  for (std::size_t i = 0; i < ends.size(); ++i)  // two strokes meeting end to end: a round joint
    for (std::size_t j = i + 1; j < ends.size(); ++j)
      if (ends[i].x == ends[j].x && ends[i].y == ends[j].y) out.joints.push_back(ends[i]);
  return out;
}

inline std::uint32_t Field(float sd, bool counts) {
  const auto r = static_cast<std::uint32_t>(std::clamp(std::floor(128.0f + 64.0f * sd + 0.5f), 0.0f, 255.0f));
  return r | (counts ? 0xFF00u : 0u) | 0xFF000000u;
}
inline float Smooth(float a, float b, float v) {
  const float t = std::clamp((v - a) / (b - a), 0.0f, 1.0f);
  return t * t * (3 - 2 * t);
}

}  // namespace art

// The helper texture of kSharpArt[index] from the picture's own texels (GS texel layout: r low byte, alpha 128 = opaque).
inline bool BuildArt(int index, const std::vector<std::uint32_t>& rgba, ArtImage& out) {
  if (index < 0 || index >= kSharpArtCount) return false;
  const SharpArt& a = kSharpArt[index];
  const std::size_t n = static_cast<std::size_t>(a.w) * a.h;
  if (rgba.size() < n) return false;
  out = ArtImage{};
  out.kind = a.kind;
  std::uint32_t hist[256] = {};
  for (std::size_t i = 0; i < n; ++i) ++hist[rgba[i] >> 24];
  std::uint32_t body = 1;
  for (std::uint32_t v = 2; v < 256; ++v)
    if (hist[v] > hist[body]) body = v;
  if (hist[body] == 0) return false;
  out.opaque = static_cast<float>(body);

  if (a.kind == ArtKind::Icon) {
    out.w = static_cast<std::uint32_t>(a.w) * kIconScale;
    out.h = static_cast<std::uint32_t>(a.h) * kIconScale;
    return BuildIcons(rgba, a.w, a.h, out.opaque, out.px);
  }
  if (a.kind == ArtKind::Frame) {
    out.opaque = 127.0f;  // (the line; the most common alpha of this picture is the glass)
    out.dark[0] = kFrameGlass;  // (carried where the other kinds carry a colour)
    out.dark[1] = out.dark[2] = 0;
    out.w = static_cast<std::uint32_t>(a.w) * kArtScale;
    out.h = static_cast<std::uint32_t>(a.h) * kArtScale;
    out.px.resize(static_cast<std::size_t>(out.w) * out.h);
    const art::Poly outline = art::MirrorOutline();
    const std::size_t tw = static_cast<std::size_t>(a.w), scale = static_cast<std::size_t>(kArtScale);
    std::vector<float> sd(n), glass(n), light(n);  // per texel
    for (std::size_t i = 0; i < n; ++i) {
      const float alpha = std::min(static_cast<float>(rgba[i] >> 24), 127.0f);
      sd[i] = art::SdPoly(outline, static_cast<float>(i % tw) + 0.5f, static_cast<float>(i / tw) + 0.5f);
      glass[i] = sd[i] > 1.5f ? std::clamp((127.0f - alpha) / (127.0f - kFrameGlass), 0.0f, 1.0f) : 0.0f;
      light[i] = static_cast<float>(rgba[i] & 0xFF) * alpha / 127.0f;  // grey times coverage: it fades before the inner edge
    }
    const art::Shine shine = art::MakeShine(outline, light);
    for (std::uint32_t y = 0; y < out.h; ++y)
      for (std::uint32_t x = 0; x < out.w / 2; ++x) {  // the left half, written to both sides
        const float u = (static_cast<float>(x) + 0.5f) / kArtScale, v = (static_cast<float>(y) + 0.5f) / kArtScale;
        const float texel = sd[(y / scale) * tw + x / scale];
        const float outer = std::fabs(texel) > 3 ? texel : art::SdPoly(outline, u, v);  // (far from the edge any such value will do)
        const float inner = art::SplineSd(glass, u, v);
        const float grey = outer > -0.5f && inner < 0.5f ? shine.At(outline, u, v, outer) : 0.0f;
        const std::uint32_t px = (art::Field(outer, false) & 0xFFu) | (static_cast<std::uint32_t>(std::clamp(grey + 0.5f, 0.0f, 255.0f)) << 8) |
                                 ((art::Field(inner, false) & 0xFFu) << 16) | 0xFF000000u;
        out.px[static_cast<std::size_t>(y) * out.w + x] = px;
        out.px[static_cast<std::size_t>(y) * out.w + (out.w - 1 - x)] = px;
      }
    return true;
  }

  if (a.kind == ArtKind::Line) {
    const auto lum = [](std::uint32_t t) { return (299 * (t & 0xFF) + 587 * ((t >> 8) & 0xFF) + 114 * ((t >> 16) & 0xFF) + 500) / 1000; };
    std::uint32_t lo = 255, hi = 0;
    for (std::size_t i = 0; i < n; ++i)
      if ((rgba[i] >> 24) * 10 >= body * 9) lo = std::min(lo, lum(rgba[i])), hi = std::max(hi, lum(rgba[i]));
    if (hi <= lo) return false;
    for (int k = 0; k < 3; ++k) out.dark[k] = static_cast<float>(lo), out.light[k] = static_cast<float>(hi);
    out.w = a.w;
    out.h = a.h;
    out.px.resize(n);
    for (std::size_t i = 0; i < n; ++i) {
      const std::uint32_t cov = std::min<std::uint32_t>(255, ((rgba[i] >> 24) * 255 + body / 2) / body);
      const std::uint32_t l = std::clamp(lum(rgba[i]), lo, hi);
      out.px[i] = (cov << 24) | 0xFF00u | (((l - lo) * 255 + (hi - lo) / 2) / (hi - lo));
    }
    return true;
  }

  out.w = static_cast<std::uint32_t>(a.w) * kArtScale;
  out.h = static_cast<std::uint32_t>(a.h) * kArtScale;
  const auto centre = [](std::uint32_t i) { return (static_cast<float>(i) + 0.5f) / static_cast<float>(kArtScale); };
  if (a.kind == ArtKind::Shape) {
    const art::Shapes s = art::PanelShapes(a.hash);
    if (s.fill.empty()) return false;
    for (std::size_t i = 0; i < n; ++i)
      if ((rgba[i] >> 24) == body) {  // the flat colour: the first body texel's
        for (int k = 0; k < 3; ++k) out.light[k] = static_cast<float>((rgba[i] >> (8 * k)) & 0xFF);
        break;
      }
    out.px.resize(static_cast<std::size_t>(out.w) * out.h);
    // Far from every edge one distance per texel will do (the field stops at +-2, the distance changes no faster than the place does).
    const std::size_t tw = static_cast<std::size_t>(a.w), scale = static_cast<std::size_t>(kArtScale);
    std::vector<float> coarse(n);
    for (std::size_t i = 0; i < n; ++i) coarse[i] = s.Sd(static_cast<float>(i % tw) + 0.5f, static_cast<float>(i / tw) + 0.5f);
    for (std::uint32_t y = 0; y < out.h; ++y)
      for (std::uint32_t x = 0; x < out.w; ++x) {
        const float c = coarse[(y / scale) * tw + x / scale];
        out.px[static_cast<std::size_t>(y) * out.w + x] = art::Field(std::fabs(c) > 2.75f ? c : s.Sd(centre(x), centre(y)), true);
      }
    return true;
  }

  const std::vector<art::DialNumber> list = art::DialNumbers(a.hash);
  if (list.empty()) return false;
  out.px.assign(static_cast<std::size_t>(out.w) * out.h, art::Field(-2.0f, false));
  std::vector<art::Number> numbers;
  for (const art::DialNumber& d : list) numbers.push_back(art::MakeNumber(d));
  for (const art::Number& b : numbers) {
    const auto x0 = static_cast<std::uint32_t>(std::max(0.0f, b.x0 * kArtScale)), y0 = static_cast<std::uint32_t>(std::max(0.0f, b.y0 * kArtScale));
    const auto x1 = std::min(out.w, static_cast<std::uint32_t>(b.x1 * kArtScale)), y1 = std::min(out.h, static_cast<std::uint32_t>(b.y1 * kArtScale));
    for (std::uint32_t y = y0; y < y1; ++y)
      for (std::uint32_t x = x0; x < x1; ++x) {
        float sd = -2.0f;  // boxes overlap (the "10"): the nearest of every number that reaches here
        for (const art::Number& m : numbers)
          if (centre(x) >= m.x0 && centre(x) < m.x1 && centre(y) >= m.y0 && centre(y) < m.y1) sd = std::max(sd, m.Sd(centre(x), centre(y)));
        out.px[static_cast<std::size_t>(y) * out.w + x] = art::Field(sd, true);
      }
  }
  return true;
}

// The shader's ArtSharp, line by line: the sharp picture at (u, v) texels of the picture, `today` being what is drawn there now.
// hw: half width of the cuts (about 0.6 x texels per internal pixel). GS units, straight alpha.
inline std::uint32_t ArtSample(const ArtImage& a, float u, float v, std::uint32_t today, float hw) {
  if (a.px.empty()) return today;
  const auto at = [&](int x, int y) {
    x = std::clamp(x, 0, static_cast<int>(a.w) - 1);
    y = std::clamp(y, 0, static_cast<int>(a.h) - 1);
    return a.px[static_cast<std::size_t>(y) * a.w + static_cast<std::size_t>(x)];
  };
  if (a.kind == ArtKind::Icon) {  // the mean of four bilinear taps a quarter of a pixel's footprint off the centre
    if ((at(static_cast<int>(std::floor(u * kIconScale)), static_cast<int>(std::floor(v * kIconScale))) >> 24) == 0) return today;
    const float off = 0.25f * hw / 0.6f;
    float sum[4] = {0, 0, 0, 0};
    for (const float du : {-off, off})
      for (const float dv : {-off, off}) {
        const float fu = (u + du) * kIconScale - 0.5f, fv = (v + dv) * kIconScale - 0.5f, flx = std::floor(fu), fly = std::floor(fv);
        const int x = static_cast<int>(flx), y = static_cast<int>(fly);
        for (int k = 0; k < 4; ++k) {
          const auto c = [&](int i, int j) { return static_cast<float>((at(i, j) >> (8 * k)) & 0xFF); };
          const float top = c(x, y) + (c(x + 1, y) - c(x, y)) * (fu - flx), bottom = c(x, y + 1) + (c(x + 1, y + 1) - c(x, y + 1)) * (fu - flx);
          sum[k] += 0.25f * (top + (bottom - top) * (fv - fly));
        }
      }
    std::uint32_t px = static_cast<std::uint32_t>(std::floor(art::Smooth(-hw, hw, (sum[3] - 128.0f) / 64.0f) * a.opaque + 0.5f)) << 24;
    for (int k = 0; k < 3; ++k) px |= static_cast<std::uint32_t>(std::floor(sum[k] + 0.5f)) << (8 * k);
    return px;
  }
  if (a.kind == ArtKind::Frame) {
    const float fu = u * kArtScale - 0.5f, fv = v * kArtScale - 0.5f, flx = std::floor(fu), fly = std::floor(fv);
    const int x = static_cast<int>(flx), y = static_cast<int>(fly);
    const auto lerped = [&](int shift) {
      const auto c = [&](int i, int j) { return static_cast<float>((at(i, j) >> shift) & 0xFF); };
      const float top = c(x, y) + (c(x + 1, y) - c(x, y)) * (fu - flx), bottom = c(x, y + 1) + (c(x + 1, y + 1) - c(x, y + 1)) * (fu - flx);
      return top + (bottom - top) * (fv - fly);
    };
    const float outer = art::Smooth(-hw, hw, (lerped(0) - 128.0f) / 64.0f), inner = art::Smooth(-hw, hw, (lerped(16) - 128.0f) / 64.0f);
    const float line = std::max(outer - inner, 0.0f) * a.opaque, alpha = line + inner * a.dark[0];
    if (alpha <= 0) return 0;
    const auto g = static_cast<std::uint32_t>(std::floor(lerped(8) * line / alpha + 0.5f));
    return (static_cast<std::uint32_t>(std::floor(alpha + 0.5f)) << 24) | (g << 16) | (g << 8) | g;
  }
  float cov = 0, fill = 1;
  if (a.kind == ArtKind::Line) {
    const float fu = u - 0.5f, fv = v - 0.5f, flx = std::floor(fu), fly = std::floor(fv);
    const auto spline = [](float t, float* w) {
      const float t2 = t * t, t3 = t2 * t;
      w[0] = (1 - t) * (1 - t) * (1 - t) / 6, w[1] = (3 * t3 - 6 * t2 + 4) / 6, w[2] = (-3 * t3 + 3 * t2 + 3 * t + 1) / 6, w[3] = t3 / 6;
    };
    float wx[4], wy[4];
    spline(fu - flx, wx);
    spline(fv - fly, wy);
    float A = 0, F = 0;
    for (int j = 0; j < 4; ++j)
      for (int i = 0; i < 4; ++i) {
        const std::uint32_t t = at(static_cast<int>(flx) - 1 + i, static_cast<int>(fly) - 1 + j);
        const float wa = wx[i] * wy[j] * (static_cast<float>(t >> 24) / 255.0f);
        A += wa;
        F += wa * (static_cast<float>(t & 0xFF) / 255.0f);
      }
    cov = art::Smooth(0.5f - hw, 0.5f + hw, A);
    fill = art::Smooth(0.5f - hw, 0.5f + hw, std::clamp(F / std::max(A, 0.02f), 0.0f, 1.0f));
  } else {
    if (a.kind == ArtKind::Paint && ((at(static_cast<int>(std::floor(u * kArtScale)), static_cast<int>(std::floor(v * kArtScale))) >> 8) & 0xFF) < 128) return today;
    const float fu = u * kArtScale - 0.5f, fv = v * kArtScale - 0.5f, flx = std::floor(fu), fly = std::floor(fv);
    const int x = static_cast<int>(flx), y = static_cast<int>(fly);
    const auto r = [&](int i, int j) { return static_cast<float>(at(i, j) & 0xFF); };
    const float top = r(x, y) + (r(x + 1, y) - r(x, y)) * (fu - flx), bottom = r(x, y + 1) + (r(x + 1, y + 1) - r(x, y + 1)) * (fu - flx);
    cov = art::Smooth(-hw, hw, (top + (bottom - top) * (fv - fly) - 128.0f) / 64.0f);
  }
  if (a.kind == ArtKind::Shape) fill = 1;
  const float mix = a.kind == ArtKind::Paint ? cov : fill;
  std::uint32_t out = 0;
  for (int k = 0; k < 3; ++k)
    out |= static_cast<std::uint32_t>(std::floor(a.dark[k] + (a.light[k] - a.dark[k]) * mix + 0.5f)) << (8 * k);
  if (a.kind == ArtKind::Paint) return out | (today & 0xFF000000u);
  return out | (static_cast<std::uint32_t>(std::floor(cov * a.opaque + 0.5f)) << 24);
}

// A helper texture ready for upload: only the bytes the shader reads (Shape: r; Paint: r, g; everything else all four).
struct Helper {
  std::vector<std::uint8_t> bytes;
  std::uint32_t w = 0, h = 0, bpp = 4;
  float mode = 0, opaque = 0, dark = 0, light = 0;  // fontc, as the shader takes them
};

inline bool MakeArtHelper(int index, const std::vector<std::uint32_t>& crop, Helper& out) {
  ArtImage img;
  if (!BuildArt(index, crop, img)) return false;
  out.w = img.w;
  out.h = img.h;
  out.bpp = img.kind == ArtKind::Shape ? 1u : img.kind == ArtKind::Paint ? 2u : 4u;
  out.mode = 8.f + static_cast<float>(static_cast<int>(img.kind));
  out.opaque = img.opaque;
  out.dark = img.dark[0] + 256.f * img.dark[1] + 65536.f * img.dark[2];
  out.light = img.light[0] + 256.f * img.light[1] + 65536.f * img.light[2];
  out.bytes.resize(img.px.size() * out.bpp);
  for (std::size_t i = 0; i < img.px.size(); ++i)
    for (std::uint32_t k = 0; k < out.bpp; ++k) out.bytes[i * out.bpp + k] = static_cast<std::uint8_t>((img.px[i] >> (8 * k)) & 0xFF);
  return true;
}

// Textures that arrive while the game draws (helpers, even letters) are drawn with from the next frame on: a letter or an icon is two
// triangles, and one that changed between them was torn for a frame.
class FromNextFrame {
 public:
  void Loaded(int i) { loaded_ |= 1ull << i; }
  bool Has(int i) const { return (loaded_ >> i & 1) != 0; }
  bool On(int i) const { return (on_ >> i & 1) != 0; }
  void FrameEnd() { on_ = loaded_; }

 private:
  std::uint64_t loaded_ = 0, on_ = 0;
};

// Builds helpers on one thread of its own, so that no frame pays for one (report 107: tens of ms for the larger ones). A job holds
// what it reads (copies or shared pointers), never a texture entry: releasing or reloading a texture cannot touch it. No D3D here;
// the GS thread takes a finished helper and uploads it. (Not the texture pack's loader thread: that one only runs with a pack, and
// a 50 ms job in its queue would hold back the race start's replacements.)
class HelperBuilder {
 public:
  enum class State : std::uint8_t { None, Building, Ready, Taken, Failed };
  using Make = std::function<bool(Helper&)>;
  using Start = std::function<std::thread(std::function<void()>)>;  // how the thread is started (tests: a start that fails)
  explicit HelperBuilder(int slots, std::function<void()> onThread = {}, Start start = {})
      : slots_(static_cast<std::size_t>(slots)), onThread_(std::move(onThread)), start_(std::move(start)) {}
  HelperBuilder(const HelperBuilder&) = delete;
  HelperBuilder& operator=(const HelperBuilder&) = delete;
  ~HelperBuilder() {
    {
      const std::lock_guard<std::mutex> lock(mutex_);
      stop_ = true;
    }
    wake_.notify_all();
    if (thread_.joinable()) thread_.join();
  }
  State Get(int i) {
    const std::lock_guard<std::mutex> lock(mutex_);
    return At(i).state;
  }
  // Asked once: nothing happens unless the slot is empty.
  void Request(int i, Make make) {
    {
      const std::lock_guard<std::mutex> lock(mutex_);
      if (At(i).state != State::None) return;
      At(i).state = State::Building;
      jobs_.push_back({i, At(i).generation, std::move(make)});
      if (!thread_.joinable()) {
        try {
          thread_ = start_ ? start_([this] { Run(); }) : std::thread([this] { Run(); });
        } catch (...) {  // (no thread to be had: the job is dropped and the picture stays as before)
          jobs_.pop_back();
          At(i).state = State::Failed;
          return;
        }
      }
    }
    wake_.notify_one();
  }
  // True once, when the helper is there. wait: a helper being built is waited for (replays and captures: the same picture each run).
  bool Take(int i, Helper& out, bool wait) {
    std::unique_lock<std::mutex> lock(mutex_);
    if (wait) done_.wait(lock, [&] { return At(i).state != State::Building; });
    if (At(i).state != State::Ready) return false;
    out = std::move(At(i).helper);
    At(i).helper = Helper{};
    At(i).state = State::Taken;
    return true;
  }
  void Fail(int i) {  // the upload failed: not tried again
    const std::lock_guard<std::mutex> lock(mutex_);
    At(i).state = State::Failed;
  }
  // The uploaded copy is gone (or the request no longer holds): asked for again, it is built again; a build under way is dropped.
  void Release(int i) {
    const std::lock_guard<std::mutex> lock(mutex_);
    ++At(i).generation;
    At(i).state = State::None;
    At(i).helper = Helper{};
  }

 private:
  struct Slot {
    State state = State::None;
    std::uint32_t generation = 0;
    Helper helper;
  };
  struct Job {
    int slot;
    std::uint32_t generation;
    Make make;
  };
  Slot& At(int i) { return slots_[static_cast<std::size_t>(i)]; }
  void Run() {
    if (onThread_) onThread_();
    std::unique_lock<std::mutex> lock(mutex_);
    for (;;) {
      wake_.wait(lock, [&] { return stop_ || !jobs_.empty(); });
      if (stop_) return;
      Job job = std::move(jobs_.front());
      jobs_.pop_front();
      lock.unlock();
      Helper made;
      bool ok = false;
      try {
        ok = job.make(made);
      } catch (...) {  // (out of memory: the picture stays as before)
      }
      lock.lock();
      Slot& s = At(job.slot);
      if (s.generation == job.generation) {
        s.state = ok ? State::Ready : State::Failed;
        if (ok) s.helper = std::move(made);
      }
      done_.notify_all();
    }
  }
  std::vector<Slot> slots_;
  std::function<void()> onThread_;
  Start start_;
  std::deque<Job> jobs_;
  std::mutex mutex_;
  std::condition_variable wake_, done_;
  bool stop_ = false;
  std::thread thread_;
};

// Texels per internal pixel along u and along v, from the screen derivatives: the whole gradient of each, so turning the quad does
// not change it (|d/dx| + |d/dy| grows by 1.41 at 45 degrees: the map's sharpness came and went as it turned).
inline void ArtFootprint(float dudx, float dudy, float dvdx, float dvdy, float& fwu, float& fwv) {
  fwu = std::sqrt(dudx * dudx + dudy * dudy);
  fwv = std::sqrt(dvdx * dvdx + dvdy * dvdy);
}
// How much of the sharp picture replaces today's: the fonts' rule (0 below 1.4 internal pixels per texel, 1 from 1.8); the maps'
// lines, 3 texels wide and more, from 0.8 to 1 (the game draws them at little more than a pixel per texel).
inline float ArtWeight(ArtKind kind, float fwu, float fwv) {
  if (kind != ArtKind::Line) return FontSharpWeight(fwu, fwv, 1.0f, 1.0f);
  const float t = std::clamp((1.0f / std::max({fwu, fwv, 1e-4f}) - 0.8f) / 0.2f, 0.0f, 1.0f);
  return t * t * (3 - 2 * t);
}
inline std::uint32_t ArtPixel(const ArtImage& a, float u, float v, std::uint32_t today, float fwx, float fwy) {
  const float weight = ArtWeight(a.kind, fwx, fwy);
  if (weight <= 0.0f) return today;
  return FontSharpBlend(today, ArtSample(a, u, v, today, std::clamp(0.6f * std::max(fwx, fwy), 0.02f, 0.45f)), weight);
}

}  // namespace texup
