// BC7 modes 5 and 6 (ADR 0024). See bc7.h. Bit layout from the Direct3D 11 BC7 format description: the mode is the
// position of the first set bit, then the fields below in order, least significant bit first.
#include "bc7.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace bc7 {
namespace {

using u8 = std::uint8_t;
using u32 = std::uint32_t;
using u64 = std::uint64_t;

constexpr int kW2[4] = {0, 21, 43, 64};
constexpr int kW4[16] = {0, 4, 9, 13, 17, 21, 26, 30, 34, 38, 43, 47, 51, 55, 60, 64};

inline int Lerp(int a, int b, int w) { return ((64 - w) * a + w * b + 32) >> 6; }
inline int Ch(u32 v, int c) { return static_cast<int>((v >> (c * 8)) & 0xFF); }

struct Bits {
  u8* out;
  int at = 0;
  void Put(u32 v, int n) {
    for (int i = 0; i < n; ++i, ++at)
      if ((v >> i) & 1) out[at >> 3] = static_cast<u8>(out[at >> 3] | (1u << (at & 7)));
  }
};
struct Reader {
  const u8* in;
  int at = 0;
  u32 Get(int n) {
    u32 v = 0;
    for (int i = 0; i < n; ++i, ++at) v |= static_cast<u32>((in[at >> 3] >> (at & 7)) & 1) << i;
    return v;
  }
};

// The principal axis of the block's points (`dims` channels), by power iteration; false when the block is one colour.
bool Axis(const float p[16][4], int dims, const float mean[4], float axis[4]) {
  float cov[4][4] = {};
  for (int i = 0; i < 16; ++i)
    for (int a = 0; a < dims; ++a)
      for (int b = 0; b < dims; ++b) cov[a][b] += (p[i][a] - mean[a]) * (p[i][b] - mean[b]);
  float v[4] = {1, 1, 1, 1};
  for (int a = 0; a < dims; ++a) v[a] = cov[a][a] + 1e-3f * static_cast<float>(a + 1);
  for (int it = 0; it < 8; ++it) {
    float n[4] = {};
    for (int a = 0; a < dims; ++a)
      for (int b = 0; b < dims; ++b) n[a] += cov[a][b] * v[b];
    float len = 0;
    for (int a = 0; a < dims; ++a) len += n[a] * n[a];
    if (len < 1e-12f) break;
    len = 1.0f / std::sqrt(len);
    for (int a = 0; a < dims; ++a) v[a] = n[a] * len;
  }
  float len = 0;
  for (int a = 0; a < dims; ++a) len += v[a] * v[a];
  if (len < 1e-12f) return false;
  len = 1.0f / std::sqrt(len);
  for (int a = 0; a < dims; ++a) axis[a] = v[a] * len;
  for (int a = dims; a < 4; ++a) axis[a] = 0;
  return true;
}

// The two ends of the points' extent along the axis.
void Extent(const float p[16][4], int dims, float e0[4], float e1[4]) {
  float mean[4] = {}, axis[4] = {};
  for (int i = 0; i < 16; ++i)
    for (int a = 0; a < dims; ++a) mean[a] += p[i][a] / 16.0f;
  if (!Axis(p, dims, mean, axis)) {
    for (int a = 0; a < dims; ++a) e0[a] = e1[a] = mean[a];
    return;
  }
  float lo = 1e30f, hi = -1e30f;
  for (int i = 0; i < 16; ++i) {
    float t = 0;
    for (int a = 0; a < dims; ++a) t += (p[i][a] - mean[a]) * axis[a];
    lo = std::min(lo, t);
    hi = std::max(hi, t);
  }
  for (int a = 0; a < dims; ++a) {
    e0[a] = std::clamp(mean[a] + lo * axis[a], 0.0f, 255.0f);
    e1[a] = std::clamp(mean[a] + hi * axis[a], 0.0f, 255.0f);
  }
}

// Least squares endpoints for given indices (weights out of 64), per channel; false when every index is the same.
bool Fit(const float p[16][4], int c0, int c1, const int idx[16], const int* weights, float e0[4], float e1[4]) {
  float aa = 0, ab = 0, bb = 0, ax[4] = {}, bx[4] = {};
  for (int i = 0; i < 16; ++i) {
    const float b = static_cast<float>(weights[idx[i]]) / 64.0f, a = 1.0f - b;
    aa += a * a;
    ab += a * b;
    bb += b * b;
    for (int c = c0; c < c1; ++c) {
      ax[c] += a * p[i][c];
      bx[c] += b * p[i][c];
    }
  }
  const float det = aa * bb - ab * ab;
  if (std::fabs(det) < 1e-6f) return false;
  for (int c = c0; c < c1; ++c) {
    e0[c] = std::clamp((ax[c] * bb - bx[c] * ab) / det, 0.0f, 255.0f);
    e1[c] = std::clamp((bx[c] * aa - ax[c] * ab) / det, 0.0f, 255.0f);
  }
  return true;
}

// ---- mode 6 ----
struct Mode6 {
  int q[2][4];  // 7-bit endpoints
  int pb[2];
  int idx[16];
  u64 err = ~0ull;
};

void Quantize6(const float e[4], int q[4], int& pbit) {
  u64 best = ~0ull;
  for (int p = 0; p < 2; ++p) {
    int t[4];
    u64 err = 0;
    for (int c = 0; c < 4; ++c) {
      t[c] = std::clamp(static_cast<int>(std::lround((e[c] - static_cast<float>(p)) / 2.0f)), 0, 127);
      const float d = static_cast<float>(t[c] * 2 + p) - e[c];
      err += static_cast<u64>(d * d * (c == 3 ? kAlphaWeight : 1) * 16.0f);
    }
    if (err < best) {
      best = err;
      pbit = p;
      std::memcpy(q, t, sizeof t);
    }
  }
}

void Indices6(const int px[16][4], Mode6& m) {
  int pal[16][4];
  for (int c = 0; c < 4; ++c) {
    const int a = m.q[0][c] * 2 + m.pb[0], b = m.q[1][c] * 2 + m.pb[1];
    for (int k = 0; k < 16; ++k) pal[k][c] = Lerp(a, b, kW4[k]);
  }
  m.err = 0;
  for (int i = 0; i < 16; ++i) {
    u64 best = ~0ull;
    for (int k = 0; k < 16; ++k) {
      u64 e = 0;
      for (int c = 0; c < 4; ++c) {
        const int d = pal[k][c] - px[i][c];
        e += static_cast<u64>(d * d * (c == 3 ? kAlphaWeight : 1));
      }
      if (e < best) best = e, m.idx[i] = k;
    }
    m.err += best;
  }
}

Mode6 Encode6(const float p[16][4], const int px[16][4]) {
  float e0[4], e1[4];
  Extent(p, 4, e0, e1);
  Mode6 best;
  for (int round = 0; round < 3; ++round) {
    Mode6 m;
    Quantize6(e0, m.q[0], m.pb[0]);
    Quantize6(e1, m.q[1], m.pb[1]);
    Indices6(px, m);
    if (m.err < best.err) best = m;
    if (best.err == 0 || !Fit(p, 0, 4, m.idx, kW4, e0, e1)) break;
  }
  return best;
}

// ---- mode 5 ----
struct Mode5 {
  int q[2][3];  // 7-bit colour endpoints
  int a[2];     // 8-bit alpha endpoints
  int ci[16], ai[16];
  u64 err = ~0ull;
};
inline int Expand7(int v) { return (v << 1) | (v >> 6); }

void Indices5(const int px[16][4], Mode5& m) {
  int pal[4][3], apal[4];
  for (int k = 0; k < 4; ++k) {
    for (int c = 0; c < 3; ++c) pal[k][c] = Lerp(Expand7(m.q[0][c]), Expand7(m.q[1][c]), kW2[k]);
    apal[k] = Lerp(m.a[0], m.a[1], kW2[k]);
  }
  m.err = 0;
  for (int i = 0; i < 16; ++i) {
    u64 best = ~0ull, abest = ~0ull;
    for (int k = 0; k < 4; ++k) {
      u64 e = 0;
      for (int c = 0; c < 3; ++c) e += static_cast<u64>((pal[k][c] - px[i][c]) * (pal[k][c] - px[i][c]));
      if (e < best) best = e, m.ci[i] = k;
      const int d = apal[k] - px[i][3];
      const u64 ae = static_cast<u64>(d * d * kAlphaWeight);
      if (ae < abest) abest = ae, m.ai[i] = k;
    }
    m.err += best + abest;
  }
}

Mode5 Encode5(const float p[16][4], const int px[16][4]) {
  float e0[4] = {}, e1[4] = {};
  Extent(p, 3, e0, e1);
  int amin = 255, amax = 0;
  for (int i = 0; i < 16; ++i) amin = std::min(amin, px[i][3]), amax = std::max(amax, px[i][3]);
  Mode5 best;
  for (int round = 0; round < 3; ++round) {
    Mode5 m;
    for (int c = 0; c < 3; ++c) {
      m.q[0][c] = std::clamp(static_cast<int>(std::lround(e0[c] * 127.0f / 255.0f)), 0, 127);
      m.q[1][c] = std::clamp(static_cast<int>(std::lround(e1[c] * 127.0f / 255.0f)), 0, 127);
    }
    m.a[0] = amin;
    m.a[1] = amax;
    Indices5(px, m);
    if (m.err < best.err) best = m;
    if (best.err == 0 || !Fit(p, 0, 3, m.ci, kW2, e0, e1)) break;
  }
  return best;
}

void Write6(Mode6 m, u8 out[16]) {
  if (m.idx[0] & 8) {  // (the anchor index's top bit is implicit 0: swap the ends)
    std::swap(m.q[0], m.q[1]);
    std::swap(m.pb[0], m.pb[1]);
    for (int& i : m.idx) i = 15 - i;
  }
  std::memset(out, 0, 16);
  Bits b{out};
  b.Put(1u << 6, 7);
  for (int c = 0; c < 4; ++c) {
    b.Put(static_cast<u32>(m.q[0][c]), 7);
    b.Put(static_cast<u32>(m.q[1][c]), 7);
  }
  b.Put(static_cast<u32>(m.pb[0]), 1);
  b.Put(static_cast<u32>(m.pb[1]), 1);
  for (int i = 0; i < 16; ++i) b.Put(static_cast<u32>(m.idx[i]), i == 0 ? 3 : 4);
}

void Write5(Mode5 m, u8 out[16]) {
  if (m.ci[0] & 2) {
    std::swap(m.q[0], m.q[1]);
    for (int& i : m.ci) i = 3 - i;
  }
  if (m.ai[0] & 2) {
    std::swap(m.a[0], m.a[1]);
    for (int& i : m.ai) i = 3 - i;
  }
  std::memset(out, 0, 16);
  Bits b{out};
  b.Put(1u << 5, 6);
  b.Put(0, 2);  // rotation: none
  for (int c = 0; c < 3; ++c) {
    b.Put(static_cast<u32>(m.q[0][c]), 7);
    b.Put(static_cast<u32>(m.q[1][c]), 7);
  }
  b.Put(static_cast<u32>(m.a[0]), 8);
  b.Put(static_cast<u32>(m.a[1]), 8);
  for (int i = 0; i < 16; ++i) b.Put(static_cast<u32>(m.ci[i]), i == 0 ? 1 : 2);
  for (int i = 0; i < 16; ++i) b.Put(static_cast<u32>(m.ai[i]), i == 0 ? 1 : 2);
}

}  // namespace

