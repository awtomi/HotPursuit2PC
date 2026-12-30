// See glyph_shape.h and docs/adr/0052-even-letters.md.
#include "glyph_shape.h"

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <map>
#include <memory>
#include <utility>

namespace glyphs {

const FontSpec kFontSpecs[kFontCount] = {
    // table id, face, texels per em (x, y), slant, weight, outline, samples, usual gap, capital height
    {0xA9BFDA04u, L"Arial", 18.85, 18.6, 0, 0.06, 0.95, 8, 2.4, 13.4},      // C45B333E1F415668
    {0x5C10A676u, L"Arial", 15.35, 15.0, 0, 0.05, 0.98, 8, 2.3, 11.0},      // A483995FEB1A5199
    {0xA2D444F6u, nullptr, 0, 0, 0.285, 0, 2.16, 8, 4.7, 23.0},             // 1B3F064459C26901
    {0xFB79E54Cu, L"Impact", 20.25, 19.95, 0, 0.03, 0.85, 8, 1.2, 16.0},    // 51EA93415B866E0D
    {0x5F3A4A3Cu, L"Impact", 32.3, 32.0, 0, 0.03, 1.92, 8, 3.4, 26.0},      // 16BD31EBF8755231
    {0x2D213565u, L"Impact", 47.3, 46.65, 0.5275, 0.05, 2.35, 4, 3.9, 38.0},  // 9D21E8CF7A0C144E
};

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kBig = 1e18;

P2 operator+(P2 a, P2 b) { return {a.x + b.x, a.y + b.y}; }
P2 operator-(P2 a, P2 b) { return {a.x - b.x, a.y - b.y}; }
P2 operator*(P2 a, double s) { return {a.x * s, a.y * s}; }
double Dot(P2 a, P2 b) { return a.x * b.x + a.y * b.y; }
double Cross(P2 a, P2 b) { return a.x * b.y - a.y * b.x; }
double Len(P2 a) { return std::sqrt(a.x * a.x + a.y * a.y); }
template <class V>
int Count(const V& v) {
  return static_cast<int>(v.size());
}
template <class V>
auto& At(V& v, int i) {
  return v[static_cast<std::size_t>(i)];
}

Loops Moved(const Loops& loops, double x, double y) {
  Loops r = loops;
  for (Loop& l : r)
    for (P2& p : l) p = {p.x + x, p.y + y};
  return r;
}

template <class T>
T Word(const std::uint8_t* p) {
  T v;
  std::memcpy(&v, p, sizeof v);
  return v;
}

}  // namespace

// ---- table -------------------------------------------------------------------------------------------------------------------

constexpr std::size_t kMaxKerns = 16384;
bool ParseTable(const std::uint8_t* p, std::size_t n, std::uint32_t w, std::uint32_t h, std::vector<TableGlyph>& out) {
  out.clear();
  if (n < 16) return false;
  const std::uint32_t glyphCount = Word<std::uint32_t>(p);
  if (glyphCount < 1 || glyphCount > 512 || Word<std::uint32_t>(p + 8) != 0x1C || Word<std::uint32_t>(p + 12) != 0x1C + 32 * glyphCount) return false;
  if (n < 16 + std::size_t{32} * glyphCount) return false;
  for (std::uint32_t i = 0; i < glyphCount; ++i) {
    const std::uint8_t* b = p + 16 + std::size_t{32} * i;
    TableGlyph g;
    g.code = Word<std::uint16_t>(b);
    g.u = Word<float>(b + 4);
    g.v = Word<float>(b + 8);
    g.w = Word<float>(b + 12);
    g.h = Word<float>(b + 16);
    g.advance = Word<float>(b + 20);
    const bool ok = g.u >= 0 && g.v >= 0 && g.w > 0 && g.h > 0 && g.u + g.w <= static_cast<float>(w) && g.v + g.h <= static_cast<float>(h) && g.advance >= 0 && g.advance <= 256;
    if (!ok) {  // (a NaN fails every comparison)
      out.clear();
      return false;
    }
    // the kerning pairs follow the letters, 8 bytes each: the letter before, its change
    const std::size_t pairs = Word<std::uint16_t>(b + 2), start = Word<std::uint32_t>(b + 28), from = 16 + std::size_t{32} * glyphCount;
    if (pairs <= 512 && start <= kMaxKerns && from + 8 * (start + pairs) <= n)
      for (std::size_t k = 0; k < pairs; ++k) {
        const std::uint8_t* e = p + from + 8 * (start + k);
        const float change = Word<float>(e + 4);
        if (change >= -64 && change <= 64 && change != 0) g.kern.emplace_back(Word<std::uint16_t>(e), change);
      }
    out.push_back(std::move(g));
  }
  return true;
}

bool FindTable(const std::uint8_t* ram, std::size_t bytes, std::uint32_t id, std::uint32_t w, std::uint32_t h, std::vector<TableGlyph>& out) {
  // 0, 0x00015010, size, id, then the table
  if (!ram) return false;
  for (std::size_t p = 12; p + 20 <= bytes; p += 4) {
    if (Word<std::uint32_t>(ram + p) != id || Word<std::uint32_t>(ram + p - 8) != 0x15010) continue;
    const std::size_t left = bytes - (p + 4);
    const std::vector<std::uint8_t> copy(ram + p + 4, ram + p + 4 + std::min<std::size_t>(left, 16 + 32 * 512 + 8 * kMaxKerns));
    if (ParseTable(copy.data(), copy.size(), w, h, out)) return true;
  }
  return false;
}

// ---- cells -------------------------------------------------------------------------------------------------------------------

std::vector<Cell> ReadCells(const std::vector<std::uint32_t>& cells, std::uint32_t w, std::uint32_t h) {
  std::vector<Cell> out;
  if (w == 0 || h == 0 || cells.size() < static_cast<std::size_t>(w) * h) return out;
  struct Box {
    int x0 = 1 << 20, y0 = 1 << 20, x1 = -1, y1 = -1, inkX1 = -1;
  };
  std::vector<Box> box(256);
  const int iw = static_cast<int>(w), ih = static_cast<int>(h);
  for (int y = 0; y < ih; ++y)
    for (int x = 0; x < iw; ++x) {
      const std::uint32_t t = cells[static_cast<std::size_t>(y) * w + static_cast<std::size_t>(x)];
      const std::uint32_t id = (t >> 8) & 0xFF;
      if (id == 0) continue;
      Box& b = box[id];
      b.x0 = std::min(b.x0, x);
      b.y0 = std::min(b.y0, y);
      b.x1 = std::max(b.x1, x);
      b.y1 = std::max(b.y1, y);
      if ((t >> 24) > 191 && (t & 0xFF) > 100) b.inkX1 = std::max(b.inkX1, x);
    }
  int line = -1, lineY = -1;
  for (int id = 1; id < 256; ++id) {
    const Box& b = At(box, id);
    if (b.x1 < 0) continue;
    if (b.y0 != lineY) {
      lineY = b.y0;
      ++line;
    }
    Cell c;
    c.id = id;
    c.x0 = b.x0;
    c.y0 = b.y0;
    c.w = std::min(b.x1 + 1, b.inkX1 + 8) - b.x0;  // (a line's last cell reaches to the atlas's edge)
    c.h = b.y1 + 1 - b.y0;
    c.line = line;
    if (c.w <= 0 || c.h <= 0) continue;
    c.c.resize(static_cast<std::size_t>(c.w) * static_cast<std::size_t>(c.h));
    for (int y = 0; y < c.h; ++y)
      for (int x = 0; x < c.w; ++x) {
        const std::uint32_t t = cells[static_cast<std::size_t>(c.y0 + y) * w + static_cast<std::size_t>(c.x0 + x)];
        const double q = static_cast<double>(t >> 24) / 255.0 * std::min(1.0, static_cast<double>(t & 0xFF) / 222.0);
        At(c.c, y * c.w + x) = q;
        c.m0 += q;
        c.mx += q * (x + .5);
        c.my += q * (y + .5);
      }
    if (c.m0 <= 0) continue;
    c.mx /= c.m0;
    c.my /= c.m0;
    out.push_back(std::move(c));
  }
  return out;
}

// ---- coverage ----------------------------------------------------------------------------------------------------------------

namespace {

void CoverEdge(std::vector<double>& acc, int w, int h, P2 a, P2 b) {
  if (a.y == b.y) return;
  double dir = 1;
  if (a.y > b.y) {
    std::swap(a, b);
    dir = -1;
  }
  const double slope = (b.x - a.x) / (b.y - a.y);
  double x = a.x;
  if (a.y < 0) x -= a.y * slope;
  const int ys = static_cast<int>(std::max(0.0, std::floor(a.y))), ye = static_cast<int>(std::min(static_cast<double>(h), std::ceil(b.y)));
  for (int y = ys; y < ye; ++y) {
    const int row = y * (w + 2);
    const double dy = std::min(y + 1.0, b.y) - std::max(static_cast<double>(y), a.y);
    if (dy <= 0) continue;
    const double next = x + slope * dy, d = dy * dir;
    const double x0 = std::clamp(std::min(x, next), 0.0, static_cast<double>(w)), x1 = std::clamp(std::max(x, next), 0.0, static_cast<double>(w));
    const double x0f = std::floor(x0), x1c = std::ceil(x1);
    const int x0i = static_cast<int>(x0f), x1i = static_cast<int>(x1c);
    if (x1i <= x0i + 1) {
      const double mid = .5 * (x0 + x1) - x0f;
      At(acc, row + x0i) += d - d * mid;
      At(acc, row + x0i + 1) += d * mid;
    } else {
      const double s = 1 / (x1 - x0), xf = x0 - x0f, a0 = .5 * s * (1 - xf) * (1 - xf), x1f = x1 - x1c + 1, am = .5 * s * x1f * x1f;
      At(acc, row + x0i) += d * a0;
      if (x1i == x0i + 2) {
        At(acc, row + x0i + 1) += d * (1 - a0 - am);
      } else {
        const double a1 = s * (1.5 - xf);
        At(acc, row + x0i + 1) += d * (a1 - a0);
        for (int q = x0i + 2; q < x1i - 1; ++q) At(acc, row + q) += d * s;
        const double a2 = a1 + (x1i - x0i - 3) * s;
        At(acc, row + x1i - 1) += d * (1 - a2 - am);
      }
      At(acc, row + x1i) += d * am;
    }
    x = next;
  }
}

}  // namespace

