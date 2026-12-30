// Classic image upscaling for texture packs (ADR 0018). See upscale.h.
#include "upscale.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <cstring>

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
void Pass(const std::vector<float>& in, std::vector<float>& out, int n, int count, int scale, bool horizontal, bool tent) {
  const int m = n * scale;
  const int lobes = tent ? 1 : kLobes;
  std::vector<std::vector<float>> weights(static_cast<std::size_t>(m));
  std::vector<int> first(static_cast<std::size_t>(m));
  for (int o = 0; o < m; ++o) {  // output o's centre in input coordinates
    const double c = (o + 0.5) / scale - 0.5;
    const int i0 = static_cast<int>(std::floor(c)) - lobes + 1;
    double sum = 0;
    std::vector<float>& w = weights[static_cast<std::size_t>(o)];
    for (int i = i0; i < i0 + 2 * lobes; ++i) {
      const double v = tent ? std::max(0.0, 1.0 - std::abs(c - i)) : Lanczos(c - i);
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

// One 2x step of the edge-directed filter (written from the idea of the EPX / Scale2x family, our own code): every texel
// becomes 2 x 2; a corner takes the colour of the neighbour on one side when the two neighbours around that corner agree
// and are not matched by the opposite pair, so that stairs along a diagonal edge are rounded and flat areas stay flat.
// Only colours the image already has are produced (the texels compare as whole BGRA values, alpha included).
std::vector<std::uint32_t> EdgeStep(const std::vector<std::uint32_t>& in, std::uint32_t w, std::uint32_t h) {
  std::vector<std::uint32_t> out(static_cast<std::size_t>(w) * 2 * h * 2);
  const auto at = [&](std::int64_t x, std::int64_t y) {
    return in[static_cast<std::size_t>(std::clamp<std::int64_t>(y, 0, static_cast<std::int64_t>(h) - 1)) * w +
              static_cast<std::size_t>(std::clamp<std::int64_t>(x, 0, static_cast<std::int64_t>(w) - 1))];
  };
  for (std::uint32_t y = 0; y < h; ++y)
    for (std::uint32_t x = 0; x < w; ++x) {
      const std::uint32_t p = at(x, y), up = at(x, static_cast<std::int64_t>(y) - 1), down = at(x, static_cast<std::int64_t>(y) + 1);
      const std::uint32_t left = at(static_cast<std::int64_t>(x) - 1, y), right = at(static_cast<std::int64_t>(x) + 1, y);
      std::uint32_t c[4] = {p, p, p, p};  // top-left, top-right, bottom-left, bottom-right
      if (left == up && left != down && up != right) c[0] = up;
      if (up == right && up != left && right != down) c[1] = right;
      if (down == left && down != right && left != up) c[2] = left;
      if (right == down && right != up && down != left) c[3] = down;
      const std::size_t o = static_cast<std::size_t>(y) * 2 * (static_cast<std::size_t>(w) * 2) + static_cast<std::size_t>(x) * 2;
      out[o] = c[0];
      out[o + 1] = c[1];
      out[o + static_cast<std::size_t>(w) * 2] = c[2];
      out[o + static_cast<std::size_t>(w) * 2 + 1] = c[3];
    }
  return out;
}

}  // namespace

void Sharpen(std::vector<std::uint32_t>& bgra, std::uint32_t w, std::uint32_t h, float amount) {
  if (w < 3 || h < 3 || amount <= 0 || bgra.size() < static_cast<std::size_t>(w) * h) return;
  const std::vector<std::uint32_t> src = bgra;
  for (std::uint32_t y = 0; y < h; ++y)
    for (std::uint32_t x = 0; x < w; ++x) {
      const std::size_t i = static_cast<std::size_t>(y) * w + x;
      std::uint32_t v = src[i] & 0xFF000000u;
      for (int ch = 0; ch < 3; ++ch) {
        float sum = 0;
        for (int dy = -1; dy <= 1; ++dy)
          for (int dx = -1; dx <= 1; ++dx) {
            const auto nx = static_cast<std::size_t>(std::clamp<std::int64_t>(static_cast<std::int64_t>(x) + dx, 0, static_cast<std::int64_t>(w) - 1));
            const auto ny = static_cast<std::size_t>(std::clamp<std::int64_t>(static_cast<std::int64_t>(y) + dy, 0, static_cast<std::int64_t>(h) - 1));
            sum += static_cast<float>((src[ny * w + nx] >> (ch * 8)) & 0xFF);
          }
        const float c = static_cast<float>((src[i] >> (ch * 8)) & 0xFF);
        v |= static_cast<std::uint32_t>(std::clamp(std::lround(c + (c - sum / 9.0f) * amount), 0L, 255L)) << (ch * 8);
      }
      bgra[i] = v;
    }
}

std::vector<std::uint32_t> Upscale(const std::vector<std::uint32_t>& bgra, std::uint32_t w, std::uint32_t h, std::uint32_t scale, Filter filter) {
  if (filter == Filter::Edge && scale > 1) {
    std::vector<std::uint32_t> cur = bgra;
    std::uint32_t cw = w, ch = h;
    for (std::uint32_t k = 1; k < scale; k <<= 1) {
      cur = EdgeStep(cur, cw, ch);
      cw *= 2;
      ch *= 2;
    }
    return cur;
  }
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
  const bool tent = filter == Filter::Bilinear;
  Pass(a, b, static_cast<int>(w), static_cast<int>(h), static_cast<int>(scale), true, tent);    // (w * scale) x h, rows
  Pass(b, a, static_cast<int>(h), static_cast<int>(ow), static_cast<int>(scale), false, tent);  // columns of the result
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

bool HiddenColourIsPicture(const std::vector<std::uint32_t>& bgra, std::uint32_t w, std::uint32_t h) {
  std::size_t hidden = 0, pairs = 0, differ = 0;
  const auto apart = [](std::uint32_t a, std::uint32_t b) {
    for (int c = 0; c < 3; ++c)
      if (std::abs(static_cast<int>((a >> (c * 8)) & 0xFF) - static_cast<int>((b >> (c * 8)) & 0xFF)) > 4) return true;
    return false;
  };
  for (std::uint32_t y = 0; y < h; ++y)
    for (std::uint32_t x = 0; x < w; ++x) {
      const std::size_t i = static_cast<std::size_t>(y) * w + x;
      if (i >= bgra.size() || (bgra[i] >> 24) != 0) continue;
      ++hidden;
      for (const std::size_t j : {x + 1 < w ? i + 1 : i, y + 1 < h ? i + w : i})
        if (j != i && j < bgra.size() && (bgra[j] >> 24) == 0) {
          ++pairs;
          differ += apart(bgra[i], bgra[j]) ? 1 : 0;
        }
    }
  return hidden >= 64 && pairs > 0 && differ * 4 >= pairs;
}

std::vector<std::uint32_t> OpaqueFilled(const std::vector<std::uint32_t>& bgra, std::uint32_t w, std::uint32_t h) {
  std::vector<std::uint32_t> out(bgra.size());
  std::vector<std::uint8_t> known(bgra.size());
  std::size_t missing = 0;
  for (std::size_t i = 0; i < bgra.size(); ++i) {
    known[i] = (bgra[i] >> 24) != 0;
    out[i] = bgra[i] | 0xFF000000u;
    missing += known[i] ? 0 : 1;
  }
  if (missing == bgra.size()) return out;  // (nothing visible: keep the plain colours)
  if (HiddenColourIsPicture(bgra, w, h)) return out;  // (the game may draw it: kept as it is)
  std::vector<std::uint8_t> next;
  while (missing) {  // one ring of texels per round: the average colour of their known 4-neighbours
    next = known;
    for (std::uint32_t y = 0; y < h; ++y)
      for (std::uint32_t x = 0; x < w; ++x) {
        const std::size_t i = static_cast<std::size_t>(y) * w + x;
        if (known[i]) continue;
        std::uint32_t sum[3] = {}, n = 0;
        const auto take = [&](std::size_t j) {
          if (!known[j]) return;
          for (int c = 0; c < 3; ++c) sum[c] += (out[j] >> (c * 8)) & 0xFF;
          ++n;
        };
        if (x > 0) take(i - 1);
        if (x + 1 < w) take(i + 1);
        if (y > 0) take(i - w);
        if (y + 1 < h) take(i + w);
        if (!n) continue;
        std::uint32_t v = 0xFF000000u;
        for (int c = 0; c < 3; ++c) v |= ((sum[c] + n / 2) / n) << (c * 8);
        out[i] = v;
        next[i] = 1;
        --missing;
      }
    known.swap(next);
  }
  return out;
}

std::vector<std::uint32_t> WithAlpha(const std::vector<std::uint32_t>& rgb, const std::vector<std::uint32_t>& alpha) {
  std::vector<std::uint32_t> out(rgb.size());
  for (std::size_t i = 0; i < rgb.size(); ++i) out[i] = (rgb[i] & 0xFFFFFFu) | (alpha[i] & 0xFF000000u);
  return out;
}

std::vector<std::uint32_t> Half(const std::vector<std::uint32_t>& bgra, std::uint32_t w, std::uint32_t h) {
  const std::uint32_t hw = std::max(1u, w / 2), hh = std::max(1u, h / 2);
  std::vector<std::uint32_t> out(static_cast<std::size_t>(hw) * hh);
  for (std::uint32_t y = 0; y < hh; ++y)
    for (std::uint32_t x = 0; x < hw; ++x) {
      const std::uint32_t x1 = std::min(2 * x + 1, w - 1), y1 = std::min(2 * y + 1, h - 1);
      const std::uint32_t t[4] = {bgra[static_cast<std::size_t>(2 * y) * w + 2 * x], bgra[static_cast<std::size_t>(2 * y) * w + x1],
                                  bgra[static_cast<std::size_t>(y1) * w + 2 * x], bgra[static_cast<std::size_t>(y1) * w + x1]};
      std::uint32_t v = 0;
      for (int c = 0; c < 4; ++c) {
        const std::uint32_t s = ((t[0] >> (c * 8)) & 0xFF) + ((t[1] >> (c * 8)) & 0xFF) + ((t[2] >> (c * 8)) & 0xFF) + ((t[3] >> (c * 8)) & 0xFF);
        v |= ((s + 2) / 4) << (c * 8);
      }
      out[static_cast<std::size_t>(y) * hw + x] = v;
    }
  return out;
}

Kind Classify(const std::vector<std::uint32_t>& bgra, std::uint32_t w, std::uint32_t h, KindStats* stats) {
  std::size_t pairs = 0, equal = 0, clear = 0, partial = 0;
  for (std::uint32_t y = 0; y < h; ++y)
    for (std::uint32_t x = 0; x < w; ++x) {
      const std::uint32_t v = bgra[static_cast<std::size_t>(y) * w + x];
      if ((v >> 24) == 0) {
        ++clear;
        continue;
      }
      if ((v >> 24) < 192) ++partial;  // (clearly see-through: some textures carry a uniform alpha just under opaque)
      const auto pair = [&](std::uint32_t o) {
        if ((o >> 24) == 0) return;
        ++pairs;
        equal += o == v ? 1 : 0;
      };
      if (x + 1 < w) pair(bgra[static_cast<std::size_t>(y) * w + x + 1]);
      if (y + 1 < h) pair(bgra[static_cast<std::size_t>(y + 1) * w + x]);
    }
  KindStats s;
  s.equalNeighbours = pairs ? static_cast<double>(equal) / static_cast<double>(pairs) : 1.0;
  s.transparent = bgra.empty() ? 0 : static_cast<double>(clear) / static_cast<double>(bgra.size());
  s.partial = bgra.empty() ? 0 : static_cast<double>(partial) / static_cast<double>(bgra.size());
  if (stats) *stats = s;
  return s.equalNeighbours >= 0.6 || s.partial >= 0.25 ? Kind::Flat : Kind::Photo;
}

void Mark(std::vector<std::uint32_t>& bgra, std::uint32_t w, std::uint32_t h, std::uint32_t thickness) {
  for (std::uint32_t y = 0; y < h; ++y)
    for (std::uint32_t x = 0; x < w; ++x)
      if (x < thickness || y < thickness || x + thickness >= w || y + thickness >= h) bgra[static_cast<std::size_t>(y) * w + x] = 0xFFFF00FFu;
}

// ---- few-colour flat art ----
namespace {

constexpr int kFewMax = 8;
constexpr std::uint32_t kFewAlphaCut = 16;  // texels below this are not part of the art
constexpr int kFewRadius = 16;              // per channel: texels this close share one palette colour
constexpr std::uint64_t kFewMaxOut = 64'000'000;

using Chan8 = std::array<int, kFewMax>;

struct FewPalette {
  int n = 0;
  Chan8 c[3] = {};   // palette colours: 0 blue, 1 green, 2 red
  Chan8 alpha = {};  // the colour's own opacity (its largest texel alpha): coverage = texel alpha / this
};

int Channel8(std::uint32_t v, int c) { return static_cast<int>((v >> (c * 8)) & 0xFF); }

int NearestColour(std::uint32_t v, int n, const Chan8* c) {
  int best = 0;
  std::int64_t bestD = INT64_MAX;
  for (int p = 0; p < n; ++p) {
    std::int64_t d = 0;
    for (int k = 0; k < 3; ++k) {
      const std::int64_t e = Channel8(v, k) - c[k][static_cast<std::size_t>(p)];
      d += e * e;
    }
    if (d < bestD) {
      bestD = d;
      best = p;
    }
  }
  return best;
}

// Greedy scan-order clustering (deterministic), then every visible texel goes to the nearest cluster mean. idx: palette index or -1.
bool BuildFew(const std::vector<std::uint32_t>& bgra, std::uint32_t w, std::uint32_t h, int maxColours, FewPalette& pal, std::vector<std::int8_t>& idx, int radius = kFewRadius) {
  pal = FewPalette{};
  if (w == 0 || h == 0 || maxColours < 1 || bgra.size() < static_cast<std::size_t>(w) * h) return false;
  maxColours = std::min(maxColours, kFewMax);
  const std::size_t count = static_cast<std::size_t>(w) * h;
  Chan8 seed[3] = {};
  for (std::size_t i = 0; i < count; ++i) {
    const std::uint32_t v = bgra[i];
    if ((v >> 24) < kFewAlphaCut) continue;
    bool found = false;
    for (int p = 0; p < pal.n && !found; ++p) {
      found = true;
      for (int k = 0; k < 3; ++k) found = found && std::abs(Channel8(v, k) - seed[k][static_cast<std::size_t>(p)]) <= radius;
    }
    if (found) continue;
    if (pal.n >= maxColours) return false;
    for (int k = 0; k < 3; ++k) seed[k][static_cast<std::size_t>(pal.n)] = Channel8(v, k);
    ++pal.n;
  }
  if (pal.n == 0) return false;
  std::int64_t sum[3][kFewMax] = {}, members[kFewMax] = {};
  for (std::size_t i = 0; i < count; ++i) {  // the mean of each seed's texels
    const std::uint32_t v = bgra[i];
    if ((v >> 24) < kFewAlphaCut) continue;
    const std::size_t p = static_cast<std::size_t>(NearestColour(v, pal.n, seed));
    for (int k = 0; k < 3; ++k) sum[k][p] += Channel8(v, k);
    ++members[p];
  }
  for (std::size_t p = 0; p < static_cast<std::size_t>(pal.n); ++p)
    for (int k = 0; k < 3; ++k) pal.c[k][p] = members[p] ? static_cast<int>((sum[k][p] + members[p] / 2) / members[p]) : seed[k][p];
  idx.assign(count, -1);
  for (std::size_t i = 0; i < count; ++i) {
    const std::uint32_t v = bgra[i];
    if ((v >> 24) < kFewAlphaCut) continue;
    const int p = NearestColour(v, pal.n, pal.c);
    idx[i] = static_cast<std::int8_t>(p);
    pal.alpha[static_cast<std::size_t>(p)] = std::max(pal.alpha[static_cast<std::size_t>(p)], static_cast<int>(v >> 24));
  }
  return true;
}

// smoothstep(0.5 - width, 0.5 + width, x): a transition 2 * width wide in the units of x.
float Narrow(float x, float width) {
  const float t = std::clamp((x - (0.5f - width)) / (2.0f * width), 0.0f, 1.0f);
  return t * t * (3.0f - 2.0f * t);
}

}  // namespace

namespace {
// More than kFewRealColours distinct visible colours (alpha apart): shading, not flat art. A dark ramp's steps are all within
// kFewRadius of a few seeds (0..47 merged into four), and rendered as flat art it came out as bands.
constexpr std::size_t kFewRealColours = 32;
bool TooManyColours(const std::vector<std::uint32_t>& bgra, std::uint32_t w, std::uint32_t h) {
  const std::size_t count = static_cast<std::size_t>(w) * h;
  if (bgra.size() < count) return false;  // (BuildFew refuses it)
  std::array<std::uint32_t, kFewRealColours> seen{};
  std::size_t n = 0;
  for (std::size_t i = 0; i < count; ++i) {
    if ((bgra[i] >> 24) < kFewAlphaCut) continue;
    const std::uint32_t c = bgra[i] & 0xFFFFFFu;
    const auto end = seen.begin() + static_cast<std::ptrdiff_t>(n);
    if (std::find(seen.begin(), end, c) != end) continue;
    if (n == kFewRealColours) return true;
    seen[n++] = c;
  }
  return false;
}
}  // namespace

bool IsFewColourFlat(const std::vector<std::uint32_t>& bgra, std::uint32_t w, std::uint32_t h, int maxColours) {
  if (TooManyColours(bgra, w, h)) return false;
  FewPalette pal;
  std::vector<std::int8_t> idx;
  return BuildFew(bgra, w, h, maxColours, pal, idx);
}

namespace {
// The vector-style render of a palette-indexed image (see UpscaleFewColour).
void BSpline(float t, float wgt[4]) {
  const float t2 = t * t, t3 = t2 * t, s = 1.0f - t;
  wgt[0] = s * s * s / 6.0f;
  wgt[1] = (3.0f * t3 - 6.0f * t2 + 4.0f) / 6.0f;
  wgt[2] = (-3.0f * t3 + 3.0f * t2 + 3.0f * t + 1.0f) / 6.0f;
  wgt[3] = t3 / 6.0f;
}

// spline: the coverage masks are 4 x 4 cubic B-spline fields (C2, no texel-shaped isolines) cut 0.375 / scale wide; otherwise bilinear, 0.5 / scale.
void RenderFew(const std::vector<std::uint32_t>& bgra, std::uint32_t w, std::uint32_t h, std::uint32_t scale, const FewPalette& pal,
               const std::vector<std::int8_t>& idx, std::vector<std::uint32_t>& out, bool spline = false) {
  const std::size_t ow = static_cast<std::size_t>(w) * scale, oh = static_cast<std::size_t>(h) * scale;
  const float width = (spline ? 0.375f : 0.5f) / static_cast<float>(scale);  // (the mask changes by 1 / scale across one output pixel: a transition of 2 * width is that wide)
  std::vector<std::uint32_t> res(ow * oh, 0);
  for (std::size_t oy = 0; oy < oh; ++oy) {
    const float v = (static_cast<float>(oy) + 0.5f) / static_cast<float>(scale) - 0.5f;
    const int y0 = static_cast<int>(std::floor(v));
    const float fy = v - static_cast<float>(y0);
    for (std::size_t ox = 0; ox < ow; ++ox) {
      const float u = (static_cast<float>(ox) + 0.5f) / static_cast<float>(scale) - 0.5f;
      const int x0 = static_cast<int>(std::floor(u));
      const float fx = u - static_cast<float>(x0);
      float m[kFewMax] = {};  // per colour: coverage (texel alpha relative to the colour's own opacity)
      float bx[4] = {}, by[4] = {};
      if (spline) {
        BSpline(fx, bx);
        BSpline(fy, by);
      }
      const int taps = spline ? 16 : 4, side = spline ? 4 : 2, first = spline ? -1 : 0;
      for (int k = 0; k < taps; ++k) {
        const int tx = k % side, ty = k / side;
        const int sx = std::clamp(x0 + first + tx, 0, static_cast<int>(w) - 1), sy = std::clamp(y0 + first + ty, 0, static_cast<int>(h) - 1);
        const std::size_t at = static_cast<std::size_t>(sy) * w + static_cast<std::size_t>(sx);
        const int p = idx[at];
        if (p < 0) continue;
        const float wt = spline ? bx[tx] * by[ty] : (tx ? fx : 1.0f - fx) * (ty ? fy : 1.0f - fy);
        m[p] += wt * std::min(1.0f, static_cast<float>(bgra[at] >> 24) / static_cast<float>(pal.alpha[static_cast<std::size_t>(p)]));
      }
      float total = 0;
      int best = 0;
      for (int p = 0; p < pal.n; ++p) {
        total += m[p];
        if (m[p] > m[best]) best = p;
      }
      if (total <= 1e-6f) continue;  // (nowhere near the art: transparent black, as the source)
      const float cover = Narrow(std::min(total, 1.0f), width);
      float wsum = 0, cc[3] = {}, ca = 0;
      for (int p = 0; p < pal.n; ++p) {  // colour: the shares cut the same narrow way, so two colours meet over about one output pixel
        const float s = Narrow(m[p] / total, width);
        wsum += s;
        for (int k = 0; k < 3; ++k) cc[k] += s * static_cast<float>(pal.c[k][static_cast<std::size_t>(p)]);
        ca += s * static_cast<float>(pal.alpha[static_cast<std::size_t>(p)]);
      }
      if (wsum <= 1e-6f) {  // (no colour clearly leads: the strongest one)
        for (int k = 0; k < 3; ++k) cc[k] = static_cast<float>(pal.c[k][static_cast<std::size_t>(best)]);
        ca = static_cast<float>(pal.alpha[static_cast<std::size_t>(best)]);
        wsum = 1.0f;
      }
      const auto byte = [wsum](float x) { return static_cast<std::uint32_t>(std::clamp(std::lround(x / wsum), 0L, 255L)); };
      res[oy * ow + ox] = (byte(cover * ca) << 24) | (byte(cc[2]) << 16) | (byte(cc[1]) << 8) | byte(cc[0]);
    }
  }
  out = std::move(res);
}

// Glyph art: font and UI-text textures whose antialiasing is a ramp between a few inks (fill, outline, shadow) and a coverage ramp in
// alpha. The ramp's in-between greys merge into the nearest ink (wide palette radius), so the fill/outline boundary becomes one
// crisp transition instead of a stack of one-texel bands.
constexpr int kGlyphRadius = 56;
constexpr int kGlyphMaxInks = 5;
constexpr std::uint32_t kGlyphMaxSide = 1024;
constexpr double kGlyphMinClear = 0.10;   // cut-out art: at least this share of fully transparent texels
constexpr double kGlyphMinVisible = 0.01;  // and something there
constexpr std::uint32_t kGlyphSolidAlpha = 240;
constexpr int kGlyphInkTolerance = 20;     // per channel
constexpr int kGlyphBright = 176;          // an ink this bright (largest channel) ...
constexpr double kGlyphMinInkShare = 0.10; // ... holding at least this share of the visible texels marks text
constexpr double kGlyphMinNear = 0.80;     // share of the visible texels within the tolerance of their ink
constexpr double kGlyphMaxSoft = 0.35;    // of the visible texels, at most this share is partly transparent (16..239)

}  // namespace

namespace {
// Alpha-defined silhouette art whose colours are a gradient (an orange label with a dark outline): the few-ink test fails, but the
// glyph renderer's mode 2 (alpha cut + alpha-weighted B-spline colour) draws it smoothly and keeps the gradient. Accepts only text-like
// colours among the solid texels: a bright fill (some channel >= 130, a fifth of them) inside a dark outline (all channels <= 90, 8 %).
constexpr int kSilFill = 130, kSilDark = 90;
constexpr double kSilMinFill = 0.20, kSilMinDark = 0.08;

bool SilhouetteGlyph(const std::vector<std::uint32_t>& bgra, std::size_t count, GlyphInks& out) {
  std::size_t solid = 0, fill = 0, dark = 0;
  for (std::size_t i = 0; i < count; ++i) {
    if ((bgra[i] >> 24) < kGlyphSolidAlpha) continue;
    ++solid;
    const int m = std::max({Channel8(bgra[i], 0), Channel8(bgra[i], 1), Channel8(bgra[i], 2)});
    fill += m >= kSilFill ? 1 : 0;
    dark += m <= kSilDark ? 1 : 0;
  }
  if (solid == 0 || static_cast<double>(fill) < kSilMinFill * static_cast<double>(solid) || static_cast<double>(dark) < kSilMinDark * static_cast<double>(solid)) return false;
  out = GlyphInks{};
  out.mode = 2;
  return true;
}
}  // namespace

static bool ClassifyInks(const std::vector<std::uint32_t>& bgra, std::uint32_t w, std::uint32_t h, GlyphInks& out);

// Mode 3 (UI art: logos, button legends): any cut-out art on a UI primitive, soft glows allowed. The caller's gate (screen-space UI)
// keeps the 3D world out; here only the cut-out shape is required.
static bool UiArtGlyph(std::size_t clear, std::size_t visible, std::size_t count, GlyphInks& out) {
  if (static_cast<double>(clear) < kGlyphMinClear * static_cast<double>(count) || static_cast<double>(visible) < kGlyphMinVisible * static_cast<double>(count)) return false;
  out = GlyphInks{};
  out.mode = 3;
  return true;
}

bool ClassifyGlyph(const std::vector<std::uint32_t>& bgra, std::uint32_t w, std::uint32_t h, GlyphInks& out, bool uiArt) {
  out = GlyphInks{};
  if (ClassifyInks(bgra, w, h, out)) return true;
  out = GlyphInks{};
  if (w < 8 || h < 8 || w > kGlyphMaxSide || h > kGlyphMaxSide || bgra.size() < static_cast<std::size_t>(w) * h) return false;
  const std::size_t count = static_cast<std::size_t>(w) * h;
  std::size_t clear = 0, visible = 0, soft = 0;
  for (std::size_t i = 0; i < count; ++i) {
    const std::uint32_t a = bgra[i] >> 24;
    clear += a < kFewAlphaCut ? 1 : 0;
    visible += a >= kFewAlphaCut ? 1 : 0;
    soft += a >= kFewAlphaCut && a < kGlyphSolidAlpha ? 1 : 0;
  }
  if (static_cast<double>(clear) < kGlyphMinClear * static_cast<double>(count) || static_cast<double>(visible) < kGlyphMinVisible * static_cast<double>(count) ||
      static_cast<double>(soft) > kGlyphMaxSoft * static_cast<double>(visible)) {
    return uiArt && UiArtGlyph(clear, visible, count, out);  // (glows and flares: more soft texels than text has)
  }
  if (SilhouetteGlyph(bgra, count, out)) return true;
  return uiArt && UiArtGlyph(clear, visible, count, out);
}

static bool ClassifyInks(const std::vector<std::uint32_t>& bgra, std::uint32_t w, std::uint32_t h, GlyphInks& out) {
  if (w < 8 || h < 8 || w > kGlyphMaxSide || h > kGlyphMaxSide || bgra.size() < static_cast<std::size_t>(w) * h) return false;
  std::size_t clear = 0, visible = 0, soft = 0;
  const std::size_t count = static_cast<std::size_t>(w) * h;
  for (std::size_t i = 0; i < count; ++i) {
    const std::uint32_t a = bgra[i] >> 24;
    clear += a < kFewAlphaCut ? 1 : 0;
    visible += a >= kFewAlphaCut ? 1 : 0;
    soft += a >= kFewAlphaCut && a < kGlyphSolidAlpha ? 1 : 0;
  }
  if (static_cast<double>(clear) < kGlyphMinClear * static_cast<double>(count) || static_cast<double>(visible) < kGlyphMinVisible * static_cast<double>(count)) return false;
  // the antialiasing ramp is a thin rim: a texture mostly see-through (smoke, glows, soft sprites) is not glyph art
  if (static_cast<double>(soft) > kGlyphMaxSoft * static_cast<double>(visible)) return false;
  FewPalette pal;
  std::vector<std::int8_t> idx;
  if (!BuildFew(bgra, w, h, kGlyphMaxInks, pal, idx, kGlyphRadius)) return false;
  // inks are flat: nearly every visible texel sits close to its ink (the antialiasing ramp between two inks is a thin minority);
  // foliage, wheels and other shaded art merge into a few inks only through the wide radius and fail here
  std::size_t near = 0, share[kFewMax] = {};
  for (std::size_t i = 0; i < count; ++i) {
    if (idx[i] < 0) continue;
    ++share[idx[i]];
    int worst = 0;
    for (int k = 0; k < 3; ++k) worst = std::max(worst, std::abs(Channel8(bgra[i], k) - pal.c[k][static_cast<std::size_t>(idx[i])]));
    near += worst <= kGlyphInkTolerance ? 1 : 0;
  }
  if (static_cast<double>(near) < kGlyphMinNear * static_cast<double>(visible)) return false;
  // text is drawn in a bright fill (white, yellow, orange) over a dark outline: some ink holding a tenth of the visible texels is bright;
  // dark foliage, tyres and shadows are not
  int hi = -1, lo = -1;
  const auto bright = [&](std::size_t u) { return pal.c[0][u] + pal.c[1][u] + pal.c[2][u]; };
  for (int p = 0; p < pal.n; ++p) {
    const std::size_t u = static_cast<std::size_t>(p);
    if (static_cast<double>(share[u]) >= kGlyphMinInkShare * static_cast<double>(visible) && std::max({pal.c[0][u], pal.c[1][u], pal.c[2][u]}) >= kGlyphBright &&
        (hi < 0 || bright(u) > bright(static_cast<std::size_t>(hi))))
      hi = p;
  }
  if (hi < 0) return false;
  for (int p = 0; p < pal.n; ++p) {
    const std::size_t u = static_cast<std::size_t>(p);
    if (p != hi && static_cast<double>(share[u]) >= 0.05 * static_cast<double>(visible) && (lo < 0 || bright(u) < bright(static_cast<std::size_t>(lo)))) lo = p;
  }
  const std::size_t uh = static_cast<std::size_t>(hi);
  for (std::size_t k = 0; k < 3; ++k) {
    out.hi[k] = static_cast<std::uint8_t>(std::clamp(pal.c[k][uh], 0, 255));
    out.lo[k] = out.hi[k];
  }
  out.mode = 2;
  if (lo >= 0) {
    const std::size_t ul = static_cast<std::size_t>(lo);
    for (std::size_t k = 0; k < 3; ++k) out.lo[k] = static_cast<std::uint8_t>(std::clamp(pal.c[k][ul], 0, 255));
    if (static_cast<double>(share[ul] + share[uh]) >= 0.85 * static_cast<double>(visible)) out.mode = 1;
  }
  return true;
}

bool IsGlyph(const std::vector<std::uint32_t>& bgra, std::uint32_t w, std::uint32_t h) {
  GlyphInks ink;
  return ClassifyGlyph(bgra, w, h, ink);
}

namespace {
constexpr float kGlyphSplineHalf = 0.375f;  // cut half width in output pixels (the GPU scales it by the texels per output pixel)
// Solid fill / square corners (v0.5.5): the cut sits at kGlyphCut (was 0.5) of the capped alpha field, so the fill saturates sooner and a
// convex corner (field ~0.25 at the corner point) is rounded less. 0.47 is the limit of the edge-position tests (0.46 moves a straight
// edge out by more than 0.8 output pixel at 8x). GlyphSample in gs_gpu.cpp uses the same number.
constexpr float kGlyphCut = 0.47f;

float Smooth(float e0, float e1, float x) {
  const float t = std::clamp((x - e0) / (e1 - e0), 0.0f, 1.0f);
  return t * t * (3.0f - 2.0f * t);
}
}  // namespace

std::uint32_t GlyphSampleCpu(const std::vector<std::uint32_t>& px, std::uint32_t w, std::uint32_t h, float u, float v, const GlyphInks& ink,
                             float opaque, float hw, const int* rect) {
  if (w == 0 || h == 0 || ink.mode == 0 || opaque <= 0.0f || px.size() < static_cast<std::size_t>(w) * h) return 0;
  const int x0 = rect ? rect[0] : 0, y0 = rect ? rect[1] : 0;
  const int x1 = rect ? rect[2] : static_cast<int>(w) - 1, y1 = rect ? rect[3] : static_cast<int>(h) - 1;
  const float fu = u - 0.5f, fv = v - 0.5f;
  const float flx = std::floor(fu), fly = std::floor(fv);
  float wx[4], wy[4];
  BSpline(fu - flx, wx);
  BSpline(fv - fly, wy);
  const int bx = static_cast<int>(flx) - 1, by = static_cast<int>(fly) - 1;
  float d[3], dd = 0;
  for (int k = 0; k < 3; ++k) {
    d[k] = static_cast<float>(ink.hi[k]) - static_cast<float>(ink.lo[k]);
    dd += d[k] * d[k];
  }
  dd = std::max(dd, 1.0f);
  float A = 0, Sw = 0, S = 0, C[3] = {};
  for (int j = 0; j < 4; ++j)
    for (int i = 0; i < 4; ++i) {
      const int sx = std::clamp(std::clamp(bx + i, x0, x1), 0, static_cast<int>(w) - 1);
      const int sy = std::clamp(std::clamp(by + j, y0, y1), 0, static_cast<int>(h) - 1);
      const std::uint32_t t = px[static_cast<std::size_t>(sy) * w + static_cast<std::size_t>(sx)];
      const float wa = wx[i] * wy[j] * std::min(static_cast<float>(t >> 24), opaque);
      A += wa;
      Sw += wa;
      float dot = 0;
      for (int k = 0; k < 3; ++k) {
        const float c = static_cast<float>((t >> (8 * k)) & 0xFF);
        dot += (c - static_cast<float>(ink.lo[k])) * d[k];
        C[k] += wa * c;
      }
      S += wa * std::clamp(dot / dd, 0.0f, 1.0f);
    }
  if (Sw < 1e-3f) return 0;
  const float cov = Smooth(kGlyphCut - hw, kGlyphCut + hw, A / opaque);
  const float mix = Smooth(0.5f - hw, 0.5f + hw, S / Sw);
  float rgb[3];
  for (int k = 0; k < 3; ++k) rgb[k] = ink.mode == 1 ? static_cast<float>(ink.lo[k]) + d[k] * mix : C[k] / Sw;
  const auto byte = [](float x) { return static_cast<std::uint32_t>(std::clamp(std::floor(x + 0.5f), 0.0f, 255.0f)); };
  return (byte(cov * opaque) << 24) | (byte(rgb[2]) << 16) | (byte(rgb[1]) << 8) | byte(rgb[0]);
}

namespace {
void CatmullRom(float t, float w[4]) {
  const float t2 = t * t, t3 = t2 * t;
  w[0] = 0.5f * (-t3 + 2 * t2 - t);
  w[1] = 0.5f * (3 * t3 - 5 * t2 + 2);
  w[2] = 0.5f * (-3 * t3 + 4 * t2 + t);
  w[3] = 0.5f * (t3 - t2);
}
float Lum(const float* c) { return 0.299f * c[0] + 0.587f * c[1] + 0.114f * c[2]; }
}  // namespace

// Mode 3 (UI art), mirrored by the GPU's UiArtSample: see upscale.h.
std::uint32_t UiArtSampleCpu(const std::vector<std::uint32_t>& px, std::uint32_t w, std::uint32_t h, float u, float v, float opaque, float hw,
                             const int* rect) {
  if (w == 0 || h == 0 || opaque <= 0.0f || px.size() < static_cast<std::size_t>(w) * h) return 0;
  const int x0 = rect ? rect[0] : 0, y0 = rect ? rect[1] : 0;
  const int x1 = rect ? rect[2] : static_cast<int>(w) - 1, y1 = rect ? rect[3] : static_cast<int>(h) - 1;
  const float fu = u - 0.5f, fv = v - 0.5f;
  const float flx = std::floor(fu), fly = std::floor(fv);
  float bx[4], by[4], cx[4], cy[4];
  BSpline(fu - flx, bx);
  BSpline(fv - fly, by);
  CatmullRom(fu - flx, cx);
  CatmullRom(fv - fly, cy);
  const int ox = static_cast<int>(flx) - 1, oy = static_cast<int>(fly) - 1;
  float a[16], c[16][3], L[16], wb[16], wc[16];
  for (int j = 0; j < 4; ++j)
    for (int i = 0; i < 4; ++i) {
      const int sx = std::clamp(std::clamp(ox + i, x0, x1), 0, static_cast<int>(w) - 1);
      const int sy = std::clamp(std::clamp(oy + j, y0, y1), 0, static_cast<int>(h) - 1);
      const std::uint32_t t = px[static_cast<std::size_t>(sy) * w + static_cast<std::size_t>(sx)];
      const int k = j * 4 + i;
      a[k] = std::min(static_cast<float>(t >> 24), opaque);
      for (int q = 0; q < 3; ++q) c[k][q] = static_cast<float>((t >> (8 * q)) & 0xFF);
      L[k] = Lum(c[k]);
      wb[k] = bx[i] * by[j];
      wc[k] = cx[i] * cy[j];
    }
  float aS = 0, aC = 0;
  for (int k = 0; k < 16; ++k) {
    aS += wb[k] * a[k];
    aC += wc[k] * a[k];
  }
  if (aS < 1e-3f * opaque) return 0;
  // central 2x2 (taps 5, 6, 9, 10): alpha range and visible colour range
  const int cen[4] = {5, 6, 9, 10};
  float amin = a[5], amax = a[5];
  for (const int k : cen) amin = std::min(amin, a[k]), amax = std::max(amax, a[k]);
  aC = std::clamp(aC, amin, amax);
  const float e = (amax - amin) / opaque;
  const float cut = Smooth(0.5f - hw, 0.5f + hw, aS / opaque) * opaque;
  const float alpha = aC + (cut - aC) * Smooth(0.6f, 0.9f, e);
  // colour: Catmull-Rom of the alpha-weighted colour, held inside the central visible texels' range
  float cn[3] = {1e9f, 1e9f, 1e9f}, cxm[3] = {-1e9f, -1e9f, -1e9f};
  int nvis = 0;
  for (const int k : cen)
    if (a[k] >= 0.06f * opaque) {
      ++nvis;
      for (int q = 0; q < 3; ++q) cn[q] = std::min(cn[q], c[k][q]), cxm[q] = std::max(cxm[q], c[k][q]);
    }
  if (nvis == 0)
    for (const int k : cen)
      for (int q = 0; q < 3; ++q) cn[q] = std::min(cn[q], c[k][q]), cxm[q] = std::max(cxm[q], c[k][q]);
  float sb = 0, sc = 0, cbs[3] = {}, ccr[3] = {}, m = 0;
  for (int k = 0; k < 16; ++k) {
    const float wab = wb[k] * a[k], wac = wc[k] * a[k];
    sb += wab;
    sc += wac;
    m += wab * L[k];
    for (int q = 0; q < 3; ++q) cbs[q] += wab * c[k][q], ccr[q] += wac * c[k][q];
  }
  m /= sb;
  float cC[3];
  for (int q = 0; q < 3; ++q) {
    cbs[q] /= sb;
    cC[q] = std::abs(sc) > 0.05f * sb ? std::clamp(ccr[q] / sc, cn[q], cxm[q]) : cbs[q];
  }
  // local two-tone: the taps split at the mean luminance
  float sh = 0, sl = 0, ch[3] = {}, cl[3] = {}, Lh = 0, Ll = 0, vtot = 0;
  for (int k = 0; k < 16; ++k) {
    const float wab = wb[k] * a[k];
    vtot += wab * (L[k] - m) * (L[k] - m);
    if (L[k] >= m) {
      sh += wab, Lh += wab * L[k];
      for (int q = 0; q < 3; ++q) ch[q] += wab * c[k][q];
    } else {
      sl += wab, Ll += wab * L[k];
      for (int q = 0; q < 3; ++q) cl[q] += wab * c[k][q];
    }
  }
  float rgb[3];
  for (int q = 0; q < 3; ++q) rgb[q] = cC[q];
  if (sh > 1e-4f * sb && sl > 1e-4f * sb) {
    Lh /= sh;
    Ll /= sl;
    float vin = 0;
    for (int k = 0; k < 16; ++k) {
      const float wab = wb[k] * a[k];
      const float g = L[k] >= m ? Lh : Ll;
      vin += wab * (L[k] - g) * (L[k] - g);
    }
    const float bimod = vtot > 1e-3f * sb ? 1.0f - vin / vtot : 0.0f;
    const float k2 = (Lh - Ll) / 255.0f;
    const float sm = Smooth(0.5f - hw, 0.5f + hw, (m - Ll) / std::max(Lh - Ll, 1.0f));
    const float blend = Smooth(0.25f, 0.5f, k2) * Smooth(0.7f, 0.9f, bimod);
    for (int q = 0; q < 3; ++q) {
      const float lo = cl[q] / sl, hi = ch[q] / sh;
      const float two = lo + (hi - lo) * sm;
      rgb[q] = cC[q] + (two - cC[q]) * blend;
    }
  }
  const auto byte = [](float x) { return static_cast<std::uint32_t>(std::clamp(std::floor(x + 0.5f), 0.0f, 255.0f)); };
  return (byte(alpha) << 24) | (byte(rgb[2]) << 16) | (byte(rgb[1]) << 8) | byte(rgb[0]);
}

bool UpscaleGlyph(const std::vector<std::uint32_t>& bgra, std::uint32_t w, std::uint32_t h, std::uint32_t scale, std::vector<std::uint32_t>& out) {
  if (scale < 2 || scale > 8 || w == 0 || h == 0 || static_cast<std::uint64_t>(w) * h * scale * scale > kFewMaxOut) return false;
  GlyphInks ink;
  ClassifyGlyph(bgra, w, h, ink);
  FewPalette pal;
  std::vector<std::int8_t> idx;
  if (!BuildFew(bgra, w, h, kGlyphMaxInks, pal, idx, kGlyphRadius)) return false;
  if (ink.mode != 1) {  // other inks: the per-colour shares on the same B-spline weights
    RenderFew(bgra, w, h, scale, pal, idx, out, true);
    return true;
  }
  float opaque = 1.0f;
  for (const std::uint32_t t : bgra) opaque = std::max(opaque, static_cast<float>(t >> 24));
  const std::size_t ow = static_cast<std::size_t>(w) * scale, oh = static_cast<std::size_t>(h) * scale;
  const float hw = kGlyphSplineHalf / static_cast<float>(scale);
  std::vector<std::uint32_t> res(ow * oh, 0);
  for (std::size_t oy = 0; oy < oh; ++oy)
    for (std::size_t ox = 0; ox < ow; ++ox)
      res[oy * ow + ox] = GlyphSampleCpu(bgra, w, h, (static_cast<float>(ox) + 0.5f) / static_cast<float>(scale),
                                         (static_cast<float>(oy) + 0.5f) / static_cast<float>(scale), ink, opaque, hw);
  out = std::move(res);
  return true;
}

bool UpscaleFewColour(const std::vector<std::uint32_t>& bgra, std::uint32_t w, std::uint32_t h, std::uint32_t scale, std::vector<std::uint32_t>& out) {
  if (scale < 2 || scale > 8 || w == 0 || h == 0 || static_cast<std::uint64_t>(w) * h * scale * scale > kFewMaxOut) return false;
  FewPalette pal;
  std::vector<std::int8_t> idx;
  if (TooManyColours(bgra, w, h) || !BuildFew(bgra, w, h, kFewMax, pal, idx)) return false;
  RenderFew(bgra, w, h, scale, pal, idx, out);
  return true;
}

std::vector<std::uint32_t> BuildFontCells(const std::vector<std::uint32_t>& rgba, std::uint32_t w, std::uint32_t h, std::uint32_t row, std::uint32_t& opaque) {
  opaque = 0;
  const std::size_t n = static_cast<std::size_t>(w) * h;
  if (n == 0 || rgba.size() < n) return {};
  for (std::size_t i = 0; i < n; ++i) opaque = std::max<std::uint32_t>(opaque, rgba[i] >> 24);
  if (opaque == 0) return {};
  std::vector<std::uint32_t> out(n);
  std::vector<std::uint8_t> bright(n, 0);
  for (std::size_t i = 0; i < n; ++i) {
    const std::uint32_t t = rgba[i];
    const std::uint32_t lum = (299 * (t & 0xFF) + 587 * ((t >> 8) & 0xFF) + 114 * ((t >> 16) & 0xFF) + 500) / 1000;
    const std::uint32_t a = ((t >> 24) * 255 + opaque / 2) / opaque;
    out[i] = (a << 24) | lum;
    bright[i] = static_cast<std::uint8_t>(a > 191 && lum > 100);
  }
  struct Run { int x0, x1, low; };  // bright columns x0..x1; low: the lowest bright row within the line
  std::uint32_t id = 0;
  struct Line { std::uint32_t y0, y1; };  // rows y0 .. y1 - 1
  std::vector<Line> lines;
  if (row != 0) {
    for (std::uint32_t y0 = 0; y0 + row <= h; y0 += row) lines.push_back({y0, y0 + row});
  } else {
    std::uint32_t from = 0, last = 0;  // the line being read starts at `from`; `last`: its last row with alpha + 1 (0: none yet)
    for (std::uint32_t y = 0; y < h; ++y) {
      bool any = false;
      for (std::uint32_t x = 0; x < w && !any; ++x) any = (rgba[static_cast<std::size_t>(y) * w + x] >> 24) != 0;
      if (!any) continue;
      if (last != 0 && y > last) {  // empty rows since the line above: it ends halfway into them
        const std::uint32_t mid = (last + y + 1) / 2;
        lines.push_back({from, mid});
        from = mid;
      }
      last = y + 1;
    }
    if (last != 0) lines.push_back({from, h});
  }
  for (const Line& line : lines) {
    const std::uint32_t y0 = line.y0, rows = line.y1 - line.y0;
    const int half = static_cast<int>(rows / 2);
    const int narrow = std::max(3, static_cast<int>(rows / 8));  // (a quote mark is this narrow: 3 columns in the small atlases, 5 in a 42-row line)
    std::vector<Run> runs;
    for (int x = 0; x < static_cast<int>(w); ++x) {
      int low = -1;
      for (std::uint32_t y = 0; y < rows; ++y)
        if (bright[static_cast<std::size_t>(y0 + y) * w + static_cast<std::size_t>(x)]) low = static_cast<int>(y);
      if (low < 0) continue;
      if (!runs.empty() && runs.back().x1 == x - 1) {
        runs.back().x1 = x;
        runs.back().low = std::max(runs.back().low, low);
      } else {
        runs.push_back({x, x, low});
      }
    }
    // the two marks of a double quote are one glyph: both narrow, both in the upper half, close together
    for (std::size_t i = 0; i + 1 < runs.size();) {
      Run& a = runs[i];
      const Run& b = runs[i + 1];
      if (a.low < half && b.low < half && a.x1 - a.x0 < narrow && b.x1 - b.x0 < narrow && b.x0 - a.x1 <= 4) {
        a.x1 = b.x1;
        runs.erase(runs.begin() + static_cast<std::ptrdiff_t>(i + 1));
      } else {
        ++i;
      }
    }
    int left = 0;
    for (std::size_t i = 0; i < runs.size() && id < 255; ++i) {
      const int right = i + 1 < runs.size() ? (runs[i].x1 + runs[i + 1].x0 + 1) / 2 : static_cast<int>(w);
      ++id;
      for (std::uint32_t y = y0; y < y0 + rows; ++y)
        for (int x = left; x < right; ++x) out[static_cast<std::size_t>(y) * w + static_cast<std::size_t>(x)] |= id << 8;
      left = right;
    }
  }
  return out;
}

void MarkPlainCells(std::vector<std::uint32_t>& cells, const std::uint8_t (&plain)[12]) {
  for (std::uint32_t& t : cells)
    for (const std::uint8_t id : plain)
      if (id != 0 && ((t >> 8) & 0xFF) == id) t |= 0xFF0000u;
}

void TrimFontSpecks(std::vector<std::uint32_t>& cells, std::uint32_t w, std::uint32_t h) {
  const std::size_t n = static_cast<std::size_t>(w) * h;
  if (n == 0 || cells.size() < n) return;
  constexpr int kS = 6;                             // samples per texel and axis
  constexpr std::size_t kSpeck = 2 * kS * kS;       // 2 texels of area (the dots are under 1, a letter's smallest hole over 5)
  enum : std::uint8_t { kClear, kDark, kOpen };     // kOpen: by the glyph's edge, where its outline is
  const int tw = static_cast<int>(w), th = static_cast<int>(h);
  const int sw = tw * kS, sh = th * kS;
  const auto texel = [&](int x, int y) { return cells[static_cast<std::size_t>(y) * w + static_cast<std::size_t>(x)]; };
  std::vector<std::uint8_t> mask(static_cast<std::size_t>(sw) * static_cast<std::size_t>(sh), kClear);
  // One texel's samples. Each quarter of a texel (3 x 3 samples) reads the same 4 x 4 texels, so most quarters are settled without
  // filtering anything: this runs before the menu's button icons are built, on the same thread (it took 0.8 s, report 132).
  const auto sampleTexel = [&](int tx, int ty) {
    const std::uint32_t here = texel(tx, ty);
    const int cell = static_cast<int>((here >> 8) & 0xFF);
    if (cell == 0) return;  // (stays kClear)
    for (int quarter = 0; quarter < 4; ++quarter) {
      const int qx = quarter & 1, qy = quarter >> 1, bx = tx - 2 + qx, by = ty - 2 + qy;
      bool edge = false, shade = false;
      for (int y = by; y < by + 4 && !edge; ++y)
        for (int x = bx; x < bx + 4; ++x) {
          const std::uint32_t t = x >= 0 && y >= 0 && x < tw && y < th ? texel(x, y) : 0;
          edge = edge || (t >> 24) < 128 || static_cast<int>((t >> 8) & 0xFF) != cell;
          shade = shade || static_cast<float>(t & 0xFF) < kFontFillLum;
        }
      for (int j = ty * kS + qy * (kS / 2); j < ty * kS + (qy + 1) * (kS / 2); ++j)
        for (int i = tx * kS + qx * (kS / 2); i < tx * kS + (qx + 1) * (kS / 2); ++i) {
          std::uint8_t m = edge ? kOpen : kClear;
          if (!edge && shade) {
            const float u = (static_cast<float>(i) + 0.5f) / kS, v = (static_cast<float>(j) + 0.5f) / kS;
            const std::uint32_t s = FontSharpSample(cells, w, h, u, v, cell, 255.0f, 0.02f, ((here >> 16) & 0xFF) == 0);
            if ((s >> 24) >= 128 && static_cast<float>(s & 0xFF) < kFontFillLum * 0.5f) m = kDark;
          }
          mask[static_cast<std::size_t>(j) * sw + i] = m;
        }
    }
  };
  for (int y = 0; y < th; ++y)
    for (int x = 0; x < tw; ++x) sampleTexel(x, y);
  std::vector<int> stack, part, dark, thin, lifted;
  for (int pass = 0; pass < 8; ++pass) {  // (lifting one texel can leave a smaller dot behind)
    dark.clear();
    for (const std::uint8_t *from = mask.data(), *end = from + mask.size(), *p = from; (p = static_cast<const std::uint8_t*>(std::memchr(p, kDark, static_cast<std::size_t>(end - p)))) != nullptr;) {
      dark.push_back(static_cast<int>(p - from));
      if (++p == end) break;
    }
    constexpr int kNeck = 1;  // the dark eroded by one sample first: a bead behind a neck thinner than that is a dot too
    thin.clear();
    for (const int p : dark) {
      const int x = p % sw, y = p / sw;
      bool clear = false;
      for (int dy = -kNeck; dy <= kNeck; ++dy)
        for (int dx = -kNeck; dx <= kNeck; ++dx)
          if (std::abs(dx) + std::abs(dy) <= kNeck && x + dx >= 0 && y + dy >= 0 && x + dx < sw && y + dy < sh && mask[static_cast<std::size_t>(y + dy) * sw + x + dx] == kClear) clear = true;
      if (clear) thin.push_back(p);
    }
    for (const int p : thin) mask[p] = kClear;
    lifted.clear();
    for (const int start : dark) {
      if (mask[start] != kDark) continue;
      stack.assign(1, start);
      part.clear();
      mask[start] = kClear;
      bool open = false;
      while (!stack.empty()) {
        const int p = stack.back();
        stack.pop_back();
        part.push_back(p);
        const int x = p % sw, y = p / sw;
        for (const int q : {x > 0 ? p - 1 : -1, x + 1 < sw ? p + 1 : -1, y > 0 ? p - sw : -1, y + 1 < sh ? p + sw : -1}) {
          if (q < 0 || mask[q] == kOpen) {
            open = true;
          } else if (mask[q] == kDark) {
            mask[q] = kClear;
            stack.push_back(q);
          }
        }
      }
      if (open || part.size() > kSpeck) continue;
      for (const int p : part) {  // lift the darkest of the four texels round each sample of the dot
        const float u = (static_cast<float>(p % sw) + 0.5f) / kS - 0.5f, v = (static_cast<float>(p / sw) + 0.5f) / kS - 0.5f;
        const int x0 = static_cast<int>(std::floor(u)), y0 = static_cast<int>(std::floor(v));
        int bx = std::clamp(x0 + (u - x0 >= 0.5f ? 1 : 0), 0, tw - 1), by = std::clamp(y0 + (v - y0 >= 0.5f ? 1 : 0), 0, th - 1);
        if (static_cast<float>(texel(bx, by) & 0xFF) >= kFontFillLum) {
          for (int y = std::max(y0, 0); y <= std::min(y0 + 1, th - 1); ++y)
            for (int x = std::max(x0, 0); x <= std::min(x0 + 1, tw - 1); ++x)
              if ((texel(x, y) & 0xFF) < (texel(bx, by) & 0xFF)) bx = x, by = y;
        }
        std::uint32_t& t = cells[static_cast<std::size_t>(by) * w + static_cast<std::size_t>(bx)];
        if (static_cast<float>(t & 0xFF) < kFontFillLum) {
          t = (t & ~0xFFu) | static_cast<std::uint32_t>(kFontFillLum);
          lifted.push_back(by * tw + bx);
        }
      }
    }
    if (lifted.empty()) break;
    for (const int p : dark) mask[p] = kDark;  // (as sampled; then only what reads a lifted texel is sampled again)
    for (const int t : lifted)
      for (int y = std::max(t / tw - 2, 0); y <= std::min(t / tw + 2, th - 1); ++y)
        for (int x = std::max(t % tw - 2, 0); x <= std::min(t % tw + 2, tw - 1); ++x) sampleTexel(x, y);
  }
}

std::uint32_t FontSharpSample(const std::vector<std::uint32_t>& cells, std::uint32_t w, std::uint32_t h, float u, float v, int cell, float opaque, float hw, bool smooth) {
  if (w == 0 || h == 0 || cell == 0 || cells.size() < static_cast<std::size_t>(w) * h) return 0;
  const float fu = u - 0.5f, fv = v - 0.5f;
  const float flx = std::floor(fu), fly = std::floor(fv);
  float wx[4], wy[4];
  CatmullRom(fu - flx, wx);
  CatmullRom(fv - fly, wy);
  float ux[4], uy[4];  // the cubic B-spline's weights at the same texels
  const auto bspline = [](float t, float out[4]) {
    const float t2 = t * t, t3 = t2 * t;
    out[0] = (1 - t) * (1 - t) * (1 - t) / 6;
    out[1] = (3 * t3 - 6 * t2 + 4) / 6;
    out[2] = (-3 * t3 + 3 * t2 + 3 * t + 1) / 6;
    out[3] = t3 / 6;
  };
  bspline(fu - flx, ux);
  bspline(fv - fly, uy);
  const int bx = static_cast<int>(flx) - 1, by = static_cast<int>(fly) - 1;
  float A = 0, F = 0, B = 0, G = 0;
  for (int j = 0; j < 4; ++j)
    for (int i = 0; i < 4; ++i) {
      const int sx = bx + i, sy = by + j;
      if (sx < 0 || sy < 0 || sx >= static_cast<int>(w) || sy >= static_cast<int>(h)) continue;
      const std::uint32_t t = cells[static_cast<std::size_t>(sy) * w + static_cast<std::size_t>(sx)];
      if (static_cast<int>((t >> 8) & 0xFF) != cell) continue;
      const float q = static_cast<float>(t >> 24) / 255.0f, f = std::clamp((static_cast<float>(t & 0xFF) - kFontDarkLum) / (kFontFillLum - kFontDarkLum), 0.0f, 1.0f);
      const float wa = wx[i] * wy[j] * q, wb = ux[i] * uy[j] * q;
      A += wa;
      F += wa * f;
      B += wb;
      G += wb * f;
    }
  if (smooth) {  // where the two kernels agree (straight edges) the B-spline, where they differ (corners, thin ends) Catmull-Rom
    const float m = std::clamp((std::max(std::abs(A - B), std::abs(F - G)) - 0.10f) / 0.12f, 0.0f, 1.0f);
    A = B + (A - B) * m;
    F = G + (F - G) * m;
  }
  const float cov = Smooth(kFontCovCut - hw, kFontCovCut + hw, A);
  if (cov <= 0.0f) return 0;
  const float fill = Smooth(kFontFillCut - hw, kFontFillCut + hw, std::clamp(F / std::max(A, 0.02f), 0.0f, 1.0f));
  const std::uint32_t c = static_cast<std::uint32_t>(std::floor(kFontDarkLum + (kFontFillLum - kFontDarkLum) * fill + 0.5f));
  const std::uint32_t a = static_cast<std::uint32_t>(std::floor(cov * opaque + 0.5f));
  return (a << 24) | (c << 16) | (c << 8) | c;
}

float FontSharpWeight(float fwx, float fwy, float limW, float limH, float maxQuad) {
  if (!(limW <= maxQuad && limH <= maxQuad)) return 0.0f;
  return Smooth(1.4f, 1.8f, 1.0f / std::max({fwx, fwy, 1e-4f}));
}

bool FontCellOwns(const std::vector<std::uint32_t>& cells, std::uint32_t w, std::uint32_t h, float u, float v, int cell) {
  const auto at = [&](float x) {
    const int ix = static_cast<int>(std::floor(x)), iy = static_cast<int>(std::floor(v));
    if (ix < 0 || iy < 0 || ix >= static_cast<int>(w) || iy >= static_cast<int>(h) || cells.size() < static_cast<std::size_t>(w) * h) return 0;
    return static_cast<int>((cells[static_cast<std::size_t>(iy) * w + static_cast<std::size_t>(ix)] >> 8) & 0xFF);
  };
  return at(u - 0.25f) == cell && at(u + 0.25f) == cell;
}

std::uint32_t FontSharpPixel(const std::vector<std::uint32_t>& cells, std::uint32_t w, std::uint32_t h, std::uint32_t today, float u, float v, const float lim[4],
                             float fwx, float fwy, float opaque, float maxQuad, bool cut, bool cellExact, bool smooth) {
  if (!(lim[2] - lim[0] <= maxQuad && lim[3] - lim[1] <= maxQuad)) return today;
  const auto mx = static_cast<std::uint32_t>(std::clamp((lim[0] + lim[2]) * 0.5f, 0.0f, 4095.0f));
  const auto my = static_cast<std::uint32_t>(std::clamp((lim[1] + lim[3]) * 0.5f, 0.0f, 4095.0f));
  if (mx >= w || my >= h || cells.size() < static_cast<std::size_t>(w) * h) return today;
  const int cell = static_cast<int>((cells[static_cast<std::size_t>(my) * w + mx] >> 8) & 0xFF);
  if (cell == 0) return today;
  smooth = smooth && ((cells[static_cast<std::size_t>(my) * w + mx] >> 16) & 0xFF) == 0;  // (MarkPlainCells)
  if (cellExact && !FontCellOwns(cells, w, h, u, v, cell)) today = 0;
  const float weight = cut ? FontSharpWeight(fwx, fwy, lim[2] - lim[0], lim[3] - lim[1], maxQuad) : 0.0f;
  if (weight <= 0.0f) return today;
  const std::uint32_t sharp = FontSharpSample(cells, w, h, u, v, cell, opaque, std::clamp((smooth ? 0.45f : 0.6f) * std::max(fwx, fwy), 0.02f, 0.45f), smooth);  // (narrower: the B-spline's slope is shallower)
  const bool past = u < lim[0] || u > lim[2] || v < lim[1] || v > lim[3];
  return FontSharpBlend(today, sharp, past ? 1.0f : weight);
}

std::uint32_t FontSharpBlend(std::uint32_t today, std::uint32_t sharp, float w) {
  if (w <= 0.0f) return today;
  const float a0 = static_cast<float>(today >> 24) * (1.0f - w), a1 = static_cast<float>(sharp >> 24) * w;
  const float a = a0 + a1;
  if (a <= 0.0f) return 0;
  std::uint32_t out = static_cast<std::uint32_t>(std::floor(a + 0.5f)) << 24;
  for (int k = 0; k < 3; ++k) {
    const float c = (static_cast<float>((today >> (8 * k)) & 0xFF) * a0 + static_cast<float>((sharp >> (8 * k)) & 0xFF) * a1) / a;
    out |= static_cast<std::uint32_t>(std::floor(c + 0.5f)) << (8 * k);
  }
  return out;
}

}  // namespace texup