void EncodeBlock(const std::uint32_t texels[16], std::uint8_t out[16]) {
  float p[16][4];
  int px[16][4];
  for (int i = 0; i < 16; ++i)
    for (int c = 0; c < 4; ++c) {
      px[i][c] = Ch(texels[i], c);
      p[i][c] = static_cast<float>(px[i][c]);
    }
  const Mode6 m6 = Encode6(p, px);
  if (m6.err == 0) return Write6(m6, out);
  const Mode5 m5 = Encode5(p, px);
  if (m5.err < m6.err) Write5(m5, out);
  else Write6(m6, out);
}

bool DecodeBlock(const std::uint8_t in[16], std::uint32_t texels[16]) {
  Reader r{in};
  int mode = 0;
  while (mode < 8 && r.Get(1) == 0) ++mode;
  if (mode == 6) {
    int e[2][4];
    for (int c = 0; c < 4; ++c) {
      e[0][c] = static_cast<int>(r.Get(7));
      e[1][c] = static_cast<int>(r.Get(7));
    }
    const int p0 = static_cast<int>(r.Get(1)), p1 = static_cast<int>(r.Get(1));
    for (int c = 0; c < 4; ++c) e[0][c] = e[0][c] * 2 + p0, e[1][c] = e[1][c] * 2 + p1;
    for (int i = 0; i < 16; ++i) {
      const int k = static_cast<int>(r.Get(i == 0 ? 3 : 4));
      u32 v = 0;
      for (int c = 0; c < 4; ++c) v |= static_cast<u32>(Lerp(e[0][c], e[1][c], kW4[k])) << (c * 8);
      texels[i] = v;
    }
    return true;
  }
  if (mode == 5) {
    const u32 rotation = r.Get(2);
    int e[2][4];
    for (int c = 0; c < 3; ++c) {
      e[0][c] = Expand7(static_cast<int>(r.Get(7)));
      e[1][c] = Expand7(static_cast<int>(r.Get(7)));
    }
    e[0][3] = static_cast<int>(r.Get(8));
    e[1][3] = static_cast<int>(r.Get(8));
    int ci[16], ai[16];
    for (int i = 0; i < 16; ++i) ci[i] = static_cast<int>(r.Get(i == 0 ? 1 : 2));
    for (int i = 0; i < 16; ++i) ai[i] = static_cast<int>(r.Get(i == 0 ? 1 : 2));
    for (int i = 0; i < 16; ++i) {
      int t[4];
      for (int c = 0; c < 3; ++c) t[c] = Lerp(e[0][c], e[1][c], kW2[ci[i]]);
      t[3] = Lerp(e[0][3], e[1][3], kW2[ai[i]]);
      if (rotation) std::swap(t[3], t[rotation - 1]);
      texels[i] = static_cast<u32>(t[0]) | static_cast<u32>(t[1]) << 8 | static_cast<u32>(t[2]) << 16 | static_cast<u32>(t[3]) << 24;
    }
    return true;
  }
  for (int i = 0; i < 16; ++i) texels[i] = 0xFFFF00FFu;
  return false;
}

