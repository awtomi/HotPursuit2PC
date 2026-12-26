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
constexpr float kIconBlueLift = 1.07f;  // the blue symbols today: about 140, 210, 228 (the texels: 131, 197, 213)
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

// --- the other shapes drawn from geometry (second round of report 115) ------------------------------------------------------------
// The two D-pads (a true disc), the eight stick pictures (a ball, its collar, the arrows and the letter), the long menu arrow and the
// plain bar. Their inner shade still comes from the texels; only outline, arrows and letters are geometry. All in atlas texels.
constexpr float kIconPadRadius = 12.3f;
constexpr float kIconBallRadius = 8.5f, kIconCollarRadius = 7.5f, kIconCollarDrop = 3.0f;
constexpr float kIconLetterHalf = 0.55f, kIconLetterRim = 1.3f;
// The dark ring between a stick's cap and its socket: centre kIconCapRise above the ball's, lit from above (weaker there).
constexpr float kIconCapRadius = 5.2f, kIconCapRise = 1.3f, kIconCapHalf = 0.55f;
enum : std::uint8_t { kIconUp = 1, kIconDown = 2, kIconSides = 4 };
struct IconStick {
  int x0, y0, x1, y1;  // the picture's cell
  float cx, cy;        // the ball's centre
  float letterX;       // the letter's stem
  bool right;          // R (else L)
  std::uint8_t arrows;
};
constexpr IconStick kIconSticks[8] = {
    {54, 0, 77, 28, 63.5f, 15.5f, 71.5f, true, kIconDown},
    {54, 28, 78, 56, 63.5f, 43.5f, 71.5f, true, kIconUp},
    {0, 55, 25, 83, 11.5f, 71.5f, 18.5f, true, kIconSides},
    {52, 56, 76, 83, 66.5f, 71.5f, 54.5f, false, kIconDown},
    {52, 83, 76, 112, 66.5f, 99.5f, 54.5f, false, kIconUp},
    {26, 168, 50, 196, 40.5f, 183.5f, 28.5f, false, kIconUp | kIconDown},
    {26, 198, 52, 224, 40.5f, 211.5f, 28.5f, false, kIconSides},
    {26, 224, 52, 251, 37.5f, 239.5f, 45.5f, true, kIconUp | kIconDown},
};
struct IconPad { int x0, y0, x1, y1; float cx, cy; };
constexpr IconPad kIconPads[2] = {{77, 0, 104, 28, 90.5f, 14.5f}, {51, 141, 78, 168, 64.5f, 154.5f}};
constexpr IconPoint kIconMenuArrow[6] = {{2, 6}, {4.5f, 6}, {24, 12.8f}, {24, 14.6f}, {4.5f, 23}, {2, 23}};
constexpr IconPoint kIconBar[4] = {{1, 35}, {25, 35}, {25, 49}, {1, 49}};

// Signed distance to a polygon, inside positive.
inline float IconPolySd(const IconPoint* p, int n, float x, float y) {
  bool in = false;
  float m = 1e18f;
  for (int k = 0; k < n; ++k) {
    const IconPoint a = p[k], b = p[(k + 1) % n];
    const float ex = b.x - a.x, ey = b.y - a.y, wx = x - a.x, wy = y - a.y;
    const float t = std::clamp((wx * ex + wy * ey) / std::max(ex * ex + ey * ey, 1e-12f), 0.0f, 1.0f);
    m = std::min(m, (wx - ex * t) * (wx - ex * t) + (wy - ey * t) * (wy - ey * t));
    if ((a.y <= y) != (b.y <= y) && x < a.x + (y - a.y) * ex / ey) in = !in;
  }
  return in ? std::sqrt(m) : -std::sqrt(m);
}

// What the geometry says at (x, y). body: distance inside the shape that carries the black rim; arrow / letter: distance inside the
// white of the nearest arrow or letter (their black outline reaches kIconRim / kIconLetterRim farther out).
struct IconShape {
  bool drawn = false, texelWhite = false;
  float cap = 0;  // how dark the stick's cap ring is here, 0..1
  float body = -9.0f, arrow = -9.0f, letter = -9.0f;
  float sigmaX = 0.6f, sigmaY = 0.6f;  // of the shade's Gaussian
  float Sd() const { return std::max({body, arrow + kIconRim, letter + kIconLetterRim}); }
};