void Cover(const Loops& loops, std::vector<double>& acc, std::vector<double>& out, int w, int h) {
  acc.assign(static_cast<std::size_t>(w + 2) * static_cast<std::size_t>(h) + 4, 0.0);
  out.resize(static_cast<std::size_t>(w) * static_cast<std::size_t>(h));
  for (const Loop& l : loops)
    for (std::size_t i = 0, n = l.size(); i < n; ++i) CoverEdge(acc, w, h, l[i], l[(i + 1) % n]);
  for (int y = 0; y < h; ++y) {
    double s = 0;
    for (int x = 0; x < w; ++x) {
      s += At(acc, y * (w + 2) + x);
      At(out, y * w + x) = std::min(1.0, std::abs(s));
    }
  }
}

// ---- polygon fit -------------------------------------------------------------------------------------------------------------

namespace {

struct Edge {
  int kind = 0;                 // 0 horizontal, 1 vertical, 2 free
  double off = 0, ang = 0, rx = 0, ry = 0;  // its line: offset (and angle) round a reference point
  double a = 0, b = 0;          // rounding at the corner after it: the cut on this edge, the cut on the next
  double len = 0;
  P2 s, e;
  P2 Dir() const { return {std::cos(ang), std::sin(ang)}; }
};
using Edges = std::vector<Edge>;
struct Prior {  // a wish: the sum of w[j] * parameter i[j] equals t, to within s
  int i[2];
  double w[2];
  int n;
  double t, s;
};

double AngleDiff(double a, double b) {
  const double d = std::fmod(std::abs(a - b), 2 * kPi);
  return std::min(d, 2 * kPi - d);
}

bool Meet(const Edge& a, const Edge& b, P2& v) {
  const auto on = [](const Edge& e) {
    return e.kind == 0 ? P2{e.rx, e.off} : e.kind == 1 ? P2{e.off, e.ry} : P2{e.rx - std::sin(e.ang) * e.off, e.ry + std::cos(e.ang) * e.off};
  };
  const P2 p = on(a), q = on(b), u = a.Dir(), w = b.Dir();
  const double d = Cross(u, w);
  if (std::abs(d) < 0.12) {
    v = (p + q) * .5;
    return false;
  }
  v = p + u * (Cross(q - p, w) / d);
  return true;
}

// Corners and lengths of the edges, and the polygon itself when `out` is given. False: the edges do not make a proper outline.
bool Trace(Edges& E, Loop* out, int seg) {
  constexpr double kCorner = 0.58;
  const int n = Count(E);
  std::vector<P2> v(E.size());
  std::vector<double> sc(E.size());
  bool ok = true;
  for (int i = 0; i < n; ++i) ok = Meet(At(E, i), At(E, (i + 1) % n), At(v, i)) && ok;
  for (int i = 0; i < n; ++i) {
    Edge& x = At(E, i);
    const P2 p = At(v, (i + n - 1) % n), q = At(v, i);
    const double l = Dot(q - p, x.Dir());
    x.s = p;
    x.e = q;
    x.len = l;
    if (l < 0) ok = false;
    const double need = std::abs(At(E, (i + n - 1) % n).b) + std::abs(x.a);
    const double have = std::max(l, 1e-6);
    At(sc, i) = need > have ? have / need : 1;
  }
  if (!out) return ok;
  out->clear();
  for (int i = 0; i < n; ++i) {
    const int j = (i + 1) % n;
    const double a = std::abs(At(E, i).a) * At(sc, i), b = std::abs(At(E, i).b) * At(sc, j);
    if (a + b < .02) {
      out->push_back(At(v, i));
      continue;
    }
    const P2 di = At(E, i).Dir(), dj = At(E, j).Dir();
    const P2 p0 = At(v, i) - di * a, p3 = At(v, i) + dj * b, p1 = p0 + di * (a * kCorner), p2 = p3 - dj * (b * kCorner);
    for (int t = 0; t <= seg; ++t) {
      const double s = t / static_cast<double>(seg), u = 1 - s;
      out->push_back(p0 * (u * u * u) + p1 * (3 * u * u * s) + p2 * (3 * u * s * s) + p3 * (s * s * s));
    }
  }
  return ok;
}

void Tidy(Edges& E) {
  for (bool again = true; again && E.size() > 3;) {
    again = false;
    for (int i = 0; i < Count(E); ++i) {
      const int j = (i + 1) % Count(E);
      const double d = AngleDiff(At(E, i).ang, At(E, j).ang);
      if (d < .15 || d > kPi - .12) {
        E.erase(E.begin() + (At(E, i).len < At(E, j).len ? i : j));
        again = true;
        break;
      }
    }
  }
  const int n = Count(E);
  for (int i = 0; i < n; ++i) At(E, i).a = At(E, i).b = .3 * std::min(At(E, i).len, At(E, (i + 1) % n).len);
}

// A closed row of points cut into straight runs by dynamic programming (`lam`: the price of a run).
Edges Straighten(const std::vector<P2>& p, double lam) {
  const int n = Count(p);
  const std::size_t un = p.size();
  int start = 0;
  const double ds = 1 / 3.0, w = ds / (.1 * .1);
  Edges E;
  if (n < 3) return E;
  for (int pass = 0; pass < 2; ++pass) {
    std::vector<P2> q(un + 1);
    std::vector<double> X(un + 2), Y(un + 2), XX(un + 2), XY(un + 2), YY(un + 2);
    for (int i = 0; i <= n; ++i) At(q, i) = At(p, (i + start) % n);
    for (std::size_t i = 0; i <= un; ++i) {
      X[i + 1] = X[i] + q[i].x;
      Y[i + 1] = Y[i] + q[i].y;
      XX[i + 1] = XX[i] + q[i].x * q[i].x;
      XY[i + 1] = XY[i] + q[i].x * q[i].y;
      YY[i + 1] = YY[i] + q[i].y * q[i].y;
    }
    struct Sums {
      double m, sx, sy, xx, yy, xy;
    };
    const auto sums = [&](int a, int b) {
      Sums s;
      s.m = b - a + 1;
      s.sx = At(X, b + 1) - At(X, a);
      s.sy = At(Y, b + 1) - At(Y, a);
      s.xx = At(XX, b + 1) - At(XX, a) - s.sx * s.sx / s.m;
      s.yy = At(YY, b + 1) - At(YY, a) - s.sy * s.sy / s.m;
      s.xy = At(XY, b + 1) - At(XY, a) - s.sx * s.sy / s.m;
      return s;
    };
    const auto freeCost = [&](const Sums& s) {
      return std::max(0.0, (s.xx + s.yy) / 2 - std::sqrt((s.xx - s.yy) * (s.xx - s.yy) / 4 + s.xy * s.xy)) * w + lam * 1.5;
    };
    std::vector<double> D(un + 1, kBig);
    std::vector<int> B(un + 1, 0);
    D[0] = 0;
    for (int i = 1; i <= n; ++i)
      for (int j = 0; j <= i - 2; ++j) {
        if (At(D, j) > 1e17) continue;
        const Sums s = sums(j, i);
        const double t = At(D, j) + std::min(freeCost(s), std::min(s.yy * w + lam, s.xx * w + lam));
        if (t < At(D, i)) {
          At(D, i) = t;
          At(B, i) = j;
        }
      }
    std::vector<int> ends;
    for (int i = n; i > 0; i = At(B, i)) ends.push_back(i);
    std::reverse(ends.begin(), ends.end());
    if (pass == 0) {
      start = (start + ends[0]) % n;
      continue;
    }
    int a = 0;
    for (const int b : ends) {
      const Sums s = sums(a, b);
      const double hor = s.yy * w + lam, ver = s.xx * w + lam, any = freeCost(s);
      const P2 u = At(q, b) - At(q, a);
      Edge e;
      e.rx = s.sx / s.m;
      e.ry = s.sy / s.m;
      e.len = Len(u);
      if (hor <= ver && hor <= any) {
        e.kind = 0;
        e.off = e.ry;
        e.ang = u.x > 0 ? 0 : kPi;
      } else if (ver <= any) {
        e.kind = 1;
        e.off = e.rx;
        e.ang = u.y > 0 ? kPi / 2 : -kPi / 2;
      } else {
        e.kind = 2;
        e.off = 0;
        e.ang = .5 * std::atan2(2 * s.xy, s.xx - s.yy);
        if (Dot(e.Dir(), u) < 0) e.ang += kPi;
      }
      E.push_back(e);
      a = b;
    }
  }
  Tidy(E);
  return E;
}

// Gauss elimination; a: m x (m + 1), row by row.
std::vector<double> SolveDamped(const std::vector<double>& A, const std::vector<double>& g, double mu, int m) {
  const int row = m + 1;
  std::vector<double> M(static_cast<std::size_t>(m) * static_cast<std::size_t>(row));
  for (int i = 0; i < m; ++i) {
    for (int j = 0; j < m; ++j) At(M, i * row + j) = At(A, i * m + j);
    At(M, i * row + i) += mu * (At(A, i * m + i) + 1) + 1e-6;
    At(M, i * row + m) = At(g, i);
  }
  for (int i = 0; i < m; ++i) {
    int best = i;
    for (int j = i + 1; j < m; ++j)
      if (std::abs(At(M, j * row + i)) > std::abs(At(M, best * row + i))) best = j;
    if (best != i)
      for (int j = i; j <= m; ++j) std::swap(At(M, i * row + j), At(M, best * row + j));
    double p = At(M, i * row + i);
    if (std::abs(p) < 1e-12) p = 1e-12;
    for (int j = i + 1; j < m; ++j) {
      const double f = At(M, j * row + i) / p;
      if (f != 0)
        for (int q = i; q <= m; ++q) At(M, j * row + q) -= f * At(M, i * row + q);
    }
  }
  std::vector<double> x(static_cast<std::size_t>(m));
  for (int i = m - 1; i >= 0; --i) {
    double s = At(M, i * row + m);
    for (int j = i + 1; j < m; ++j) s -= At(M, i * row + j) * At(x, j);
    const double p = At(M, i * row + i);
    At(x, i) = s / (std::abs(p) < 1e-12 ? 1e-12 : p);
  }
  return x;
}

constexpr double kSlantRow = 30;  // the row the slanted picture is straightened round

class Polygon {
 public:
  Polygon(const Cell& cell, double slant) : c_(&cell), k_(slant) {}
  std::vector<Edges> loops;
  std::vector<Prior> priors;
  double rms = 0, cutMax = 2.4, dropMax = 9;
  const Cell& Of() const { return *c_; }