void EncodeImage(const std::uint32_t* rgba, std::uint32_t w, std::uint32_t h, std::uint8_t* blocks) {
  const u32 bw = (w + 3) / 4, bh = (h + 3) / 4;
  for (u32 by = 0; by < bh; ++by)
    for (u32 bx = 0; bx < bw; ++bx) {
      u32 t[16];
      for (u32 y = 0; y < 4; ++y)
        for (u32 x = 0; x < 4; ++x)
          t[y * 4 + x] = rgba[static_cast<std::size_t>(std::min(by * 4 + y, h - 1)) * w + std::min(bx * 4 + x, w - 1)];
      EncodeBlock(t, blocks + (static_cast<std::size_t>(by) * bw + bx) * 16);
    }
}

void EncodeEdges(const std::uint32_t* rgba, std::uint32_t w, std::uint32_t h, std::uint8_t* blocks) {
  const u32 bw = (w + 3) / 4, bh = (h + 3) / 4;
  for (u32 n = 0; n < bh + bw + 1; ++n) {
    u32 t[16];
    for (u32 y = 0; y < 4; ++y)
      for (u32 x = 0; x < 4; ++x) {
        const u32 px = n < bh || n == bh + bw ? w - 1 : std::min((n - bh) * 4 + x, w - 1);
        const u32 py = n < bh ? std::min(n * 4 + y, h - 1) : h - 1;
        t[y * 4 + x] = rgba[static_cast<std::size_t>(py) * w + px];
      }
    EncodeBlock(t, blocks + static_cast<std::size_t>(n) * 16);
  }
}

void DecodeImage(const std::uint8_t* blocks, std::uint32_t w, std::uint32_t h, std::uint32_t* rgba) {
  const u32 bw = (w + 3) / 4, bh = (h + 3) / 4;
  for (u32 by = 0; by < bh; ++by)
    for (u32 bx = 0; bx < bw; ++bx) {
      u32 t[16];
      DecodeBlock(blocks + (static_cast<std::size_t>(by) * bw + bx) * 16, t);
      for (u32 y = 0; y < 4 && by * 4 + y < h; ++y)
        for (u32 x = 0; x < 4 && bx * 4 + x < w; ++x) rgba[static_cast<std::size_t>(by * 4 + y) * w + bx * 4 + x] = t[y * 4 + x];
    }
}

}  // namespace bc7