inline IconShape IconShapeAt(float x, float y) {
  IconShape s;
  const auto in = [&](int x0, int y0, int x1, int y1) {
    return x >= static_cast<float>(x0) && x < static_cast<float>(x1) && y >= static_cast<float>(y0) && y < static_cast<float>(y1);
  };
  const auto disc = [&](float cx, float cy, float r) { return r - std::sqrt((x - cx) * (x - cx) + (y - cy) * (y - cy)); };
  for (const IconPad& p : kIconPads)
    if (in(p.x0, p.y0, p.x1, p.y1)) {
      s.drawn = s.texelWhite = true;
      s.body = disc(p.cx, p.cy, kIconPadRadius);
      return s;
    }
  for (const IconStick& k : kIconSticks) {
    if (!in(k.x0, k.y0, k.x1, k.y1)) continue;
    s.drawn = true;
    s.body = disc(k.cx, k.cy, kIconBallRadius);
    if (k.arrows & kIconDown) s.body = std::min(s.body, k.cy + 5.5f - y);  // (the down arrow takes the collar's place)
    else s.body = std::max(s.body, disc(k.cx, k.cy + kIconCollarDrop, kIconCollarRadius));
    {
      const float dy = y - (k.cy - kIconCapRise), from = std::fabs(std::sqrt((x - k.cx) * (x - k.cx) + dy * dy) - kIconCapRadius);
      const float lit = 0.4f + 0.55f * std::clamp(0.5f + dy / (2 * kIconCapRadius), 0.0f, 1.0f);
      s.cap = lit * std::clamp((kIconCapHalf - from) / 0.3f + 0.5f, 0.0f, 1.0f);
    }
    const auto tri = [&](IconPoint a, IconPoint b, IconPoint c) {
      const IconPoint p[3] = {a, b, c};
      s.arrow = std::max(s.arrow, IconPolySd(p, 3, x, y));
    };
    if (k.arrows & kIconUp) tri({k.cx - 4.5f, k.cy - 7.5f}, {k.cx, k.cy - 12.8f}, {k.cx + 4.5f, k.cy - 7.5f});
    if (k.arrows & kIconDown) tri({k.cx - 4.5f, k.cy + 5.5f}, {k.cx + 4.5f, k.cy + 5.5f}, {k.cx, k.cy + 10.7f});
    if (k.arrows & kIconSides)
      for (const float side : {-1.0f, 1.0f})
        tri({k.cx + side * 6.5f, k.cy - 5.5f}, {k.cx + side * 10.5f, k.cy - 1.5f}, {k.cx + side * 6.5f, k.cy + 2.5f});
    const float sx = k.letterX, ty = k.cy - 13.5f;
    const auto bar = [&](float ax, float ay, float bx, float by) {
      const float ex = bx - ax, ey = by - ay, wx = x - sx - ax, wy = y - ty - ay;
      const float t = std::clamp((wx * ex + wy * ey) / std::max(ex * ex + ey * ey, 1e-12f), 0.0f, 1.0f);
      s.letter = std::max(s.letter, kIconLetterHalf - std::sqrt((wx - ex * t) * (wx - ex * t) + (wy - ey * t) * (wy - ey * t)));
    };
    bar(0, 0.5f, 0, 7.5f);
    if (k.right) {
      bar(0, 0.5f, 3, 0.5f), bar(3, 0.5f, 4, 1.5f), bar(4, 1.5f, 4, 3.5f), bar(4, 3.5f, 3, 4.5f), bar(3, 4.5f, 0, 4.5f);
      bar(2.3f, 4.5f, 4, 6.5f), bar(4, 6.5f, 4, 7.5f);
    } else {
      bar(0, 7.5f, 4, 7.5f);
    }
    return s;
  }
  if (in(0, 4, 26, 25)) {
    s.drawn = true;
    s.body = IconPolySd(kIconMenuArrow, 6, x, y);
  } else if (in(0, 33, 27, 51)) {
    s.drawn = true;
    s.body = IconPolySd(kIconBar, 4, x, y);
    s.sigmaX = 2.0f;  // (its shade runs in rows: a wide Gaussian along them takes the patches out)
  }
  return s;
}