  Loops Outline(int seg) {
    Loops r;
    Loop t;
    for (Edges& E : loops) {
      Trace(E, &t, seg);
      Loop l;
      l.reserve(t.size());
      for (const P2& p : t) l.push_back({p.x - k_ * (p.y - kSlantRow), p.y});
      r.push_back(std::move(l));
    }
    return r;
  }
  int EdgeCount() const {
    int n = 0;
    for (const Edges& E : loops) n += Count(E);
    return n;
  }

  // The contour of the interpolated coverage at one half, cut into straight runs.
  void Start(double lam) {
    constexpr int S = 6;
    const int gw = c_->w * S + 2, gh = c_->h * S + 2;
    std::vector<char> inside(static_cast<std::size_t>(gw) * static_cast<std::size_t>(gh), 0);
    std::vector<char> used(static_cast<std::size_t>(gw + 1) * static_cast<std::size_t>(gh + 1) * 4, 0);
    const auto in = [&](int x, int y) { return At(inside, y * gw + x) != 0; };
    const auto mark = [&](int x, int y, int d) -> char& { return At(used, (y * (gw + 1) + x) * 4 + d); };
    for (int j = 1; j < gh - 1; ++j)
      for (int i = 1; i < gw - 1; ++i) At(inside, j * gw + i) = Sample((i - .5) / S, (j - .5) / S) > .5;
    loops.clear();
    for (int j = 1; j < gh; ++j)
      for (int i = 1; i < gw; ++i) {
        if (!in(i, j) || in(i, j - 1) || mark(i, j, 0)) continue;
        std::vector<P2> pts;
        int x = i, y = j, d = 0;  // corner, and direction (0 right, 1 down, 2 left, 3 up) with the inside on the right hand
        while (!mark(x, y, d)) {
          mark(x, y, d) = 1;
          const int dx = d == 0 ? 1 : d == 2 ? -1 : 0, dy = d == 1 ? 1 : d == 3 ? -1 : 0;
          pts.push_back({(x - 1 + dx * .5) / S, (y - 1 + dy * .5) / S});
          x += dx;
          y += dy;
          for (int t = -1; t <= 2; ++t) {
            const int nd = (d + t + 4) % 4;
            const int rx = nd == 0 || nd == 3 ? x : x - 1, ry = nd == 0 || nd == 1 ? y : y - 1;  // the cell on the right of that way
            const int lx = nd == 0 || nd == 1 ? x : x - 1, ly = nd == 1 || nd == 2 ? y : y - 1;  // and on its left
            if (in(rx, ry) && !in(lx, ly)) {
              d = nd;
              break;
            }
          }
        }
        const int n = Count(pts);
        if (n < S * 5) continue;
        std::vector<P2> smooth;
        for (int q = 0; q < n; q += 2) {
          P2 s;
          for (int t = -3; t <= 3; ++t) s = s + At(pts, ((q + t) % n + n) % n);
          s = s * (1 / 7.0);
          smooth.push_back({s.x + k_ * (s.y - kSlantRow), s.y});
        }
        Edges E = Straighten(smooth, lam);
        if (E.size() >= 3) loops.push_back(std::move(E));
      }
  }

  // Levenberg-Marquardt on the coverage error and the wishes; returns the error.
  double Improve(int steps) {
    std::vector<double> p = Get();
    const int n = Count(p);
    std::vector<double> r = Residual(p);
    double e = Squares(r), mu = 1e-2;
    const int texels = Count(cover_);
    for (int step = 0; step < steps; ++step) {
      std::vector<std::vector<double>> J(p.size());
      std::vector<int> lo(p.size()), hi(p.size()), id;
      for (int i = 0; i < n; ++i) {
        constexpr double h = .03;
        if (i % 4 >= 2 && std::abs(At(p, i)) < 1e-9) continue;  // (a sharp corner stays sharp)
        if (i % 4 == 1 && KindOf(i / 4) != 2) continue;
        std::vector<double> q = p;
        At(q, i) += h;
        std::vector<double> z = Residual(q);
        for (std::size_t j = 0; j < z.size(); ++j) z[j] = (z[j] - r[j]) / h;
        int u0 = 0, u1 = texels;
        while (u0 < u1 && At(z, u0) == 0) ++u0;
        while (u1 > u0 && At(z, u1 - 1) == 0) --u1;
        At(lo, i) = u0;
        At(hi, i) = u1;
        At(J, i) = std::move(z);
        id.push_back(i);
      }
      const int m = Count(id), all = Count(r);
      std::vector<double> A(static_cast<std::size_t>(m) * static_cast<std::size_t>(m)), g(static_cast<std::size_t>(m));
      for (int a = 0; a < m; ++a) {
        const int ia = At(id, a);
        const std::vector<double>& ja = At(J, ia);
        for (int j = 0; j < all; ++j) At(g, a) -= At(ja, j) * At(r, j);
        for (int b = 0; b <= a; ++b) {
          const int ib = At(id, b);
          const std::vector<double>& jb = At(J, ib);
          const int l0 = std::max(At(lo, ia), At(lo, ib)), l1 = std::min(At(hi, ia), At(hi, ib));
          double t = 0;
          for (int j = l0; j < l1; ++j) t += At(ja, j) * At(jb, j);
          for (int j = texels; j < all; ++j) t += At(ja, j) * At(jb, j);
          At(A, a * m + b) = At(A, b * m + a) = t;
        }
      }
      bool got = false;
      const double before = e;
      for (int attempt = 0; attempt < 6; ++attempt) {
        const std::vector<double> d = SolveDamped(A, g, mu, m);
        std::vector<double> q = p;
        for (int a = 0; a < m; ++a) At(q, At(id, a)) += std::clamp(At(d, a), -.8, .8);
        for (int i = 0; i < n; ++i)
          if (i % 4 >= 2) At(q, i) = std::abs(At(q, i));
        std::vector<double> z = Residual(q);
        const bool valid = Valid();
        const double now = Squares(z);
        if (valid && now < e) {
          e = now;
          p = std::move(q);
          r = std::move(z);
          mu = std::max(mu / 5, 1e-6);
          got = true;
          break;
        }
        mu *= 6;
      }
      if (!got || before - e < .02) break;
    }
    Residual(p);  // (sets the edges and the coverage to the best found)
    double sum = 0;
    for (std::size_t i = 0; i < cover_.size(); ++i) sum += (cover_[i] - c_->c[i]) * (cover_[i] - c_->c[i]);
    rms = std::sqrt(sum / c_->m0);
    return e;
  }

  // Drops edges, straightens nearly straight ones and sharpens corners for as long as that costs less than `lam` an edge.
  void Simplify(double lam) {
    double e = Improve(25), score = Score(e, lam);
    for (int round = 0; round < 60; ++round) {
      std::vector<Polygon> tries;
      for (int l = 0; l < Count(loops); ++l) {
        Trace(At(loops, l), nullptr, 1);
        for (int i = 0; i < Count(At(loops, l)); ++i) {
          const Edge x = At(At(loops, l), i);
          const int n = Count(At(loops, l));
          if (n > 3 && x.len < dropMax) {
            Polygon g = Copy();
            Edges& E = At(g.loops, l);
            Edge& before = At(E, (i + n - 1) % n);
            const Edge& after = At(E, (i + 1) % n);
            const double d = AngleDiff(before.ang, after.ang);
            P2 v;
            if (d > .25 && d < kPi - .25 && Meet(before, after, v) && Len(v - x.s) < dropMax && Len(v - x.e) < dropMax) {
              const double a = Len(v - x.s) + .5 * std::abs(before.a), b = Len(v - x.e) + .5 * std::abs(x.b);
              before.a = std::max(a, .3);
              before.b = std::max(b, .3);
              E.erase(E.begin() + i);
              tries.push_back(std::move(g));
            }
          }
          if (x.kind == 2) {
            const double t = std::fmod(std::fmod(x.ang, kPi) + kPi, kPi);
            if (t < .13 || t > kPi - .13 || std::abs(t - kPi / 2) < .13) {
              Polygon g = Copy();
              Edge& y = At(At(g.loops, l), i);
              const P2 mid = (x.s + x.e) * .5;
              const bool level = std::abs(t - kPi / 2) >= .13;
              y.kind = level ? 0 : 1;
              y.off = level ? mid.y : mid.x;
              y.rx = mid.x;
              y.ry = mid.y;
              y.ang = level ? (std::cos(x.ang) > 0 ? 0 : kPi) : (std::sin(x.ang) > 0 ? kPi / 2 : -kPi / 2);
              tries.push_back(std::move(g));
            }
          }
          const double cut = std::abs(x.a) + std::abs(x.b);
          if (cut > 1e-9 && cut < cutMax) {
            Polygon g = Copy();
            Edge& y = At(At(g.loops, l), i);
            y.a = y.b = 0;
            tries.push_back(std::move(g));
          }
        }
      }
      const Polygon* best = nullptr;
      double bestScore = score;
      for (Polygon& g : tries) {
        if (!g.Valid()) continue;
        const double s = g.Score(g.Improve(5), lam);
        if (s < bestScore - .01) {
          bestScore = s;
          best = &g;
        }
      }
      if (!best) break;
      loops = best->loops;
      e = Improve(12);
      score = Score(e, lam);
    }
  }

