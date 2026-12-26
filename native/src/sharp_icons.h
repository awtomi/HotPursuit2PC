// Sharp button icons (report 115): the one atlas of the game's button pictures (face buttons, shoulder buttons, sticks, D-pad, arrows,
// wheel and pedals; 128x256, 11 colours, dithered shading) rebuilt kIconScale times larger from the user's own texels:
//   - the silhouette is a B-spline cut of the alpha (the four face buttons: a true disc with an even black rim);
//   - the dithered greys are smoothed by a small Gaussian over the body texels only, so outlines and letters do not bleed into them;
//   - black lines and white letters / arrows are B-spline cuts of their own, laid on top;
//   - the four PlayStation symbols are drawn again as a ring / lines of one width, in the atlas's own red and blue.
// The result is straight RGB plus, in alpha, the signed distance to the silhouette (128 + 64 x texels, inside positive, never 0).
// A helper texel of 0 means: draw what is drawn today (outside every picture, and the wheel and pedals, which came out worse).
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace texup {

constexpr int kIconScale = 4;           // helper texels per texture texel
constexpr float kIconRim = 1.1f;        // texels: the face buttons' black rim
constexpr float kIconSigma = 0.6f;      // texels: the Gaussian that removes the dither (a checkerboard keeps 12 % of its swing)
constexpr float kIconFaceSigma = 0.7f;  // the same under the four face buttons, whose bodies hold no detail (3 %)
constexpr float kIconDiscRadius = 11.0f;
// The wheel and the pedals: fine black detail that the cuts turn into blobs. They stay as they are drawn today.
constexpr int kIconKeepX = 52, kIconKeepY = 167;  // every texel right of and below this point

struct IconPoint { float x, y; };
// One face button, in the atlas's texels (fitted to its texels, report 115).
struct IconFace {
  int x0, y0;              // the picture's cell, 22 x 22
  float cx, cy;            // the disc's centre
  float ring;              // circle: the ring's centre line radius; 0: the symbol is the lines of `p`
  float sx, sy;            // the symbol's centre
  float half;              // the symbol's half width, for the fade
  float width;             // line width
  float fade;              // how far the symbol's right side goes toward the body's shade (the original is lit from the left)
  int lines;
  IconPoint p[4][2];
};
constexpr IconFace kIconFaces[4] = {
    // triangle
    {28, 4, 39.0f, 15.0f, 0.0f, 39.6f, 14.6f, 6.6f, 1.8f, 0.35f, 3,
     {{{39.8f, 8.4f}, {33.4f, 18.0f}}, {{33.4f, 18.0f}, {45.8f, 18.0f}}, {{45.8f, 18.0f}, {39.8f, 8.4f}}, {{0, 0}, {0, 0}}}},
    // circle
    {28, 32, 39.0f, 43.0f, 6.45f, 39.5f, 42.5f, 7.5f, 2.0f, 0.0f, 0, {}},
    // square
    {2, 200, 13.0f, 211.0f, 0.0f, 13.5f, 210.5f, 5.5f, 1.4f, 0.2f, 4,
     {{{8.7f, 205.8f}, {18.3f, 205.8f}}, {{18.3f, 205.8f}, {18.3f, 215.2f}}, {{18.3f, 215.2f}, {8.7f, 215.2f}}, {{8.7f, 215.2f}, {8.7f, 205.8f}}}},
    // cross
    {2, 228, 13.0f, 239.0f, 0.0f, 12.8f, 238.8f, 5.3f, 1.8f, 0.4f, 2,
     {{{7.6f, 233.6f}, {18.0f, 244.0f}}, {{18.0f, 233.6f}, {7.6f, 244.0f}}, {{0, 0}, {0, 0}}, {{0, 0}, {0, 0}}}},
};

// Signed distance (texels, inside positive) to the face button's symbol.
inline float IconSymbolSd(const IconFace& f, float x, float y) {
  float m = 1e9f;
  if (f.ring > 0) m = std::fabs(std::sqrt((x - f.sx) * (x - f.sx) + (y - f.sy) * (y - f.sy)) - f.ring);
  for (int k = 0; k < f.lines; ++k) {
    const IconPoint a = f.p[k][0], b = f.p[k][1];
    const float ex = b.x - a.x, ey = b.y - a.y, wx = x - a.x, wy = y - a.y;
    const float t = std::clamp((wx * ex + wy * ey) / std::max(ex * ex + ey * ey, 1e-12f), 0.0f, 1.0f);
    m = std::min(m, std::sqrt((wx - ex * t) * (wx - ex * t) + (wy - ey * t) * (wy - ey * t)));
  }
  return f.width * 0.5f - m;
}

// `rgba`: the atlas, w x h GS texels (r low byte); `opaque`: the body's alpha. `out`: w x h times kIconScale.
inline bool BuildIcons(const std::vector<std::uint32_t>& rgba, int w, int h, float opaque, std::vector<std::uint32_t>& out) {
  if (opaque <= 0 || rgba.size() < static_cast<std::size_t>(w) * h) return false;
  enum : std::uint8_t { kBody, kInk, kWhite, kAccent };
  std::vector<std::uint8_t> cls(static_cast<std::size_t>(w) * h, kBody);
  std::vector<float> cover(cls.size()), col(cls.size() * 3);
  float white[3] = {0, 0, 0}, ink[3] = {0, 0, 0};
  int nWhite = 0, nInk = 0;
  for (std::size_t i = 0; i < cls.size(); ++i) {
    const std::uint32_t t = rgba[i];
    for (int k = 0; k < 3; ++k) col[i * 3 + k] = static_cast<float>((t >> (8 * k)) & 0xFF);
    cover[i] = std::min(1.0f, static_cast<float>(t >> 24) / opaque);
    const float *c = &col[i * 3], hi = std::max({c[0], c[1], c[2]}), lo = std::min({c[0], c[1], c[2]});
    if (cover[i] <= 0) continue;
    if (hi - lo > 50) cls[i] = kAccent;
    else if (hi < 12) cls[i] = kInk;
    else if (lo >= 170) cls[i] = kWhite;
    if (cls[i] == kWhite) ++nWhite, white[0] += c[0], white[1] += c[1], white[2] += c[2];
    if (cls[i] == kInk) ++nInk, ink[0] += c[0], ink[1] += c[1], ink[2] += c[2];
  }
  for (int k = 0; k < 3; ++k) white[k] /= static_cast<float>(std::max(nWhite, 1)), ink[k] /= static_cast<float>(std::max(nInk, 1));

  const auto spline = [](float t, float* wt) {
    const float t2 = t * t, t3 = t2 * t;
    wt[0] = (1 - t) * (1 - t) * (1 - t) / 6, wt[1] = (3 * t3 - 6 * t2 + 4) / 6, wt[2] = (-3 * t3 + 3 * t2 + 3 * t + 1) / 6, wt[3] = t3 / 6;
  };
  const auto smooth = [](float a, float b, float v) {
    const float t = std::clamp((v - a) / (b - a), 0.0f, 1.0f);
    return t * t * (3 - 2 * t);
  };
  const int W = w * kIconScale, H = h * kIconScale;
  out.assign(static_cast<std::size_t>(W) * H, 0u);
  for (int y = 0; y < H; ++y)
    for (int x = 0; x < W; ++x) {
      const float u = (static_cast<float>(x) + 0.5f) / kIconScale, v = (static_cast<float>(y) + 0.5f) / kIconScale;
      if (u >= static_cast<float>(kIconKeepX) && v >= static_cast<float>(kIconKeepY)) continue;
      const IconFace* face = nullptr;
      for (const IconFace& f : kIconFaces)
        if (u >= static_cast<float>(f.x0) && u < static_cast<float>(f.x0 + 22) && v >= static_cast<float>(f.y0) && v < static_cast<float>(f.y0 + 22)) face = &f;
      // B-spline of the coverage, and of the ink and white texels' share of it
      const float fu = u - 0.5f, fv = v - 0.5f;
      const int ix = static_cast<int>(std::floor(fu)), iy = static_cast<int>(std::floor(fv));
      float wx[4], wy[4], A = 0, I = 0, Wh = 0, mean[3] = {0, 0, 0};
      spline(fu - static_cast<float>(ix), wx);
      spline(fv - static_cast<float>(iy), wy);
      for (int j = 0; j < 4; ++j)
        for (int i = 0; i < 4; ++i) {
          const int tx = std::clamp(ix - 1 + i, 0, w - 1), ty = std::clamp(iy - 1 + j, 0, h - 1);
          const std::size_t p = static_cast<std::size_t>(ty) * w + tx;
          const float a = wx[i] * wy[j] * cover[p];
          A += a;
          if (cls[p] == kInk) I += a;
          if (cls[p] == kWhite) Wh += a;
          for (int k = 0; k < 3; ++k) mean[k] += a * col[p * 3 + k];
        }
      float sd = std::clamp((A - 0.5f) / 0.7f, -2.0f, 2.0f);
      if (face) sd = std::clamp(kIconDiscRadius - std::sqrt((u - face->cx) * (u - face->cx) + (v - face->cy) * (v - face->cy)), -2.0f, 2.0f);
      if (A <= 0 && (!face || sd <= -2.0f)) continue;

      // the body's shade: a Gaussian over body texels (a face button: also none of the symbol's, which is drawn again over it)
      float sum = 0, body[3] = {0, 0, 0};
      const int cx = static_cast<int>(std::floor(u)), cy = static_cast<int>(std::floor(v)), r = face ? 4 : 2;
      for (int ty = std::max(cy - r, 0); ty <= std::min(cy + r, h - 1); ++ty)
        for (int tx = std::max(cx - r, 0); tx <= std::min(cx + r, w - 1); ++tx) {
          const std::size_t p = static_cast<std::size_t>(ty) * w + tx;
          if (cover[p] <= 0 || cls[p] != kBody) continue;
          const float dx = static_cast<float>(tx) + 0.5f - u, dy = static_cast<float>(ty) + 0.5f - v, d2 = dx * dx + dy * dy;
          float g = std::exp(-d2 / (2 * (face ? kIconFaceSigma * kIconFaceSigma : kIconSigma * kIconSigma)));
          if (face) {
            if (IconSymbolSd(*face, static_cast<float>(tx) + 0.5f, static_cast<float>(ty) + 0.5f) > -0.5f) continue;
            g += 0.02f * std::exp(-d2 / (2 * 2.5f * 2.5f));  // (under the symbol: the shade from farther away)
          }
          g *= cover[p];
          sum += g;
          for (int k = 0; k < 3; ++k) body[k] += g * col[p * 3 + k];
        }
      float c[3];
      for (int k = 0; k < 3; ++k) c[k] = sum > 1e-4f ? body[k] / sum : mean[k] / std::max(A, 1e-4f);

      if (face) {
        const float dist = kIconDiscRadius - std::sqrt((u - face->cx) * (u - face->cx) + (v - face->cy) * (v - face->cy));
        const float rim = 1 - smooth(kIconRim - 0.15f, kIconRim + 0.15f, dist);
        for (int k = 0; k < 3; ++k) c[k] += (ink[k] - c[k]) * rim;
        const float on = smooth(-0.13f, 0.13f, IconSymbolSd(*face, u, v));
        if (on > 0) {
          float sym[3] = {0, 0, 0};
          int n = 0;
          for (int ty = face->y0; ty < std::min(face->y0 + 22, h); ++ty)  // (the first accent texel's colour: the cell has one)
            for (int tx = face->x0; tx < std::min(face->x0 + 22, w) && n == 0; ++tx)
              if (cls[static_cast<std::size_t>(ty) * w + tx] == kAccent) {
                for (int k = 0; k < 3; ++k) sym[k] = col[(static_cast<std::size_t>(ty) * w + tx) * 3 + k];
                n = 1;
              }
          const float shade = face->fade * std::clamp((u - face->sx) / face->half, 0.0f, 1.0f);
          if (n)
            for (int k = 0; k < 3; ++k) c[k] += (sym[k] + (c[k] - sym[k]) * shade - c[k]) * on;
        }
      } else if (A > 1e-4f) {
        const float black = smooth(0.40f, 0.60f, I / A), light = smooth(0.34f, 0.54f, Wh / A);
        for (int k = 0; k < 3; ++k) {
          c[k] += (ink[k] - c[k]) * black;
          c[k] += (white[k] - c[k]) * light;
        }
      }
      std::uint32_t t = static_cast<std::uint32_t>(std::clamp(std::floor(128.0f + 64.0f * sd + 0.5f), 1.0f, 255.0f)) << 24;
      for (int k = 0; k < 3; ++k) t |= static_cast<std::uint32_t>(std::clamp(std::floor(c[k] + 0.5f), 0.0f, 255.0f)) << (8 * k);
      out[static_cast<std::size_t>(y) * W + x] = t;
    }
  return true;
}

}  // namespace texup