// `rgba`: the atlas, w x h GS texels (r low byte); `opaque`: the body's alpha. `out`: w x h times kIconScale.
inline bool BuildIcons(const std::vector<std::uint32_t>& rgba, int w, int h, float opaque, std::vector<std::uint32_t>& out) {
  if (opaque <= 0 || rgba.size() < static_cast<std::size_t>(w) * h) return false;
  enum : std::uint8_t { kBody, kInk, kWhite, kAccent };
  std::vector<std::uint8_t> cls(static_cast<std::size_t>(w) * h, kBody);
  std::vector<float> cover(cls.size()), col(cls.size() * 3);
  float ink[3] = {0, 0, 0};
  int nInk = 0;
  for (std::size_t i = 0; i < cls.size(); ++i) {
    const std::uint32_t t = rgba[i];
    for (int k = 0; k < 3; ++k) col[i * 3 + k] = static_cast<float>((t >> (8 * k)) & 0xFF);
    cover[i] = std::min(1.0f, static_cast<float>(t >> 24) / opaque);
    const float *c = &col[i * 3], hi = std::max({c[0], c[1], c[2]}), lo = std::min({c[0], c[1], c[2]});
    if (cover[i] <= 0) continue;
    if (hi - lo > 50) cls[i] = kAccent;
    else if (hi < 12) cls[i] = kInk;
    else if (lo >= 170) cls[i] = kWhite;
    if (cls[i] == kInk) ++nInk, ink[0] += c[0], ink[1] += c[1], ink[2] += c[2];
  }
  for (int k = 0; k < 3; ++k) ink[k] /= static_cast<float>(std::max(nInk, 1));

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
      const IconShape shape = face ? IconShape{} : IconShapeAt(u, v);
      // B-spline of the coverage, and of the ink and white texels' share of it
      const float fu = u - 0.5f, fv = v - 0.5f;
      const int ix = static_cast<int>(std::floor(fu)), iy = static_cast<int>(std::floor(fv));
      float wx[4], wy[4], A = 0, I = 0, Wh = 0, mean[3] = {0, 0, 0}, whiteSum[3] = {0, 0, 0};
      spline(fu - static_cast<float>(ix), wx);
      spline(fv - static_cast<float>(iy), wy);
      for (int j = 0; j < 4; ++j)
        for (int i = 0; i < 4; ++i) {
          const int tx = std::clamp(ix - 1 + i, 0, w - 1), ty = std::clamp(iy - 1 + j, 0, h - 1);
          const std::size_t p = static_cast<std::size_t>(ty) * w + tx;
          const float a = wx[i] * wy[j] * cover[p];
          A += a;
          if (cls[p] == kInk) I += a;
          if (cls[p] == kWhite) {
            Wh += a;
            for (int k = 0; k < 3; ++k) whiteSum[k] += a * col[p * 3 + k];
          }
          for (int k = 0; k < 3; ++k) mean[k] += a * col[p * 3 + k];
        }
      float sd = (A - 0.5f) / 0.7f;
      if (face) sd = kIconDiscRadius - std::sqrt((u - face->cx) * (u - face->cx) + (v - face->cy) * (v - face->cy));
      if (shape.drawn) sd = shape.Sd();
      sd = std::clamp(sd, -2.0f, 2.0f);
      if (!shape.drawn && A <= 0 && (!face || sd <= -2.0f)) continue;

      // the body's shade: a Gaussian over body texels (a face button: also none of the symbol's, which is drawn again over it)
      const bool geometry = face || shape.drawn;
      const float sigmaX = face ? kIconFaceSigma : shape.drawn ? shape.sigmaX : kIconSigma;
      const float sigmaY = face ? kIconFaceSigma : shape.drawn ? shape.sigmaY : kIconSigma;
      float sum = 0, body[3] = {0, 0, 0};
      const int cx = static_cast<int>(std::floor(u)), cy = static_cast<int>(std::floor(v)), r = geometry ? 4 : 2;
      for (int ty = std::max(cy - r, 0); ty <= std::min(cy + r, h - 1); ++ty)
        for (int tx = std::max(cx - r, 0); tx <= std::min(cx + r, w - 1); ++tx) {
          const std::size_t p = static_cast<std::size_t>(ty) * w + tx;
          if (cover[p] <= 0 || cls[p] != kBody) continue;
          const float dx = static_cast<float>(tx) + 0.5f - u, dy = static_cast<float>(ty) + 0.5f - v;
          float g = std::exp(-dx * dx / (2 * sigmaX * sigmaX) - dy * dy / (2 * sigmaY * sigmaY));
          if (face && IconSymbolSd(*face, static_cast<float>(tx) + 0.5f, static_cast<float>(ty) + 0.5f) > -0.5f) continue;
          if (geometry) g += 0.02f * std::exp(-(dx * dx + dy * dy) / (2 * 2.5f * 2.5f));  // (where no texel is near: from farther away)
          g *= cover[p];
          sum += g;
          for (int k = 0; k < 3; ++k) body[k] += g * col[p * 3 + k];
        }
      float c[3];
      for (int k = 0; k < 3; ++k) c[k] = sum > 1e-4f ? body[k] / sum : mean[k] / std::max(A, 1e-4f);
      const auto toward = [&](const float* to, float amount) {
        for (int k = 0; k < 3; ++k) c[k] += (to[k] - c[k]) * amount;
      };
      const float full[3] = {255, 255, 255};
      float lift[3] = {255, 255, 255};  // the texels' white (222) lifted to what is drawn today (255); their greyer ones alike
      if (Wh > 1e-4f)
        for (int k = 0; k < 3; ++k) lift[k] = std::min(255.0f, whiteSum[k] / Wh * 255.0f / 222.0f);

      if (face) {
        const float dist = kIconDiscRadius - std::sqrt((u - face->cx) * (u - face->cx) + (v - face->cy) * (v - face->cy));
        toward(ink, 1 - smooth(kIconRim - 0.15f, kIconRim + 0.15f, dist));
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
          if (sym[2] > sym[0])  // the blue symbols: as bright as they are drawn today
            for (int k = 0; k < 3; ++k) sym[k] = std::min(255.0f, sym[k] * kIconBlueLift);
          const float shade = face->fade * std::clamp((u - face->sx) / face->half, 0.0f, 1.0f);
          for (int k = 0; k < 3; ++k) sym[k] += (c[k] - sym[k]) * shade;
          if (n) toward(sym, on);
        }
      } else if (shape.drawn) {
        if (shape.texelWhite && A > 1e-4f) toward(lift, smooth(0.34f, 0.54f, Wh / A));
        toward(ink, 1 - smooth(kIconRim - 0.15f, kIconRim + 0.15f, shape.body));
        toward(ink, shape.cap);
        toward(ink, smooth(-0.13f, 0.13f, shape.arrow + kIconRim));
        toward(full, smooth(-0.13f, 0.13f, shape.arrow));
        toward(ink, smooth(-0.13f, 0.13f, shape.letter + kIconLetterRim));
        toward(full, smooth(-0.13f, 0.13f, shape.letter));
      } else if (A > 1e-4f) {
        toward(ink, smooth(0.40f, 0.60f, I / A));
        toward(lift, smooth(0.34f, 0.54f, Wh / A));
      }
      std::uint32_t t = static_cast<std::uint32_t>(std::clamp(std::floor(128.0f + 64.0f * sd + 0.5f), 1.0f, 255.0f)) << 24;
      for (int k = 0; k < 3; ++k) t |= static_cast<std::uint32_t>(std::clamp(std::floor(c[k] + 0.5f), 0.0f, 255.0f)) << (8 * k);
      out[static_cast<std::size_t>(y) * W + x] = t;
    }
  return true;
}

}  // namespace texup