  // A rounding much longer on one side than on the other is mostly no rounding but a short straight edge that Simplify() took for one
  // (a leg that kicks out at the foot). The edge goes back in, with sharp corners, where that is as close to the picture: the atlas's
  // letters end their strokes in straight cuts.
  void Unround() {
    constexpr double kUneven = 3.0, kLeast = 4.0, kTie = 1.03;
    Improve(5);
    for (int l = 0; l < Count(loops); ++l)
      for (int i = 0; i < Count(At(loops, l)); ++i) {
        const Edge x = At(At(loops, l), i);
        const double a = std::abs(x.a), b = std::abs(x.b);
        if (std::max(a, b) < kLeast || std::max(a, b) < kUneven * std::min(a, b)) continue;
        Polygon g = Copy();
        Edges& E = At(g.loops, l);
        Trace(E, nullptr, 1);
        const Edge& next = At(E, (i + 1) % Count(E));
        const P2 v = At(E, i).e;
        // (the curve leaves its two edges slowly: the straight edge in its place is shorter)
        const P2 from = v - At(E, i).Dir() * (a * .75), to = v + next.Dir() * (b * .75), mid = (from + to) * .5;
        Edge n;
        n.kind = 2;
        n.rx = mid.x;
        n.ry = mid.y;
        n.ang = std::atan2(to.y - from.y, to.x - from.x);
        At(E, i).a = At(E, i).b = 0;
        E.insert(E.begin() + i + 1, n);
        if (!g.Valid()) continue;
        g.Improve(25);
        if (g.rms > rms * kTie) continue;
        loops = std::move(g.loops);
        rms = g.rms;
        ++i;
      }
    Improve(1);
  }

  // Corners rounded by less than `below` between level and upright edges become sharp; with `acute`, pointed ones too.
  void Sharpen(double below, bool acute) {
    for (Edges& E : loops)
      for (int i = 0; i < Count(E); ++i) {
        Edge& x = At(E, i);
        const Edge& y = At(E, (i + 1) % Count(E));
        if (x.kind < 2 && y.kind < 2 && (std::abs(x.a) + std::abs(x.b)) / 2 < below) x.a = x.b = 0;
        if (acute && AngleDiff(x.ang, y.ang) > 1.95 && std::abs(x.a) + std::abs(x.b) < 14 && E.size() > 4) x.a = x.b = 0;
      }
  }

 private:
  Polygon Copy() const {
    Polygon g(*c_, k_);
    g.cutMax = cutMax;
    g.dropMax = dropMax;
    g.loops = loops;
    return g;
  }
  bool Valid() {
    for (Edges& E : loops)
      if (E.size() < 2 || !Trace(E, nullptr, 1)) return false;
    return true;
  }
  double Score(double e, double lam) const {
    for (const Edges& E : loops)
      for (const Edge& x : E) e += (x.kind == 2 ? 1.5 : 1) * lam + (std::abs(x.a) + std::abs(x.b) > 1e-9 ? lam * .5 : 0);
    return e;
  }
  double Sample(double x, double y) const {
    const double fx = x - .5, fy = y - .5;
    const int ix = static_cast<int>(std::floor(fx)), iy = static_cast<int>(std::floor(fy));
    const double tx = fx - ix, ty = fy - iy;
    double s = 0;
    for (int j = 0; j < 2; ++j)
      for (int i = 0; i < 2; ++i) {
        const int a = ix + i, b = iy + j;
        if (a < 0 || b < 0 || a >= c_->w || b >= c_->h) continue;
        s += (i == 0 ? 1 - tx : tx) * (j == 0 ? 1 - ty : ty) * At(c_->c, b * c_->w + a);
      }
    return s;
  }
  static double Squares(const std::vector<double>& r) {
    double s = 0;
    for (const double z : r) s += z * z;
    return s;
  }
  int KindOf(int j) const {
    for (const Edges& E : loops) {
      if (j < Count(E)) return At(E, j).kind;
      j -= Count(E);
    }
    return 0;
  }
  // four parameters an edge: offset, angle x 8, the two cuts
  std::vector<double> Get() const {
    std::vector<double> p;
    for (const Edges& E : loops)
      for (const Edge& e : E) {
        p.push_back(e.off);
        p.push_back(e.kind == 2 ? e.ang * 8 : 0);
        p.push_back(e.a);
        p.push_back(e.b);
      }
    return p;
  }
  void Set(const std::vector<double>& p) {
    std::size_t i = 0;
    for (Edges& E : loops)
      for (Edge& e : E) {
        e.off = p[i];
        if (e.kind == 2) e.ang = p[i + 1] / 8;
        e.a = p[i + 2];
        e.b = p[i + 3];
        i += 4;
      }
  }
  std::vector<double> Residual(const std::vector<double>& p) {
    Set(p);
    Cover(Outline(5), acc_, cover_, c_->w, c_->h);
    const std::size_t m = cover_.size(), corners = p.size() / 4;
    std::vector<double> r(m + corners + priors.size());
    for (std::size_t i = 0; i < m; ++i) r[i] = (cover_[i] - c_->c[i]) / .06;
    for (std::size_t i = 0; i < corners; ++i) r[m + i] = (std::abs(p[4 * i + 2]) - std::abs(p[4 * i + 3])) * .35;
    for (std::size_t i = 0; i < priors.size(); ++i) {
      const Prior& q = priors[i];
      double s = -q.t;
      for (int j = 0; j < q.n; ++j) s += q.w[j] * At(p, q.i[j]);
      r[m + corners + i] = s / q.s;
    }
    return r;
  }

  const Cell* c_;
  double k_;
  std::vector<double> acc_, cover_;
};

// ---- one set of heights, stem widths and corner radii for the whole alphabet ----

struct Weighted {
  double v, w;
};
std::vector<Weighted> Modes(std::vector<Weighted> left, double width, double half, double least) {
  std::vector<Weighted> r;
  while (!left.empty()) {
    double best = 0, centre = 0;
    for (const Weighted& q : left) {
      double s = 0;
      for (const Weighted& z : left) {
        const double d = (z.v - q.v) / width;
        s += z.w * std::exp(-.5 * d * d);
      }
      if (s > best) {
        best = s;
        centre = q.v;
      }
    }
    if (best < least) break;
    double w = 0, sum = 0;
    int n = 0;
    std::vector<Weighted> rest;
    for (const Weighted& z : left) {
      if (std::abs(z.v - centre) <= half) {
        w += z.w;
        sum += z.v * z.w;
        ++n;
      } else {
        rest.push_back(z);
      }
    }
    if (n > 1) r.push_back({sum / w, static_cast<double>(n)});
    left = std::move(rest);
  }
  return r;
}
bool Nearest(const std::vector<Weighted>& modes, double v, double half, double& out) {
  bool found = false;
  for (const Weighted& q : modes)
    if (std::abs(q.v - v) <= half && (!found || std::abs(q.v - v) < std::abs(out - v))) {
      out = q.v;
      found = true;
    }
  return found;
}

struct Upright {
  int param;  // of the edge's offset
  const Edge* e;
};
struct Stem {
  int left, right;  // offset parameters
  double w;
};
std::vector<Stem> StemsOf(const Polygon& g) {
  std::vector<Upright> v;
  int at = 0;
  for (const Edges& E : g.loops)
    for (const Edge& e : E) {
      if (e.kind == 1) v.push_back({at, &e});
      at += 4;
    }
  std::vector<Stem> r;
  for (const Upright& a : v) {
    if (std::sin(a.e->ang) >= 0) continue;
    const Upright* best = nullptr;
    for (const Upright& b : v) {
      if (std::sin(b.e->ang) <= 0 || b.e->off <= a.e->off) continue;
      const double both = std::min(std::max(a.e->s.y, a.e->e.y), std::max(b.e->s.y, b.e->e.y)) - std::max(std::min(a.e->s.y, a.e->e.y), std::min(b.e->s.y, b.e->e.y));
      if (both > 2.5 && (!best || b.e->off < best->e->off)) best = &b;
    }
    if (best) r.push_back({a.param, best->param, best->e->off - a.e->off});
  }
  return r;
}

void Agree(std::vector<Polygon>& glyphs, const std::vector<double>& base) {
  std::vector<Weighted> heights, stems, outer, inner;
  const auto baseOf = [&](const Polygon& g) { return At(base, std::min(g.Of().line, Count(base) - 1)); };
  const auto corner = [](const Edge& x, const Edge& y) { return x.kind < 2 && y.kind < 2 && x.a + x.b > 0; };
  for (const Polygon& g : glyphs) {
    for (const Edges& E : g.loops)
      for (int i = 0; i < Count(E); ++i) {
        const Edge &x = At(E, i), &y = At(E, (i + 1) % Count(E));
        if (x.kind == 0) heights.push_back({x.off - baseOf(g), std::max(1.0, std::min(x.len, 8.0))});
        if (corner(x, y)) (Cross(x.Dir(), y.Dir()) > 0 ? outer : inner).push_back({(x.a + x.b) / 2, 1.0});
      }
    for (const Stem& t : StemsOf(g)) stems.push_back({t.w, 1.0});
  }
  std::vector<Weighted> mh = Modes(heights, .06, .22, 6);
  const std::vector<Weighted> ms = Modes(stems, .08, .27, 3), mo = Modes(outer, .35, .8, 3), mi = Modes(inner, .3, .7, 3);
  mh.push_back({0, 99});
  for (Polygon& g : glyphs) {
    const double b = baseOf(g);
    struct Free {
      double ang;
      int param;
    };
    std::vector<Free> sloped;
    g.priors.clear();
    int at = 0;
    double t = 0;
    for (const Edges& E : g.loops)
      for (int i = 0; i < Count(E); ++i, at += 4) {
        const Edge &x = At(E, i), &y = At(E, (i + 1) % Count(E));
        if (x.kind == 0 && Nearest(mh, x.off - b, .25, t)) g.priors.push_back({{at, 0}, {1, 0}, 1, t + b, .004});
        if (x.kind == 2 && x.len > 4) sloped.push_back({x.ang, at});
        if (corner(x, y) && Nearest(Cross(x.Dir(), y.Dir()) > 0 ? mo : mi, (x.a + x.b) / 2, .9, t)) {
          g.priors.push_back({{at + 2, 0}, {1, 0}, 1, t, .03});
          g.priors.push_back({{at + 3, 0}, {1, 0}, 1, t, .03});
        }
      }
    for (const Stem& s : StemsOf(g))
      if (Nearest(ms, s.w, .3, t)) g.priors.push_back({{s.right, s.left}, {1, -1}, 2, t, .004});
    for (std::size_t i = 0; i < sloped.size(); ++i)
      for (std::size_t j = i + 1; j < sloped.size(); ++j) {  // nearly parallel edges become parallel
        const double d = sloped[i].ang - sloped[j].ang, n = std::nearbyint(d / kPi) * kPi;
        if (std::abs(d - n) < .09) g.priors.push_back({{sloped[i].param + 1, sloped[j].param + 1}, {1, -1}, 2, n * 8, .01});
      }
    g.Improve(30);
  }
}

// ---- accented letters: the plain letter moved into place, and one accent shape for all letters of the same case ----

struct Split {
  char base;
  char mark;  // ` ' ^ ~ : o ,
};
bool SplitAccent(unsigned code, Split& s) {
  static constexpr char kBase[] = "AAAAAA_CEEEEIIII_NOOOOO__UUUUY__aaaaaa_ceeeeiiii_nooooo__uuuuy_y";
  static constexpr char kMark[] = "`'^~:o_,`'^:`'^:_~`'^~:__`'^:'__`'^~:o_,`'^:`'^:_~`'^~:__`'^:'_:";
  if (code < 0xC0 || code > 0xFF || kBase[code - 0xC0] == '_') return false;
  s = {kBase[code - 0xC0], kMark[code - 0xC0]};
  return true;
}

struct Accented {
  const Cell* c = nullptr;
  int shape = -1;
  Loops base;
  std::vector<double> rest;  // the coverage the plain letter leaves
  std::vector<double> acc, out;

  void Place(const Loops& letter, double dy, double edge, bool below) {
    const int from = below ? 0 : std::max(0, static_cast<int>(std::ceil(edge + 1.5))), to = below ? std::min(c->h, static_cast<int>(std::floor(edge - 1))) : c->h;
    const auto error = [&](double x) {
      Cover(Moved(letter, x, dy), acc, out, c->w, c->h);
      double e = 0;
      for (int i = from * c->w; i < to * c->w; ++i) e += (At(out, i) - At(c->c, i)) * (At(out, i) - At(c->c, i));
      return e;
    };
    double best = 1e9, dx = 0;
    for (int i = -48; i <= 48; ++i) {
      const double x = i * .25, e = error(x);
      if (e < best) {
        best = e;
        dx = x;
      }
    }
    for (double s = .12; s > .004; s /= 2)
      for (bool again = true; again;) {
        again = false;
        for (const double q : {s, -s}) {
          const double e = error(dx + q);
          if (e < best) {
            best = e;
            dx += q;
            again = true;
          }
        }
      }
    base = Moved(letter, dx, dy);
    Cover(base, acc, out, c->w, c->h);
    rest.assign(out.size(), 0.0);
    const int cut = static_cast<int>(std::nearbyint(edge));
    for (int y = 0; y < c->h; ++y)
      for (int x = 0; x < c->w; ++x)
        if (below ? y >= cut : y < cut) At(rest, y * c->w + x) = std::max(0.0, At(c->c, y * c->w + x) - At(out, y * c->w + x));
  }
  // Where the accent `a` explains the rest best; returns the error left.
  double Fit(const Loops& a, double& bx, double& by) {
    double m = 0, mx = 0, my = 0, am = 0, ax = 0, ay = 0;
    Cover(a, acc, out, c->w, c->h);
    for (int i = 0; i < Count(rest); ++i) {
      const double x = i % c->w + .5, y = i / c->w + .5;
      m += At(rest, i);
      mx += At(rest, i) * x;
      my += At(rest, i) * y;
      am += At(out, i);
      ax += At(out, i) * x;
      ay += At(out, i) * y;
    }
    bx = by = 0;
    if (m <= 0 || am <= 0) return 9;
    bx = mx / m - ax / am;
    by = my / m - ay / am;
    const auto error = [&](double x, double y) {
      Cover(Moved(a, x, y), acc, out, c->w, c->h);
      double e = 0;
      for (std::size_t i = 0; i < out.size(); ++i) e += (out[i] - rest[i]) * (out[i] - rest[i]);
      return e;
    };
    double best = error(bx, by);
    for (double s = .4; s > .01; s /= 2)
      for (bool again = true; again;) {
        again = false;
        for (const P2 q : {P2{s, 0}, P2{-s, 0}, P2{0, s}, P2{0, -s}}) {
          const double e = error(bx + q.x, by + q.y);
          if (e < best - 1e-9) {
            best = e;
            bx += q.x;
            by += q.y;
            again = true;
          }
        }
      }
    return std::sqrt(best / std::max(m, 1.0));
  }
};

}  // namespace

Loops FitPolygon(const Cell& cell, double slant, double& rms, int& edges) {
  Polygon p(cell, slant);
  p.Start(9);
  rms = 0;
  edges = 0;
  if (p.loops.empty()) return {};
  p.Simplify(8);
  p.cutMax = 9;
  p.Simplify(25);
  p.Unround();
  rms = p.rms;
  edges = p.EdgeCount();
  return p.Outline(12);
}

// ---- installed fonts ---------------------------------------------------------------------------------------------------------

namespace {

class Face {
 public:
  explicit Face(const wchar_t* name) {
    dc_ = CreateCompatibleDC(nullptr);
    if (!dc_) return;
    font_ = CreateFontW(-kEm, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_TT_ONLY_PRECIS, CLIP_DEFAULT_PRECIS, DEFAULT_QUALITY, DEFAULT_PITCH | FF_DONTCARE, name);
    if (!font_) return;
    old_ = SelectObject(dc_, font_);
    wchar_t got[LF_FACESIZE] = {};
    GetTextFaceW(dc_, LF_FACESIZE, got);
    ok_ = _wcsicmp(got, name) == 0;  // (a missing font is replaced by Windows: its letters would be another shape)
  }
  Face(const Face&) = delete;
  Face& operator=(const Face&) = delete;
  ~Face() {
    if (old_) SelectObject(dc_, old_);
    if (font_) DeleteObject(font_);
    if (dc_) DeleteDC(dc_);
  }
  bool Ok() const { return ok_; }
  bool Outline(wchar_t ch, Loops& out) const {
    out.clear();
    if (!ok_) return false;
    WORD index = 0xFFFF;
    if (GetGlyphIndicesW(dc_, &ch, 1, &index, GGI_MARK_NONEXISTING_GLYPHS) != 1 || index == 0xFFFF) return false;
    const MAT2 same = {{0, 1}, {0, 0}, {0, 0}, {0, 1}};
    GLYPHMETRICS gm = {};
    const DWORD size = GetGlyphOutlineW(dc_, ch, GGO_NATIVE | GGO_UNHINTED, &gm, 0, nullptr, &same);
    if (size == GDI_ERROR || size == 0) return false;
    std::vector<std::uint8_t> data(size);
    if (GetGlyphOutlineW(dc_, ch, GGO_NATIVE | GGO_UNHINTED, &gm, size, data.data(), &same) == GDI_ERROR) return false;
    const auto point = [](const std::uint8_t* p) {
      const auto one = [](const FIXED& f) { return (f.value + f.fract / 65536.0) / kEm; };
      const POINTFX v = Word<POINTFX>(p);
      return P2{one(v.x), one(v.y)};
    };
    std::size_t at = 0;
    while (at + sizeof(TTPOLYGONHEADER) <= data.size()) {
      const TTPOLYGONHEADER head = Word<TTPOLYGONHEADER>(data.data() + at);
      if (head.cb < sizeof head || head.cb > data.size() - at) return false;
      const std::size_t end = at + head.cb;
      Loop loop;
      loop.push_back(point(data.data() + at + offsetof(TTPOLYGONHEADER, pfxStart)));
      std::size_t q = at + sizeof head;
      while (q + 2 * sizeof(WORD) <= end) {
        const WORD type = Word<WORD>(data.data() + q), n = Word<WORD>(data.data() + q + sizeof(WORD));
        q += 2 * sizeof(WORD);
        if (n == 0 || q + n * sizeof(POINTFX) > end) return false;
        std::vector<P2> p(n);
        for (std::size_t i = 0; i < n; ++i) p[i] = point(data.data() + q + i * sizeof(POINTFX));
        q += n * sizeof(POINTFX);
        if (type == TT_PRIM_LINE) {
          loop.insert(loop.end(), p.begin(), p.end());
        } else if (type == TT_PRIM_QSPLINE) {  // control points; a point on the curve halfway between two of them
          for (std::size_t i = 0; i + 1 < p.size(); ++i) {
            const P2 a = loop.back(), b = p[i], c = i + 2 < p.size() ? (p[i] + p[i + 1]) * .5 : p[i + 1];
            for (int k = 1; k <= kSegments; ++k) {
              const double s = k / static_cast<double>(kSegments), u = 1 - s;
              loop.push_back(a * (u * u) + b * (2 * u * s) + c * (s * s));
            }
          }
        } else if (type == TT_PRIM_CSPLINE) {
          for (std::size_t i = 0; i + 2 < p.size(); i += 3) {
            const P2 a = loop.back(), b = p[i], c = p[i + 1], d = p[i + 2];
            for (int k = 1; k <= kSegments; ++k) {
              const double s = k / static_cast<double>(kSegments), u = 1 - s;
              loop.push_back(a * (u * u * u) + b * (3 * u * u * s) + c * (3 * u * s * s) + d * (s * s * s));
            }
          }
        } else {
          return false;
        }
      }
      if (loop.size() >= 3) out.push_back(std::move(loop));
      at = end;
    }
    return !out.empty();
  }

 private:
  static constexpr int kEm = 2048;
  static constexpr int kSegments = 10;
  HDC dc_ = nullptr;
  HFONT font_ = nullptr;
  HGDIOBJ old_ = nullptr;
  bool ok_ = false;
};

Loops Laid(const Loops& em, const FontSpec& f, double ox, double oy) {
  Loops r = em;
  for (Loop& l : r)
    for (P2& p : l) p = {ox + f.scaleX * p.x + f.slant * f.scaleY * p.y, oy - f.scaleY * p.y};
  return r;
}

struct Laying {
  double ox = 0, oy = 0, rms = 9;
};
// Lays an installed letter over the atlas's: smallest squared coverage error, from the common centre. baseline: fixed when given.
Laying Lay(const Cell& c, const Loops& em, const FontSpec& f, const double* baseline) {
  const Loops at0 = Laid(em, f, 0, 0);
  double area = 0, cx = 0, cy = 0;
  for (const Loop& l : at0)
    for (std::size_t i = 0; i < l.size(); ++i) {
      const P2 a = l[i], b = l[(i + 1) % l.size()];
      const double k = Cross(a, b);
      area += k;
      cx += (a.x + b.x) * k;
      cy += (a.y + b.y) * k;
    }
  Laying r;
  if (std::abs(area) < 1e-9) return r;
  cx /= 3 * area;
  cy /= 3 * area;
  std::vector<double> acc, out;
  const auto error = [&](double x, double y) {
    Cover(Moved(at0, x, y), acc, out, c.w, c.h);
    double e = 0;
    for (std::size_t i = 0; i < out.size(); ++i) e += (out[i] - c.c[i]) * (out[i] - c.c[i]);
    return e;
  };
  r.ox = c.mx - cx;
  r.oy = baseline ? *baseline : c.my - cy;
  double best = error(r.ox, r.oy);
  for (double s = .2; s > .004; s /= 2)
    for (bool again = true; again;) {
      again = false;
      for (const P2 q : {P2{s, 0}, P2{-s, 0}, P2{0, s}, P2{0, -s}}) {
        if (q.y != 0 && baseline) continue;
        const double e = error(r.ox + q.x, r.oy + q.y);
        if (e < best) {
          best = e;
          r.ox += q.x;
          r.oy += q.y;
          again = true;
        }
      }
    }
  r.rms = std::sqrt(best / c.m0);
  return r;
}

}  // namespace

bool FaceOutline(const wchar_t* face, wchar_t ch, Loops& out) { return Face(face).Outline(ch, out); }

// ---- distance ----------------------------------------------------------------------------------------------------------------

std::vector<float> Distance(const Loops& loops, int w, int h, int samples) {
  const int gw = w * samples, gh = h * samples;
  const double S = samples;
  std::vector<float> d2(static_cast<std::size_t>(gw) * static_cast<std::size_t>(gh), static_cast<float>(kReach * kReach));
  std::vector<int> turn(static_cast<std::size_t>(gw + 1) * static_cast<std::size_t>(gh), 0);  // winding changes, summed along the row
  for (const Loop& l : loops)
    for (std::size_t i = 0; i < l.size(); ++i) {
      const P2 a = l[i], b = l[(i + 1) % l.size()];
      const P2 e = b - a;
      const double ee = Dot(e, e);
      if (ee < 1e-18) continue;
      const int x0 = std::max(0, static_cast<int>(std::floor((std::min(a.x, b.x) - kReach) * S))), x1 = std::min(gw - 1, static_cast<int>(std::ceil((std::max(a.x, b.x) + kReach) * S)));
      const int y0 = std::max(0, static_cast<int>(std::floor((std::min(a.y, b.y) - kReach) * S))), y1 = std::min(gh - 1, static_cast<int>(std::ceil((std::max(a.y, b.y) + kReach) * S)));
      for (int j = y0; j <= y1; ++j) {
        const double py = (j + .5) / S - a.y;
        for (int k = x0; k <= x1; ++k) {
          const double px = (k + .5) / S - a.x, t = std::clamp((px * e.x + py * e.y) / ee, 0.0, 1.0);
          const double qx = px - t * e.x, qy = py - t * e.y;
          float& best = At(d2, j * gw + k);
          best = std::min(best, static_cast<float>(qx * qx + qy * qy));
        }
      }
      if (a.y == b.y) continue;
      const int way = a.y < b.y ? 1 : -1;  // rows whose centre is in [low, high): crossed once; every sample right of the crossing counts it
      const double low = std::min(a.y, b.y), high = std::max(a.y, b.y);
      for (int j = std::max(0, static_cast<int>(std::ceil(low * S - .5))); j < gh && (j + .5) / S < high; ++j) {
        const double x = a.x + ((j + .5) / S - a.y) / e.y * e.x;
        const int k = std::clamp(static_cast<int>(std::ceil(x * S - .5)), 0, gw);
        At(turn, j * (gw + 1) + k) += way;
      }
    }
  for (int j = 0; j < gh; ++j) {
    int wind = 0;
    for (int k = 0; k < gw; ++k) {
      wind += At(turn, j * (gw + 1) + k);
      float& v = At(d2, j * gw + k);
      v = wind != 0 ? std::sqrt(v) : -std::sqrt(v);
    }
  }
  return d2;
}

std::uint8_t EncodeDistance(float d) { return static_cast<std::uint8_t>(std::clamp((d + 3.0f) * (255.0f / 4.0f), 0.0f, 255.0f) + 0.5f); }
float DecodeDistance(std::uint8_t b) { return static_cast<float>(b) * (4.0f / 255.0f) - 3.0f; }

// ---- lookup and pair gaps ----------------------------------------------------------------------------------------------------

void IndexShapes(FontData& f) {
  std::map<std::uint32_t, std::uint16_t> m;
  for (std::size_t i = 0; i < f.shapes.size(); ++i) {
    const TableGlyph& t = f.shapes[i].t;
    m.emplace(static_cast<std::uint32_t>(t.v) << 16 | static_cast<std::uint32_t>(t.u), static_cast<std::uint16_t>(i));
  }
  f.at.clear();
  f.atShape.clear();
  for (const auto& [key, i] : m) {
    f.at.push_back(key);
    f.atShape.push_back(i);
  }
}

int FindShape(const FontData& f, float u0, float v0, float u1) {
  if (!(u0 > -0.25f && v0 > -0.25f && u0 < 4096.f && v0 < 4096.f)) return -1;
  const std::uint32_t key = static_cast<std::uint32_t>(v0 + 0.25f) << 16 | static_cast<std::uint32_t>(u0 + 0.25f);
  const auto it = std::lower_bound(f.at.begin(), f.at.end(), key);
  if (it == f.at.end() || *it != key) return -1;
  const int i = f.atShape[static_cast<std::size_t>(it - f.at.begin())];
  return std::abs(u1 - u0 - At(f.shapes, i).t.w) <= 1.01f ? i : -1;  // (a letter cut off at a window's side is left alone)
}

CutLetter FindCutShape(const FontData& f, float u0, float v0, float u1, float v1) {
  const auto on = [](float at, float edge) { return at - edge > -0.25f && at - edge < 0.75f; };  // (quads sit on the texel or on its middle)
  for (std::size_t i = 0; i < f.shapes.size(); ++i) {
    const TableGlyph& t = f.shapes[i].t;
    const float v = static_cast<float>(t.v), w = static_cast<float>(t.w), h = static_cast<float>(t.h);
    if (!on(u0, static_cast<float>(t.u)) || std::abs(u1 - u0 - w) > 1.01f || v1 - v0 < h / 3 || v1 - v0 >= h) continue;
    if (on(v1, v + h) && v0 > v) return {static_cast<int>(i), v1 - h, v1};
    if (on(v0, v) && v1 < v + h) return {static_cast<int>(i), v0, v0 + h};
  }
  return {};
}

namespace {

// The ink's left and right edge in rows of a quarter texel from the baseline, for the white between two letters.
void MakeGaps(FontData& f, const std::vector<double>& baseline, const std::vector<int>& cellX0) {
  constexpr int N = 360, kZero = 240, kNear = 4;
  constexpr float kNone = 1e9f;
  const std::size_t n = f.shapes.size();
  std::vector<float> left(n * N, kNone), right(n * N, -kNone), boxL(n, kNone), boxR(n, -kNone);
  for (std::size_t g = 0; g < n; ++g) {
    const Shape& s = f.shapes[g];
    if (!s.drawn) continue;
    const double dx = cellX0[g] - static_cast<double>(s.t.u);
    for (const Loop& l : s.loops)
      for (std::size_t i = 0; i < l.size(); ++i) {
        const P2 a = l[i], b = l[(i + 1) % l.size()];
        const int steps = std::max(1, static_cast<int>(std::ceil(std::max(std::abs(b.y - a.y), std::abs(b.x - a.x)) * 8)));
        for (int k = 0; k <= steps; ++k) {
          const float x = static_cast<float>(a.x + (b.x - a.x) * k / steps + dx);
          const int q = static_cast<int>(std::floor((a.y + (b.y - a.y) * k / steps - baseline[g]) * 4)) + kZero;
          if (q < 0 || q >= N) continue;
          float &lo = left[g * N + static_cast<std::size_t>(q)], &hi = right[g * N + static_cast<std::size_t>(q)];
          lo = std::min(lo, x);
          hi = std::max(hi, x);
          boxL[g] = std::min(boxL[g], x);
          boxR[g] = std::max(boxR[g], x);
        }
      }
  }
  std::vector<float> wide(n * N, kNone);  // the left edge within a texel of height
  for (std::size_t g = 0; g < n; ++g)
    for (int q = 0; q < N; ++q)
      for (int j = std::max(0, q - kNear); j <= std::min(N - 1, q + kNear); ++j) {
        float& v = wide[g * N + static_cast<std::size_t>(q)];
        v = std::min(v, left[g * N + static_cast<std::size_t>(j)]);
      }
  f.gap.assign(n * n, kNoGap);
  for (std::size_t a = 0; a < n; ++a) {
    if (!f.shapes[a].drawn) continue;
    for (std::size_t b = 0; b < n; ++b) {
      if (!f.shapes[b].drawn) continue;
      float m = kNone;
      for (std::size_t q = 0; q < N; ++q)
        if (right[a * N + q] > -1e8f && wide[b * N + q] < 1e8f) m = std::min(m, wide[b * N + q] - right[a * N + q]);
      if (m > 1e8f) m = boxL[b] - boxR[a];
      f.gap[a * n + b] = m + f.shapes[a].t.advance;
    }
  }
}

// ---- the store: 'HP2G', version, checksum of the rest, atlas cells' checksum, count; per letter: shape, loops, points ----
constexpr std::uint32_t kStoreMagic = 0x47325048u, kStoreVersion = 2;  // 2: the feet of R, K and k
std::uint32_t Checksum(const void* data, std::size_t n) {
  std::uint32_t h = 2166136261u;
  const auto* p = static_cast<const std::uint8_t*>(data);
  for (std::size_t i = 0; i < n; ++i) h = (h ^ p[i]) * 16777619u;
  return h;
}
void Put(std::vector<std::uint8_t>& out, std::uint32_t v) {
  for (int i = 0; i < 4; ++i) out.push_back(static_cast<std::uint8_t>(v >> (8 * i)));
}
void PutF(std::vector<std::uint8_t>& out, double d) {
  const float f = static_cast<float>(d);
  std::uint32_t v;
  std::memcpy(&v, &f, 4);
  Put(out, v);
}
std::vector<std::uint8_t> Pack(const FontData& f, std::uint32_t atlas) {
  std::vector<std::uint8_t> body, out;
  Put(body, atlas);
  Put(body, static_cast<std::uint32_t>(f.shapes.size()));
  for (const Shape& s : f.shapes) {
    Put(body, s.drawn ? static_cast<std::uint32_t>(s.loops.size()) : 0);
    if (!s.drawn) continue;
    for (const Loop& l : s.loops) {
      Put(body, static_cast<std::uint32_t>(l.size()));
      for (const P2& p : l) {
        PutF(body, p.x);
        PutF(body, p.y);
      }
    }
  }
  Put(out, kStoreMagic);
  Put(out, kStoreVersion);
  Put(out, Checksum(body.data(), body.size()));
  out.insert(out.end(), body.begin(), body.end());
  return out;
}
bool Unpack(const std::vector<std::uint8_t>& in, std::uint32_t atlas, FontData& f) {
  if (in.size() < 20 || Word<std::uint32_t>(in.data()) != kStoreMagic || Word<std::uint32_t>(in.data() + 4) != kStoreVersion ||
      Word<std::uint32_t>(in.data() + 8) != Checksum(in.data() + 12, in.size() - 12) || Word<std::uint32_t>(in.data() + 12) != atlas ||
      Word<std::uint32_t>(in.data() + 16) != f.shapes.size())
    return false;
  std::size_t at = 20;
  const auto next = [&](std::uint32_t& v) {
    if (at + 4 > in.size()) return false;
    v = Word<std::uint32_t>(in.data() + at);
    at += 4;
    return true;
  };
  std::vector<Loops> all(f.shapes.size());
  for (Loops& loops : all) {
    std::uint32_t count = 0;
    if (!next(count) || count > 64) return false;
    for (std::uint32_t i = 0; i < count; ++i) {
      std::uint32_t points = 0;
      if (!next(points) || points > 4096 || at + std::size_t{8} * points > in.size()) return false;
      Loop l(points);
      for (P2& p : l) {
        p = {Word<float>(in.data() + at), Word<float>(in.data() + at + 4)};
        at += 8;
        if (!(std::abs(p.x) < 4096 && std::abs(p.y) < 4096)) return false;
      }
      loops.push_back(std::move(l));
    }
  }
  for (std::size_t i = 0; i < all.size(); ++i) {
    f.shapes[i].drawn = !all[i].empty();
    f.shapes[i].loops = std::move(all[i]);
  }
  return true;
}

// The wide italic: every plain letter fitted, the alphabet brought to one set of heights, stems and radii, then the accents.
void FitItalic(FontData& f, const std::vector<Cell>& cells, const std::vector<int>& cellOf, const std::vector<double>& base) {
  const double slant = kFontSpecs[f.font].slant;
  std::vector<int> shapeOf(cells.size(), -1);
  for (std::size_t i = 0; i < f.shapes.size(); ++i)
    if (cellOf[i] >= 0) At(shapeOf, cellOf[i]) = static_cast<int>(i);
  std::vector<Polygon> plain;
  std::vector<int> plainShape;
  std::vector<char> rounded;
  Split sp{};
  for (std::size_t i = 0; i < cells.size(); ++i) {
    const int s = shapeOf[i];
    if (s >= 0 && SplitAccent(At(f.shapes, s).t.code, sp)) continue;
    Polygon p(cells[i], slant);
    p.Start(9);
    if (p.loops.empty()) continue;
    p.Simplify(8);
    p.cutMax = 9;
    p.Simplify(25);
    p.Unround();
    const Polygon saved = p;
    p.Sharpen(2.0, true);
    p.Improve(10);
    const bool round = p.rms > saved.rms + .045;
    if (round) {
      p = saved;
      p.Sharpen(2.0, false);
    }
    plain.push_back(std::move(p));
    plainShape.push_back(s);
    rounded.push_back(round);
  }
  Agree(plain, base);
  for (std::size_t i = 0; i < plain.size(); ++i) plain[i].Sharpen(2.0, !rounded[i]);
  Agree(plain, base);

  std::map<unsigned, int> byCode;
  for (int i = 0; i < Count(plain); ++i) {
    const int s = At(plainShape, i);
    if (s < 0) continue;
    Polygon& p = At(plain, i);
    if (!(p.rms < .35)) continue;  // (not the letter: it keeps its atlas look)
    At(f.shapes, s).loops = p.Outline(12);
    At(f.shapes, s).drawn = true;
    byCode[At(f.shapes, s).t.code] = i;
  }
  std::map<int, std::vector<Accented>> groups;
  for (std::size_t i = 0; i < cells.size(); ++i) {
    const int s = shapeOf[i];
    if (s < 0 || !SplitAccent(At(f.shapes, s).t.code, sp)) continue;
    const auto letter = byCode.find(static_cast<unsigned char>(sp.base));
    if (letter == byCode.end()) continue;
    Polygon& p = At(plain, letter->second);
    Loops loops = p.Outline(12);
    const auto lowest = [](const Loop& l) { return std::max_element(l.begin(), l.end(), [](P2 a, P2 b) { return a.y < b.y; })->y; };
    if (sp.base == 'i') {  // without its dot
      const Loop stem = *std::max_element(loops.begin(), loops.end(), [&](const Loop& a, const Loop& b) { return lowest(a) < lowest(b); });
      loops.assign(1, stem);
    }
    const int lines = Count(base) - 1;
    const double own = At(base, std::min(cells[i].line, lines)), dy = own - At(base, std::min(p.Of().line, lines));
    double top = kBig;
    for (const Loop& l : loops)
      for (const P2& q : l) top = std::min(top, q.y + dy);
    const bool below = sp.mark == ',';
    Accented a;
    a.c = &cells[i];
    a.shape = s;
    a.Place(loops, dy, below ? own : top, below);
    groups[sp.mark * 2 + (sp.base >= 'a' ? 1 : 0)].push_back(std::move(a));
  }
  for (auto& [key, members] : groups) {
    double bestError = kBig;
    Loops best;
    for (const Accented& m : members) {
      Cell c = *m.c;
      c.c = m.rest;
      c.m0 = 0;
      for (const double q : c.c) c.m0 += q;
      if (c.m0 <= 0) continue;
      Polygon p(c, slant);
      p.Start(9);
      if (p.loops.empty()) continue;
      p.cutMax = 5;
      p.Simplify(14);
      p.Sharpen(1.0, true);
      p.Improve(10);
      Loops shape = p.Outline(12);
      double e = 0, x = 0, y = 0;
      for (Accented& other : members) e += other.Fit(shape, x, y);
      if (e < bestError) {
        bestError = e;
        best = std::move(shape);
      }
    }
    if (best.empty()) continue;
    for (Accented& m : members) {
      double x = 0, y = 0;
      m.Fit(best, x, y);
      Shape& s = At(f.shapes, m.shape);
      s.loops = std::move(m.base);
      for (Loop& l : Moved(best, x, y)) s.loops.push_back(std::move(l));
      s.drawn = true;
    }
  }
}

bool LayFace(FontData& f, const std::vector<Cell>& cells, const std::vector<int>& cellOf, std::vector<double>& base) {
  const FontSpec& spec = kFontSpecs[f.font];
  const Face face(spec.face);
  if (!face.Ok()) return false;
  std::vector<Loops> em(f.shapes.size());
  std::vector<std::vector<double>> found(base.size());
  for (std::size_t i = 0; i < f.shapes.size(); ++i) {
    if (cellOf[i] < 0 || !face.Outline(static_cast<wchar_t>(f.shapes[i].t.code), em[i])) continue;
    const Cell& c = At(cells, cellOf[i]);
    At(found, c.line).push_back(Lay(c, em[i], spec, nullptr).oy);
  }
  for (std::size_t l = 0; l < base.size(); ++l) {  // one baseline a line of letters, on a whole texel
    std::vector<double>& v = found[l];
    if (v.empty()) continue;
    std::sort(v.begin(), v.end());
    base[l] = std::nearbyint(v[static_cast<std::size_t>(std::nearbyint(static_cast<double>(v.size()) / 2)) % v.size()]);
  }
  for (std::size_t i = 0; i < f.shapes.size(); ++i) {
    if (em[i].empty()) continue;
    const Cell& c = At(cells, cellOf[i]);
    const Laying l = Lay(c, em[i], spec, &At(base, c.line));
    if (!(l.rms < .5)) continue;
    f.shapes[i].loops = Laid(em[i], spec, l.ox, l.oy);
    f.shapes[i].drawn = true;
  }
  return true;
}

// Each letter's distances on a tile of its own, the tiles in shelves.
bool MakeTexture(FontData& f, const std::vector<Cell>& cells, const std::vector<int>& cellOf, Texture& tex) {
  const FontSpec& spec = kFontSpecs[f.font];
  const int S = spec.samples;
  constexpr int kWidth = 2048, kMost = 16384;
  struct Tile {
    int shape, x, y, w, h;  // texels
    int px, py;             // place in the texture, samples
  };
  std::vector<Tile> tiles;
  for (int i = 0; i < Count(f.shapes); ++i) {
    const Shape& s = At(f.shapes, i);
    if (!s.drawn) continue;
    double x0 = kBig, y0 = kBig, x1 = -kBig, y1 = -kBig;
    for (const Loop& l : s.loops)
      for (const P2& p : l) {
        x0 = std::min(x0, p.x);
        y0 = std::min(y0, p.y);
        x1 = std::max(x1, p.x);
        y1 = std::max(y1, p.y);
      }
    Tile t = {i, static_cast<int>(std::floor(x0)) - kRoom, static_cast<int>(std::floor(y0)) - kRoom, 0, 0, 0, 0};
    t.w = static_cast<int>(std::ceil(x1)) + kRoom - t.x;
    t.h = static_cast<int>(std::ceil(y1)) + kRoom - t.y;
    if (t.w <= 0 || t.h <= 0 || t.w * S + 1 > kWidth) return false;
    tiles.push_back(t);
  }
  if (tiles.empty()) return false;
  std::stable_sort(tiles.begin(), tiles.end(), [](const Tile& a, const Tile& b) { return a.h > b.h; });
  int x = 0, y = 0, shelf = 0;
  for (Tile& t : tiles) {
    const int w = t.w * S + 1, h = t.h * S + 1;  // (a free sample between two tiles)
    if (x + w > kWidth) {
      x = 0;
      y += shelf;
      shelf = 0;
    }
    t.px = x;
    t.py = y;
    x += w;
    shelf = std::max(shelf, h);
  }
  const int height = y + shelf;
  if (height > kMost) return false;
  tex.w = static_cast<std::uint32_t>(kWidth);
  tex.h = static_cast<std::uint32_t>(height);
  tex.bytes.assign(static_cast<std::size_t>(kWidth) * static_cast<std::size_t>(height), 0);
  for (const Tile& t : tiles) {
    Shape& s = At(f.shapes, t.shape);
    const std::vector<float> d = Distance(Moved(s.loops, -t.x, -t.y), t.w, t.h, S);
    const int gw = t.w * S, gh = t.h * S;
    for (int j = 0; j < gh; ++j)
      for (int i = 0; i < gw; ++i) At(tex.bytes, (t.py + j) * kWidth + t.px + i) = EncodeDistance(At(d, j * gw + i) + static_cast<float>(spec.weight));
    const Cell& c = At(cells, At(cellOf, t.shape));
    s.tx = static_cast<float>(t.px);
    s.ty = static_cast<float>(t.py);
    s.tw = static_cast<float>(gw);
    s.th = static_cast<float>(gh);
    s.ox = static_cast<float>(c.x0 + t.x) - s.t.u;
    s.oy = static_cast<float>(c.y0 + t.y) - s.t.v;
  }
  return true;
}

}  // namespace

bool BuildFont(int font, const std::vector<std::uint32_t>& cells, std::uint32_t w, std::uint32_t h, const std::vector<TableGlyph>& table, const Store& store, FontData& out,
               Texture& tex) {
  if (font < 0 || font >= kFontCount || table.empty()) return false;
  const std::vector<Cell> list = ReadCells(cells, w, h);
  if (list.empty()) return false;
  out = FontData{};
  out.font = font;
  std::vector<int> byId(256, -1);
  for (int i = 0; i < Count(list); ++i) At(byId, At(list, i).id) = i;
  // Which cell each letter is in: the one at the middle of its rectangle. The TM sign's rectangle lies in a neighbour's cell in two
  // atlases, and both it and the tilde are drawn as a box: they stay as they are.
  std::vector<int> cellOf(table.size(), -1), owner(list.size(), -1);
  const auto off = [&](int glyph, int cell) {
    const TableGlyph& t = At(table, glyph);
    const Cell& c = At(list, cell);
    return std::abs(static_cast<double>(t.u) + t.w * .5 - (c.x0 + c.mx));
  };
  for (int i = 0; i < Count(table); ++i) {
    const TableGlyph& t = At(table, i);
    Shape s;
    s.t = t;
    out.shapes.push_back(s);
    if (t.code == 32) out.space = t.advance;
    if (t.code <= 32 || t.code == '~' || (t.code >= 0x7F && t.code <= 0xA0)) continue;
    const std::size_t x = std::min<std::size_t>(static_cast<std::size_t>(t.u + t.w * .5f), w - 1), y = std::min<std::size_t>(static_cast<std::size_t>(t.v + t.h * .5f), h - 1);
    const int cell = At(byId, static_cast<int>((cells[y * w + x] >> 8) & 0xFF));
    if (cell < 0) continue;
    const int had = At(owner, cell);
    if (had >= 0 && off(had, cell) <= off(i, cell)) continue;
    if (had >= 0) At(cellOf, had) = -1;
    At(owner, cell) = i;
    At(cellOf, i) = cell;
  }
  if (out.space <= 0) return false;
  std::vector<double> base(static_cast<std::size_t>(list.back().line) + 1, 0.0);
  if (kFontSpecs[font].face) {
    if (!LayFace(out, list, cellOf, base)) return false;
  } else {
    static constexpr double kItalicBase[] = {33, 33, 34, 36, 33, 33, 33, 32, 32, 34, 36};  // rows from the top of each line
    if (base.size() != std::size(kItalicBase)) return false;
    std::copy(std::begin(kItalicBase), std::end(kItalicBase), base.begin());
    const std::uint32_t atlas = Checksum(cells.data(), cells.size() * 4);
    std::vector<std::uint8_t> kept;
    if (!(store.load && store.load(kept) && Unpack(kept, atlas, out))) {
      FitItalic(out, list, cellOf, base);
      if (store.save) store.save(Pack(out, atlas));
    }
    for (std::size_t i = 0; i < out.shapes.size(); ++i)
      if (cellOf[i] < 0) out.shapes[i].drawn = false;
  }
  for (const Shape& s : out.shapes) out.fitted += s.drawn ? 1 : 0;
  if (out.fitted * 10 < Count(list) * 9) return false;  // (another picture than expected: a mix of old and new letters would look worse)
  std::vector<double> baseline(out.shapes.size(), 0.0);
  std::vector<int> cellX0(out.shapes.size(), 0);
  for (std::size_t i = 0; i < out.shapes.size(); ++i)
    if (cellOf[i] >= 0) {
      const Cell& c = At(list, cellOf[i]);
      baseline[i] = At(base, c.line);
      cellX0[i] = c.x0;
    }
  MakeGaps(out, baseline, cellX0);
  if (!MakeTexture(out, list, cellOf, tex)) return false;
  for (Shape& s : out.shapes) Loops().swap(s.loops);
  IndexShapes(out);
  return true;
}

}  // namespace glyphs
