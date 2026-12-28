// See logo_geom.h. Steps for a loading logo or the title:
//   1. a "how much is this metal" field of the original (4x Lanczos) and of the model's picture; its contours are the letters;
//   2. straight runs of each contour, fitted to the strongest edge; one slant for the row, shared heights, the same letter's strokes
//      equally wide; what lies between two edges is a corner or a smooth curve;
//   3. the letters are painted again: exact coverage of the new outline, the metal's own shading inside, and the model's colours next
//      to each edge moved to where the edge is now.
// A menu logo is the same artwork at another size: its place is measured, then letters and banner come from the straightened big one.
#include "logo_geom.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>
#include <thread>
#include <unordered_map>
#include <utility>

namespace texup::logogeom {
namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();
constexpr double kDeg = 180.0 / kPi;

using Bytes = std::vector<std::uint8_t>;
using Floats = std::vector<float>;

float F(double v) { return static_cast<float>(v); }
int I(double v) { return static_cast<int>(v); }
template <class T> int Count(const T& v) { return static_cast<int>(v.size()); }
std::uint8_t ToByte(double v) { return static_cast<std::uint8_t>(std::clamp(std::nearbyint(v), 0.0, 255.0)); }
double Clamp01(double v) { return std::clamp(v, 0.0, 1.0); }
double SmoothStep(double a, double b, double v) {
  const double t = Clamp01((v - a) / (b - a));
  return t * t * (3 - 2 * t);
}
void Say(std::string* log, const std::string& what) {
  if (log) *log += what + "\n";
}

// ---- points, fields ----

struct Vec {
  double x = 0, y = 0;
  double Dot(Vec b) const { return x * b.x + y * b.y; }
  double Cross(Vec b) const { return x * b.y - y * b.x; }
  double Len() const { return std::sqrt(x * x + y * y); }
  Vec Unit() const {
    const double l = Len();
    return l > 0 ? Vec{x / l, y / l} : *this;
  }
  Vec Perp() const { return {-y, x}; }
};
Vec operator+(Vec a, Vec b) { return {a.x + b.x, a.y + b.y}; }
Vec operator-(Vec a, Vec b) { return {a.x - b.x, a.y - b.y}; }
Vec operator*(Vec a, double k) { return {a.x * k, a.y * k}; }
Vec Direction(double deg) { return {std::cos(deg * kPi / 180), std::sin(deg * kPi / 180)}; }
double AngleBetween(double a, double b) {  // of two undirected lines, in degrees
  const double d = std::fmod(std::abs(a - b), 180.0);
  return std::min(d, 180 - d);
}

struct Field {
  Floats v;
  int w = 0, h = 0;
  double At(double x, double y) const {  // bilinear; pixel centres at .5
    x = std::clamp(x - 0.5, 0.0, w - 1.001), y = std::clamp(y - 0.5, 0.0, h - 1.001);
    const int i = I(x), j = I(y);
    const double fx = x - i, fy = y - j;
    const int k = j * w + i;
    return (v[k] * (1 - fx) + v[k + 1] * fx) * (1 - fy) + (v[k + w] * (1 - fx) + v[k + w + 1] * fx) * fy;
  }
};

Bytes ToBytes(const std::vector<std::uint32_t>& px) {  // b, g, r, a
  Bytes o(px.size() * 4);
  if (!px.empty()) std::memcpy(o.data(), px.data(), o.size());
  return o;
}
int Opaque(const Bytes& a) {  // the alpha that means fully opaque
  int m = 1;
  for (std::size_t i = 3; i < a.size(); i += 4) m = std::max<int>(m, a[i]);
  return m;
}
Floats Channel(const Bytes& a, int c) {
  Floats o(a.size() / 4);
  for (std::size_t i = 0; i < o.size(); ++i) o[i] = a[4 * i + static_cast<std::size_t>(c)];
  return o;
}

float Lanczos3(float x) {
  x = std::abs(x);
  if (x < 1e-5f) return 1;
  if (x >= 3) return 0;
  const double p = kPi * x;
  return F(3 * std::sin(p) * std::sin(p / 3) / (p * p));
}
Floats Up4(const Floats& s, int w, int h) {
  const int W = 4 * w, H = 4 * h;
  Floats t(static_cast<std::size_t>(W) * h), o(static_cast<std::size_t>(W) * H);
  const auto weights = [](int at, int& base, float (&q)[6], float& n) {
    const float c = (static_cast<float>(at) + 0.5f) / 4 - 0.5f;
    base = I(std::floor(c));
    n = 0;
    for (int k = -2; k <= 3; ++k) q[k + 2] = Lanczos3(c - static_cast<float>(base + k)), n += q[k + 2];
  };
  float q[6];
  for (int X = 0; X < W; ++X) {
    int b = 0;
    float n = 0;
    weights(X, b, q, n);
    for (int y = 0; y < h; ++y) {
      float v = 0;
      for (int k = -2; k <= 3; ++k) v += q[k + 2] * s[y * w + std::clamp(b + k, 0, w - 1)];
      t[y * W + X] = v / n;
    }
  }
  for (int Y = 0; Y < H; ++Y) {
    int b = 0;
    float n = 0;
    weights(Y, b, q, n);
    for (int X = 0; X < W; ++X) {
      float v = 0;
      for (int k = -2; k <= 3; ++k) v += q[k + 2] * t[std::clamp(b + k, 0, h - 1) * W + X];
      o[Y * W + X] = v / n;
    }
  }
  return o;
}

// How metallic a pixel is: its darkest channel, less `warm` times its warmth (the glow behind the letters is warm, the metal never is).
Floats Face(const Bytes& a, float warm) {
  const float mx = static_cast<float>(Opaque(a));
  Floats m(a.size() / 4);
  for (std::size_t i = 0; i < m.size(); ++i) {
    const float b = a[4 * i], g = a[4 * i + 1], r = a[4 * i + 2], al = a[4 * i + 3];
    m[i] = std::max(0.0f, std::min(b, std::min(g, r)) - warm * std::max(0.0f, r - b - 4)) * al / mx;
  }
  return m;
}
Floats DarkestChannel(const Bytes& a) {
  const float mx = static_cast<float>(Opaque(a));
  Floats m(a.size() / 4);
  for (std::size_t i = 0; i < m.size(); ++i) {
    const float b = a[4 * i], g = a[4 * i + 1], r = a[4 * i + 2], al = a[4 * i + 3];
    m[i] = std::min(b, std::min(g, r)) * al / mx;
  }
  return m;
}
// The metal field of the original less its local level (`share` of the way from dark to bright within 5x5 texels), at 4x.
Field LevelledField(const Floats& m, int w, int h, const RowSpec& r) {
  Floats t(m.size());
  for (int y = 0; y < h; ++y)
    for (int x = 0; x < w; ++x) {
      float a = 999, b = 0;
      for (int j = -2; j <= 2; ++j)
        for (int i = -2; i <= 2; ++i) {
          const float v = m[std::clamp(y + j, 0, h - 1) * w + std::clamp(x + i, 0, w - 1)];
          a = std::min(a, v), b = std::max(b, v);
        }
      // (a whole number, half to even: the approved letters were measured this way, and a fraction moves the thinnest counters)
      t[y * w + x] = m[y * w + x] - std::clamp(std::nearbyint(a + (b - a) * r.levelShare), r.levelLo, r.levelHi);
    }
  return {Up4(t, w, h), 4 * w, 4 * h};
}
Floats BlurClamped(const Floats& s, int w, int h, double sigma) {  // the border repeats
  const int R = I(std::ceil(3 * sigma));
  Floats k(static_cast<std::size_t>(2 * R + 1)), t(s.size()), o(s.size());
  float n = 0;
  for (int i = -R; i <= R; ++i) k[i + R] = F(std::exp(-i * i / (2 * sigma * sigma))), n += k[i + R];
  for (int y = 0; y < h; ++y)
    for (int x = 0; x < w; ++x) {
      float v = 0;
      for (int i = -R; i <= R; ++i) v += k[i + R] * s[y * w + std::clamp(x + i, 0, w - 1)];
      t[y * w + x] = v / n;
    }
  for (int y = 0; y < h; ++y)
    for (int x = 0; x < w; ++x) {
      float v = 0;
      for (int i = -R; i <= R; ++i) v += k[i + R] * t[std::clamp(y + i, 0, h - 1) * w + x];
      o[y * w + x] = v / n;
    }
  return o;
}
Floats Less(Floats a, float c) {
  for (float& v : a) v -= c;
  return a;
}
// One direction, zero outside the picture.
Floats BlurLine(const Floats& s, int w, int h, double sigma, bool hor) {
  const int R = I(std::ceil(2.5 * sigma));
  Floats k(static_cast<std::size_t>(2 * R + 1)), o(s.size());
  float n = 0;
  for (int i = -R; i <= R; ++i) k[i + R] = F(std::exp(-i * i / (2 * sigma * sigma))), n += k[i + R];
  for (int y = 0; y < h; ++y)
    for (int x = 0; x < w; ++x) {
      float v = 0;
      for (int i = -R; i <= R; ++i) {
        const int xx = hor ? x + i : x, yy = hor ? y : y + i;
        if (xx < 0 || yy < 0 || xx >= w || yy >= h) continue;
        v += k[i + R] * s[yy * w + xx];
      }
      o[y * w + x] = v / n;
    }
  return o;
}
Floats Blur2(const Floats& s, int w, int h, double sx, double sy) { return BlurLine(BlurLine(s, w, h, sx, true), w, h, sy, false); }

// Colours as seen on black, and back to straight alpha (the letters are opaque).
Bytes OnBlack(const Bytes& a) {
  const int mx = Opaque(a);
  Bytes o = a;
  for (std::size_t i = 0; i < a.size(); i += 4)
    for (std::size_t c = 0; c < 3; ++c) o[i + c] = static_cast<std::uint8_t>(std::min(255, (a[i + c] * a[i + 3] + mx / 2) / mx));
  return o;
}
Bytes OffBlack(const Bytes& pre, const Bytes& was, const Floats& cover) {
  const int mx = Opaque(was);
  Bytes o = pre;
  for (std::size_t i = 0; i < o.size(); i += 4) {
    const int m = std::max<int>(pre[i], std::max<int>(pre[i + 1], pre[i + 2]));
    int al = std::max<int>(was[i + 3], I(std::nearbyint(static_cast<double>(cover[i / 4] * static_cast<float>(mx)))));
    al = std::clamp(std::max(al, (m * mx + 254) / 255), 0, mx);
    o[i + 3] = static_cast<std::uint8_t>(al);
    for (std::size_t c = 0; c < 3; ++c) o[i + c] = al == 0 ? was[i + c] : static_cast<std::uint8_t>(std::min(255, (pre[i + c] * mx + al / 2) / al));
  }
  return o;
}

// ---- contours and their straight runs ----

enum : int { kFree = 0, kLevel = 1, kSlanted = 2 };  // the direction of an edge: any, horizontal, the row's slant

struct Line {
  int i0 = 0, i1 = 0;  // the contour points it was fitted to (cyclic, i1 may pass the end)
  Vec c, u;            // a point on it, its direction along the contour
  int kind = kFree;
  bool own = false;    // keeps its own height (the tall "2")
  double maxDev = 0;
  double Length() const { return i1 - i0; }
  double Angle() const { return std::atan2(u.y, u.x) * kDeg; }
};
using LinePtr = std::shared_ptr<Line>;
using Lines = std::vector<LinePtr>;
LinePtr MakeLine(int i0, int i1, Vec c, Vec u, int kind) {
  auto l = std::make_shared<Line>();
  l->i0 = i0, l->i1 = i1, l->c = c, l->u = u, l->kind = kind;
  return l;
}

struct Shape {
  char ch = 0;
  int li = -1;       // which letter of the row (a counter has its letter's)
  bool low = false;  // one of the small stacked letters
  bool hole = false;
  double y0 = 0, y1 = 0, xs = 0, area = 0;
  const Field* edge = nullptr;  // where its edges are measured
  std::vector<Vec> p;           // the contour, about one point per pixel; the inside is on the right
  Lines lines;
  std::vector<Vec> st, en;             // the ends of each edge once placed (empty: one smooth closed curve)
  std::vector<std::vector<Vec>> mid;   // the curve from edge i to edge i + 1
  std::vector<Vec> outl;               // the final outline; outSeg: its edge, or negative on a curve
  std::vector<int> outSeg;
  int N() const { return Count(p); }
  Vec P(int i) const {
    const int n = N();
    return p[((i % n) + n) % n];
  }
  double MinX() const { return std::min_element(p.begin(), p.end(), [](Vec a, Vec b) { return a.x < b.x; })->x; }
  double MaxX() const { return std::max_element(p.begin(), p.end(), [](Vec a, Vec b) { return a.x < b.x; })->x; }
  double MinY() const { return std::min_element(p.begin(), p.end(), [](Vec a, Vec b) { return a.y < b.y; })->y; }
  double MaxY() const { return std::max_element(p.begin(), p.end(), [](Vec a, Vec b) { return a.y < b.y; })->y; }
  void Measure(double middle) {
    y0 = MinY(), y1 = MaxY();
    double sx = 0, sy = 0;
    for (const Vec q : p) sx += q.x, sy += q.y;
    xs = sx / N() + (sy / N() - middle) * 0.5;
  }
};
using ShapePtr = std::shared_ptr<Shape>;
using Shapes = std::vector<ShapePtr>;

void Drop(Lines& l, const LinePtr& which) {
  const auto it = std::find(l.begin(), l.end(), which);
  if (it != l.end()) l.erase(it);
}
const LinePtr& After(const Shape& s, int i) { return s.lines[(i + 1) % Count(s.lines)]; }
template <class Pred> void DropIf(Lines& l, Pred pred) { l.erase(std::remove_if(l.begin(), l.end(), pred), l.end()); }
void SortByStart(Shape& s) {
  const int n = s.N();
  std::stable_sort(s.lines.begin(), s.lines.end(), [n](const LinePtr& a, const LinePtr& b) { return a->i0 % n < b->i0 % n; });
}

// Contours of f at level t inside a box.
Shapes Trace(const Field& f, double t, int x0, int y0, int x1, int y1, double minLen) {
  struct Step { std::int64_t to; Vec at; };
  std::unordered_map<std::int64_t, int> index;
  std::vector<std::int64_t> keys;
  std::vector<Step> steps;
  const int W = f.w;
  const auto inBox = [&](int x, int y) { return x > x0 && y > y0 && x < x1 && y < y1; };
  const auto in = [&](int x, int y) { return inBox(x, y) && f.v[y * W + x] > t; };
  const auto val = [&](int x, int y) { return inBox(x, y) ? static_cast<double>(f.v[y * W + x]) : std::min(0.0, t - 50); };
  // edge d 0: (x,y)-(x+1,y); d 1: (x,y)-(x,y+1)
  const auto key = [&](int x, int y, int d) { return (static_cast<std::int64_t>(y) * W + x) * 2 + d; };
  const auto pos = [&](int x, int y, int d) {
    if (in(x, y) == (d == 0 ? in(x + 1, y) : in(x, y + 1))) return Vec{};
    const double a = val(x, y), b = d == 0 ? val(x + 1, y) : val(x, y + 1), k = (t - a) / (b - a);
    return d == 0 ? Vec{x + 0.5 + k, y + 0.5} : Vec{x + 0.5, y + 0.5 + k};
  };
  const auto add = [&](std::int64_t from, Vec at, std::int64_t to) {
    const auto found = index.find(from);
    if (found != index.end()) {
      steps[found->second] = {to, at};
      return;
    }
    index.emplace(from, Count(steps));
    keys.push_back(from);
    steps.push_back({to, at});
  };
  for (int y = y0; y < y1; ++y)
    for (int x = x0; x < x1; ++x) {
      const int c = (in(x, y) ? 1 : 0) | (in(x + 1, y) ? 2 : 0) | (in(x + 1, y + 1) ? 4 : 0) | (in(x, y + 1) ? 8 : 0);
      if (c == 0 || c == 15) continue;
      const std::int64_t T = key(x, y, 0), B = key(x, y + 1, 0), L = key(x, y, 1), R = key(x + 1, y, 1);
      const Vec vT = pos(x, y, 0), vB = pos(x, y + 1, 0), vL = pos(x, y, 1), vR = pos(x + 1, y, 1);
      const bool centre = (val(x, y) + val(x + 1, y) + val(x, y + 1) + val(x + 1, y + 1)) / 4 > t;
      switch (c) {
        case 1: add(L, vL, T); break;
        case 2: add(T, vT, R); break;
        case 3: add(L, vL, R); break;
        case 4: add(R, vR, B); break;
        case 5:
          if (centre) add(L, vL, B), add(R, vR, T);
          else add(L, vL, T), add(R, vR, B);
          break;
        case 6: add(T, vT, B); break;
        case 7: add(L, vL, B); break;
        case 8: add(B, vB, L); break;
        case 9: add(B, vB, T); break;
        case 10:
          if (centre) add(T, vT, L), add(B, vB, R);
          else add(T, vT, R), add(B, vB, L);
          break;
        case 11: add(B, vB, R); break;
        case 12: add(R, vR, L); break;
        case 13: add(R, vR, T); break;
        default: add(T, vT, L); break;
      }
    }
  Shapes res;
  std::vector<char> seen(steps.size());
  for (std::size_t first = 0; first < steps.size(); ++first) {
    if (seen[first]) continue;
    std::vector<Vec> raw;
    for (auto it = index.find(keys[first]); it != index.end() && !seen[it->second]; it = index.find(steps[it->second].to)) {
      seen[it->second] = 1;
      raw.push_back(steps[it->second].at);
    }
    const int m = Count(raw);
    double len = 0;
    for (int i = 0; i < m; ++i) len += (raw[(i + 1) % m] - raw[i]).Len();
    if (len < minLen) continue;
    auto s = std::make_shared<Shape>();
    const int n = I(std::nearbyint(len));
    const double step = len / n;
    double acc = 0;
    for (int i = 0, j = 0; i < n; ++i) {
      const double want = i * step;
      for (;;) {
        const Vec d = raw[(j + 1) % m] - raw[j % m];
        const double l = d.Len();
        if (acc + l >= want || j >= m - 1) {
          s->p.push_back(raw[j] + d * (l > 0 ? std::min(1.0, (want - acc) / l) : 0.0));
          break;
        }
        acc += l;
        ++j;
      }
    }
    double ar = 0;
    for (int i = 0; i < n; ++i) ar += s->p[i].Cross(s->p[(i + 1) % n]);
    s->area = ar / 2;
    s->hole = ar > 0;
    res.push_back(std::move(s));
  }
  return res;
}

// Least-squares line through the contour points i0..i1.
Line FitLine(const Shape& s, int i0, int i1) {
  double sx = 0, sy = 0, xx = 0, yy = 0, xy = 0;
  const int m = i1 - i0 + 1;
  for (int i = i0; i <= i1; ++i) {
    const Vec q = s.P(i);
    sx += q.x, sy += q.y;
  }
  sx /= m, sy /= m;
  for (int i = i0; i <= i1; ++i) {
    const Vec q = s.P(i);
    const double a = q.x - sx, b = q.y - sy;
    xx += a * a, yy += b * b, xy += a * b;
  }
  const double th = 0.5 * std::atan2(2 * xy, xx - yy);
  Line l;
  l.i0 = i0, l.i1 = i1, l.c = {sx, sy}, l.u = {std::cos(th), std::sin(th)};
  if (l.u.Dot(s.P(i1) - s.P(i0)) < 0) l.u = l.u * -1;
  for (int i = i0; i <= i1; ++i) l.maxDev = std::max(l.maxDev, std::abs(l.u.Cross(s.P(i) - l.c)));
  return l;
}

// Longest straight runs first. minMain: the shortest run in a main direction; minFree: in any other. keep: add to the lines there are.
void FindLines(Shape& s, double eps, int minMain, int minFree, double slant, double tolDeg, bool keep = false) {
  const int n = s.N();
  std::vector<char> used(static_cast<std::size_t>(n));
  if (!keep) s.lines.clear();
  for (const LinePtr& l : s.lines)
    for (int q = l->i0; q <= l->i1; ++q) used[q % n] = 1;
  for (;;) {
    Line best;
    double bestScore = 0;
    for (int i = 0; i < n; ++i) {
      if (used[i]) continue;
      Line last;
      bool any = false;
      int j = i;
      for (int e = i + 8; e < i + n; e += 2) {
        bool unused = true;
        for (int q = std::max(j, e - 2); q <= e && unused; ++q) unused = !used[q % n];
        if (!unused) break;
        const Line l = FitLine(s, i, e);
        if (l.maxDev > eps) break;
        last = l, any = true, j = e;
      }
      if (!any) continue;
      const double a = last.Angle();
      last.kind = AngleBetween(a, 0) < tolDeg ? kLevel : AngleBetween(a, slant) < tolDeg ? kSlanted : kFree;
      if (last.Length() < (last.kind == kFree ? minFree : minMain)) continue;
      const double score = last.Length() * (last.kind == kFree ? 0.7 : 1.0);
      if (score > bestScore) bestScore = score, best = last;
    }
    if (bestScore <= 0) break;
    s.lines.push_back(std::make_shared<Line>(best));
    for (int q = best.i0; q <= best.i1; ++q) used[q % n] = 1;
  }
  SortByStart(s);
}

// The dominant direction that is not horizontal, in degrees: a histogram of short chords.
double DominantSlant(const Shapes& ss) {
  std::vector<double> h(1800);
  for (const ShapePtr& s : ss)
    for (int i = 0; i < s->N(); ++i) {
      const Vec d = s->P(i + 16) - s->p[i];
      if (d.Len() < 15.2) continue;
      double a = std::atan2(d.y, d.x) * 180 / kPi;
      if (a < 0) a += 180;
      if (a >= 180) a -= 180;
      if (a < 20 || a > 160) continue;
      h[I(a * 10)] += 1;
    }
  double bv = 0;
  int bi = 20;
  for (int i = 20; i < 1780; ++i) {
    double v = 0;
    for (int k = -15; k <= 15; ++k) v += h[i + k] * (16 - std::abs(k));
    if (v > bv) bv = v, bi = i;
  }
  double sa = 0, sw = 0;
  for (int k = -20; k <= 20; ++k) sa += h[bi + k] * (bi + k + 0.5) / 10, sw += h[bi + k];
  return sw > 0 ? sa / sw : 90;
}

// ---- edges measured in a field ----

// The place of the edge (strongest fall from inside to outside) on the normal n at q; NaN when weak. `half`: how far to look;
// `along`: how far to average along the edge.
double EdgeAt(const Field& f, Vec q, Vec n, double half, int along) {
  const int m = I(half * 4);
  std::array<double, 64> pr{}, g{};  // (half is at most 6)
  const Vec u = n.Perp();
  for (int i = 0; i < 2 * m + 5; ++i) {
    const double s = (i - m - 2) * 0.25;
    double v = 0;
    for (int a = -along; a <= along; ++a) {
      const Vec z = q + n * s + u * a;
      v += f.At(z.x, z.y);
    }
    pr[i] = v / (2 * along + 1);
  }
  int bi = -1;
  double bv = 0;
  for (int i = 0; i <= 2 * m; ++i) {
    g[i] = pr[i] - pr[i + 4];
    const double w = g[i] * (1 - 0.6 * std::abs(i - m) / static_cast<double>(m));
    if (w > bv) bv = w, bi = i;
  }
  if (bi < 0 || g[bi] < 4) return kNaN;
  double a0 = 0, a1 = 0;
  for (int k = -8; k <= 8; ++k) {
    const int i = bi + k;
    if (i < 0 || i > 2 * m) continue;
    const double w = std::max(0.0, g[i] - 0.35 * g[bi]);
    a0 += w, a1 += w * (i - m) * 0.25;
  }
  return a1 / a0;
}

// Moves a line onto the edge measured between t0 and t1 along it (and turns it, when freeAngle), outliers weighted down.
void Refine(const Field& f, Line& l, double t0, double t1, bool freeAngle, double half) {
  const double trim = std::min(5.0, (t1 - t0) * 0.22), middle = (t0 + t1) / 2;
  l.c = l.c + l.u * middle;
  t0 -= middle, t1 -= middle;
  std::vector<std::pair<double, double>> s;
  for (double t = t0 + trim; t <= t1 - trim; t += 1) {
    const double e = EdgeAt(f, l.c + l.u * t, l.u.Perp(), half, 2);
    if (!std::isnan(e)) s.emplace_back(t, e);
  }
  double off = 0, slope = 0;
  if (!s.empty()) {
    std::vector<double> es;
    for (const auto& z : s) es.push_back(z.second);
    std::sort(es.begin(), es.end());
    off = es[es.size() / 2];
    for (int it = 0; it < 12; ++it) {
      double w0 = 0, wt = 0, we = 0, wtt = 0, wte = 0;
      for (const auto& z : s) {
        const double e = z.second - off - slope * z.first, w = 1 / (1 + e * e / (0.6 * 0.6));
        w0 += w, wt += w * z.first, we += w * z.second, wtt += w * z.first * z.first, wte += w * z.first * z.second;
      }
      const double d = w0 * wtt - wt * wt;
      if (freeAngle && s.size() > 14 && d > 1e-6) slope = (w0 * wte - wt * we) / d, off = (we - slope * wt) / w0;
      else slope = 0, off = we / w0;
    }
  }
  l.c = l.c + l.u.Perp() * off;
  if (freeAngle) l.u = (l.u + l.u.Perp() * slope).Unit();
}
std::pair<double, double> Extent(const Shape& s, const Line& l) { return {(s.P(l.i0) - l.c).Dot(l.u), (s.P(l.i1) - l.c).Dot(l.u)}; }
void RefineOwn(const Shape& s, Line& l, bool freeAngle, double half) {
  const auto e = Extent(s, l);
  Refine(*s.edge, l, e.first, e.second, freeAngle, half);
}

// ---- letters ----

// Letters made of straight edges only ('&': an L and an E that touch), and how many edges each has.
bool IsStraight(char ch) { return ch != 0 && std::strchr("EFHILNTKMVWXYZ&", ch) != nullptr; }
int EdgeCount(char ch) {
  switch (ch) {
    case 'E': case 'H': return 12;
    case 'F': case 'N': return 10;
    case 'I': return 4;
    case 'L': return 6;
    case 'T': return 8;
    case '&': return 16;
    default: return 0;
  }
}
double SignOf(double v) { return v > 0 ? 1.0 : v < 0 ? -1.0 : 0.0; }
int FirstAfter(const Line& a, const Line& b, int n) {  // b's first point, counted on from a's last
  int j = b.i0;
  while (j < a.i1) j += n;
  return j;
}
double AtY(const Line& l, double y) { return l.c.x + l.u.x * (y - l.c.y) / l.u.y; }
Vec Meet(const Line& a, const Line& b) { return a.c + a.u * ((b.c - a.c).Cross(b.u) / a.u.Cross(b.u)); }

// A short run that only bends the start or end of a long one in the same direction is a rounded corner.
void DropStubs(Shape& s) {
  for (int i = 0; i < Count(s.lines); ++i) {
    const LinePtr l = s.lines[i];
    const int m = Count(s.lines);
    for (const LinePtr& o : {s.lines[(i + 1) % m], s.lines[(i + m - 1) % m]})
      if (o != l && l->Length() < 18 && l->Length() < 0.4 * o->Length() && l->u.Dot(o->u) > 0.8) {
        s.lines.erase(s.lines.begin() + i);
        i = -1;
        break;
      }
  }
}

// Neighbouring runs of one straight edge become one.
void MergeRuns(Shape& s, double slantTol) {
  const int n = s.N();
  for (bool again = true; again && s.lines.size() > 2;) {
    again = false;
    for (int i = 0; i < Count(s.lines); ++i) {
      const LinePtr a = s.lines[i], b = After(s, i);
      if (a == b || a->kind != b->kind || a->u.Dot(b->u) < 0.95) continue;
      const int j0 = FirstAfter(*a, *b, n), j1 = j0 + (b->i1 - b->i0);
      const double la = a->Length(), lb = b->Length();
      if (j0 - a->i1 > 40) continue;
      const Vec u = (a->u * la + b->u * lb).Unit(), c = (a->c * la + b->c * lb) * (1 / (la + lb));
      double dev = 0;
      for (int k = a->i0; k <= j1; ++k) dev = std::max(dev, std::abs(u.Cross(s.P(k) - c)));
      const double off = std::abs(u.Cross(a->c - c)) + std::abs(u.Cross(b->c - c));
      if (dev > (a->kind == kSlanted ? slantTol : 5.5) || off > 4.5) continue;
      s.lines[i] = MakeLine(a->i0, j1, c, u, a->kind);
      Drop(s.lines, b);
      again = true;
      break;
    }
  }
}
// The same once the edges have their final directions.
void MergeSnapped(Shape& s, double tol) {
  const int n = s.N();
  for (bool again = true; again && s.lines.size() > 2;) {
    again = false;
    for (int i = 0; i < Count(s.lines); ++i) {
      const LinePtr a = s.lines[i], b = After(s, i);
      if (a == b || a->kind != b->kind || a->u.Dot(b->u) < 0.999) continue;
      const double off = std::abs(a->u.Cross(b->c - a->c));
      if (off > (a->kind == kLevel ? 0.3 : 5.0)) continue;
      const int j0 = FirstAfter(*a, *b, n);
      double dev = 0;
      for (int k = a->i1; k <= j0; ++k) dev = std::max(dev, std::abs(a->u.Cross(s.P(k) - a->c)));
      if (dev > (a->kind == kLevel ? 9.0 : tol)) continue;
      const double la = a->Length(), lb = b->Length();
      a->c = a->kind == kSlanted && off > 1.5 ? (la >= lb ? a->c : b->c) : (a->c * la + b->c * lb) * (1 / (la + lb));
      a->i1 = j0 + (b->i1 - b->i0);
      Drop(s.lines, b);
      again = true;
      break;
    }
  }
}

bool Inside(const std::vector<Vec>& p, Vec q) {
  bool c = false;
  for (int i = 0, j = Count(p) - 1; i < Count(p); j = i++)
    if ((p[i].y > q.y) != (p[j].y > q.y) && q.x < (p[j].x - p[i].x) * (q.y - p[i].y) / (p[j].y - p[i].y) + p[i].x) c = !c;
  return c;
}

struct Row {
  const RowSpec* spec = nullptr;
  bool small = false;
  double x0 = 0, y0 = 0, x1 = 0, y1 = 0;
  Shapes shapes;
  double slant = 0, a0 = 0, a1 = 0;  // the slant drifts a little along the row: a0 + a1 * (place -0.5..0.5)
  double SlantAt(double x) const { return a0 + a1 * ((x - x0) / (x1 - x0) - 0.5); }
};

// The letters of a row in reading order (the stacked small ones from top to bottom), then the counters with their letter.
bool FindLetters(const Field& f, const Row& R, const Field* alt, Shapes& res, std::string* log) {
  const RowSpec& r = *R.spec;
  const double middle = (R.y0 + R.y1) / 2;
  const Shapes all = Trace(f, 0, r.x0, r.y0, r.x1, r.y1, R.small ? 18 : 40);
  double H = 0;
  for (const ShapePtr& s : all) {
    s->Measure(middle);
    if (!s->hole) H = std::max(H, s->y1 - s->y0);
  }
  Shapes tall, low;
  for (const ShapePtr& s : all) {
    const double h = s->y1 - s->y0, area = std::abs(s->area);
    if (s->hole || area <= 300) continue;
    if (R.small ? h > 0.35 * H : h > 0.7 * H) tall.push_back(s);
    else if (!R.small && h > 0.2 * H && area > 900) low.push_back(s);
  }
  const auto byX = [](const ShapePtr& a, const ShapePtr& b) { return a->xs < b->xs; };
  std::stable_sort(tall.begin(), tall.end(), byX);
  std::stable_sort(low.begin(), low.end(), [](const ShapePtr& a, const ShapePtr& b) { return a->y0 < b->y0; });
  const std::size_t bar = r.text.find('|');
  const std::string words = r.text.substr(0, bar), stacked = bar == std::string::npos ? std::string() : r.text.substr(bar + 1);
  // letters that touch: the widest contour is traced again at a higher level until it falls apart
  for (int up = 8; up <= 96 && tall.size() < words.size(); up += 8) {
    const Field& ff = up <= 64 || !alt ? f : *alt;
    const double level = up <= 64 ? up : 0;
    Shapes wide = tall;
    std::stable_sort(wide.begin(), wide.end(), [](const ShapePtr& a, const ShapePtr& b) { return a->MaxX() - a->MinX() > b->MaxX() - b->MinX(); });
    if (wide.size() > 4) wide.resize(4);
    for (const ShapePtr& wd : wide) {
      Shapes parts;
      for (const ShapePtr& s : Trace(ff, level, I(wd->MinX()) - 3, r.y0, I(wd->MaxX()) + 3, r.y1, 40))
        if (!s->hole && std::abs(s->area) > 200 && s->MaxY() - s->MinY() > 0.7 * H) parts.push_back(s);
      if (parts.size() < 2) continue;
      for (const ShapePtr& s : parts) s->Measure(middle);
      tall.erase(std::find(tall.begin(), tall.end(), wd));
      tall.insert(tall.end(), parts.begin(), parts.end());
      std::stable_sort(tall.begin(), tall.end(), byX);
      break;
    }
  }
  if (tall.size() != words.size() || (!stacked.empty() && low.size() != stacked.size())) {
    Say(log, "row \"" + r.text + "\": " + std::to_string(tall.size()) + " letters and " + std::to_string(low.size()) + " small ones found");
    return false;
  }
  res.clear();
  for (int i = 0; i < Count(tall); ++i) tall[i]->ch = words[i], tall[i]->li = i, res.push_back(tall[i]);
  for (int i = 0; i < Count(stacked); ++i) low[i]->ch = stacked[i], low[i]->li = 100 + i, low[i]->low = true, res.push_back(low[i]);
  // counters: the largest of each letter (in the upper half, but for O and D)
  Shapes holes;
  std::vector<int> order;
  for (const ShapePtr& hl : all) {
    if (!hl->hole || std::abs(hl->area) <= (R.small ? 16 : 90)) continue;
    const auto o = std::find_if(res.begin(), res.end(), [&](const ShapePtr& s) { return Inside(s->p, hl->p[0]); });
    if (o == res.end()) continue;
    const char ch = (*o)->ch;
    if (IsStraight(ch) || ch == 'U' || ch == 'S' || ch == '2') continue;
    hl->ch = ch, hl->li = (*o)->li, hl->low = (*o)->low;
    if (std::find(order.begin(), order.end(), hl->li) == order.end()) order.push_back(hl->li);
    holes.push_back(hl);
  }
  for (const int li : order) {
    const ShapePtr o = *std::find_if(res.begin(), res.end(), [&](const ShapePtr& s) { return s->li == li && !s->hole; });
    ShapePtr best;
    for (const ShapePtr& q : holes)
      if (q->li == li && (o->ch == 'O' || o->ch == 'D' || (q->y0 + q->y1) / 2 < (o->y0 + o->y1) / 2) && (!best || std::abs(q->area) > std::abs(best->area))) best = q;
    if (best) res.push_back(best);
  }
  return true;
}

// The counter of a P has two parallel sides: when the enlargement bent one of them, it is set parallel to the other.
void OppositeSide(Shape& s) {
  Lines sl;
  for (const LinePtr& z : s.lines)
    if (z->kind == kSlanted) sl.push_back(z);
  if (sl.size() != 1) return;
  const LinePtr l = sl[0];
  const int n = s.N();
  const double h = s.y1 - s.y0;
  for (const LinePtr& z : s.lines)
    if (z->kind == kFree && z->Length() > 0.5 * h && AngleBetween(z->Angle(), l->Angle()) < 15) {
      z->u = l->u * (l->u.Dot(z->u) < 0 ? -1 : 1);
      z->kind = kSlanted;
      return;
    }
  std::vector<char> used(static_cast<std::size_t>(n));
  for (const LinePtr& z : s.lines)
    for (int q = z->i0; q <= z->i1; ++q) used[q % n] = 1;
  const auto ok = [&](int i) {
    const Vec p = s.P(i);
    return !used[((i % n) + n) % n] && p.y > s.y0 + 0.22 * h && p.y < s.y0 + 0.78 * h && std::abs(l->u.Cross(p - l->c)) > 3;
  };
  int bi = -1, bl = 0;
  for (int i = 0; i < n; ++i) {
    if (!ok(i) || ok(i - 1)) continue;
    int j = i;
    while (j < i + n && ok(j + 1)) ++j;
    if (j - i > bl) bl = j - i, bi = i;
  }
  if (bl < 12) return;
  Vec sum;
  for (int q = bi; q <= bi + bl; ++q) sum = sum + s.P(q);
  const Vec u = l->u.Dot(s.P(bi + bl) - s.P(bi)) < 0 ? l->u * -1 : l->u;
  s.lines.push_back(MakeLine(bi, bi + bl, sum * (1.0 / (bl + 1)), u, kSlanted));
  SortByStart(s);
}

// A straight run in no main direction stays only with an opposite parallel partner in the same letter (N's diagonal); short ones near
// the slant join it.
void DropFree(Shape& s, double slant, bool small) {
  if (s.ch == 'A') return;
  const double minLen = small ? 12 : 40;
  for (const LinePtr& l : s.lines)
    if (l->kind == kFree && AngleBetween(l->Angle(), slant) < 9 && l->Length() < 60 && !(small && s.ch == 'N')) {
      l->kind = kSlanted;
      const Vec u = Direction(slant);
      l->u = u.Dot(l->u) < 0 ? u * -1 : u;
    }
  const auto freeLines = [&s] {
    Lines r;
    for (const LinePtr& z : s.lines)
      if (z->kind == kFree) r.push_back(z);
    return r;
  };
  Lines fr = freeLines();
  for (const LinePtr& l : fr)
    if (std::none_of(fr.begin(), fr.end(), [&](const LinePtr& z) {
          return z != l && z->u.Dot(l->u) < (small ? -0.97 : -0.99) && z->Length() > minLen && l->Length() > minLen;
        }))
      Drop(s.lines, l);
  fr = freeLines();
  if (fr.size() == 2) {
    const Vec u = (fr[0]->u * fr[0]->Length() - fr[1]->u * fr[1]->Length()).Unit();
    fr[0]->u = u, fr[1]->u = u * -1;
  }
}

// The cap line and the base line are straight wherever the contour runs along them.
void InsertLevel(Shape& s, double cap, double base, int minLen) {
  const int n = s.N();
  for (const int sg : {1, -1}) {
    const double y = sg > 0 ? base : cap;
    if (std::isnan(y)) continue;
    for (int i = 0; i < Count(s.lines); ++i) {
      const LinePtr a = s.lines[i], b = After(s, i);
      const int j0 = FirstAfter(*a, *b, n);
      int from = -1, ba = -1, bb = -1;
      for (int k = a->i1 + 1; k <= j0; ++k) {
        const Vec tg = (s.P(k + 4) - s.P(k - 4)).Unit();
        const bool on = k < j0 && std::abs(s.P(k).y - y) < 7 && tg.x * sg > 0.96;
        if (on && from < 0) from = k;
        if (!on && from >= 0) {
          if (k - from > bb - ba) ba = from, bb = k - 1;
          from = -1;
        }
      }
      if (ba >= 0 && bb - ba >= minLen) {
        s.lines.insert(s.lines.begin() + i + 1, MakeLine(ba, bb, {(s.P(ba).x + s.P(bb).x) / 2, y}, {static_cast<double>(sg), 0}, kLevel));
        ++i;
      }
    }
  }
}

double MedianOffset(const std::vector<Vec>& q, Vec normal) {
  std::vector<double> off;
  for (const Vec z : q) off.push_back(z.Dot(normal));
  std::sort(off.begin(), off.end());
  return off[off.size() / 2];
}

// The end of an arm (two opposite horizontals joined by a convex end) is a straight slanted cut. inner: also the end of a notch.
void InsertTips(Shape& s, double slant, double half, bool inner) {
  const int n = s.N();
  for (int i = 0; i < Count(s.lines); ++i) {
    const LinePtr a = s.lines[i], b = After(s, i);
    if (a->kind != kLevel || b->kind != kLevel || a->u.Dot(b->u) > -0.9) continue;
    const int j0 = FirstAfter(*a, *b, n);
    const Vec d = s.P(j0) - s.P(a->i1);
    if ((a->u.Cross(d) >= 0 && !inner) || std::abs(a->c.y - b->c.y) > 34) continue;
    Vec u = Direction(slant);
    if (u.y * d.y < 0) u = u * -1;
    const double y0 = std::min(a->c.y, b->c.y), y1 = std::max(a->c.y, b->c.y), h = y1 - y0;
    std::vector<Vec> q;
    int m0 = -1, m1 = -1;
    for (int k = a->i1; k <= j0; ++k) {
      const Vec z = s.P(k);
      if (z.y > y0 + h * 0.2 && z.y < y1 - h * 0.2) {
        q.push_back(z);
        if (m0 < 0) m0 = k;
        m1 = k;
      }
    }
    if (q.size() < 3) continue;
    const Vec nn = u.Perp();
    Vec c = q[q.size() / 2];
    c = c + nn * (MedianOffset(q, nn) - c.Dot(nn));
    const LinePtr l = MakeLine(m0, m1, c, u, kSlanted);
    const auto e = Extent(s, *l);
    if (e.second - e.first < 4) continue;
    Refine(*s.edge, *l, e.first - 1, e.second + 1, false, half);
    s.lines.insert(s.lines.begin() + i + 1, l);
    ++i;
  }
}

// A letter made of straight edges only: what is left between two parallel edges is a missing edge.
void ClosePolygon(Shape& s, double slant, double half) {
  const int n = s.N();
  for (int i = 0; i < Count(s.lines) && s.lines.size() < 20; ++i) {
    const LinePtr a = s.lines[i], b = After(s, i);
    if (a == b || std::abs(a->u.Cross(b->u)) > 0.2) continue;
    const int j0 = FirstAfter(*a, *b, n);
    if (a->u.Dot(b->u) > 0) {
      if (std::abs(a->u.Cross(b->c - a->c)) < 6) {
        if (b->Length() > a->Length()) a->c = b->c;
        a->i1 = j0 + (b->i1 - b->i0);
        Drop(s.lines, b);
      } else {
        Drop(s.lines, a->Length() < b->Length() ? a : b);
      }
      i = -1;
      continue;
    }
    Vec u = a->kind == kLevel ? Direction(slant) : Vec{1, 0};
    const int lo = a->i1, hi = std::max(j0, lo + 1);
    const double da = std::abs(a->u.Cross(b->c - a->c));
    std::vector<Vec> q;
    for (int k = lo; k <= hi; ++k) {
      const Vec z = s.P(k);
      const double t = std::abs(a->u.Cross(z - a->c));
      if (t > da * 0.2 && t < da * 0.8) q.push_back(z);
    }
    if (q.size() < 2) q.assign(1, s.P((lo + hi) / 2));
    if (u.Dot(s.P(hi) - s.P(lo)) < 0) u = u * -1;
    if (a->u.Cross(b->c - a->c) * a->u.Cross(u) < 0) u = u * -1;
    const Vec nn = u.Perp();
    Vec c = q[q.size() / 2];
    c = c + nn * (MedianOffset(q, nn) - c.Dot(nn));
    const LinePtr l = MakeLine((lo + hi) / 2, (lo + hi) / 2, c, u, a->kind == kLevel ? kSlanted : kLevel);
    if (da > 9) Refine(*s.edge, *l, -da / 4, da / 4, false, half * 0.75);
    s.lines.insert(s.lines.begin() + i + 1, l);
    ++i;
  }
}

// Two edges short of the letter's count: an arm was lost in the blur; its outer corner is where the contour is farthest from the edges.
void AddLostArm(Shape& s, double slant) {
  const int n = s.N();
  int bi = -1, bk = 0;
  double bd = 1.5;
  for (int i = 0; i < Count(s.lines); ++i) {
    const LinePtr a = s.lines[i], b = After(s, i);
    if (std::abs(a->u.Cross(b->u)) < 0.2) continue;
    const int j0 = FirstAfter(*a, *b, n);
    if (j0 - a->i1 > n / 2) continue;
    for (int k = a->i1; k <= j0; ++k) {
      const Vec z = s.P(k);
      const double d = std::min(std::abs(a->u.Cross(z - a->c)), std::abs(b->u.Cross(z - b->c)));
      if (d > bd) bd = d, bi = i, bk = k;
    }
  }
  if (bi < 0) return;
  const LinePtr a = s.lines[bi], b = After(s, bi);
  const Vec p = s.P(bk);
  // the new pair runs like b, then a; the horizontal under an arm runs against its top
  Vec us = Direction(slant), uh{1, 0};
  if (us.Dot(a->kind == kSlanted ? a->u : b->u) < 0) us = us * -1;
  if (uh.Dot(a->kind == kLevel ? a->u : b->u) < 0) uh = uh * -1;
  if (a->kind == kLevel) uh = uh * -1;
  if (b->kind == kLevel) uh = b->u * -1;
  const LinePtr h = MakeLine(bk, bk, p + uh.Perp() * 0.8, uh, kLevel), t = MakeLine(bk, bk, p + us.Perp() * 0.8, us, kSlanted);
  const Lines pair = a->kind == kLevel ? Lines{t, h} : Lines{h, t};
  s.lines.insert(s.lines.begin() + bi + 1, pair.begin(), pair.end());
}

// The copies of a letter in a row get the same stroke widths (the median). Every such letter starts with its leftmost long stroke.
void ShareWidths(const Shapes& ss, bool small) {
  std::string done;
  for (const ShapePtr& first : ss) {
    const char ch = first->ch;
    if (first->hole || first->low || !IsStraight(ch) || done.find(ch) != std::string::npos) continue;
    done += ch;
    Shapes g;
    for (const ShapePtr& s : ss)
      if (!s->hole && !s->low && s->ch == ch && Count(s->lines) == EdgeCount(ch)) g.push_back(s);
    if (g.empty()) continue;
    for (const ShapePtr& s : g) {
      int k = 0;
      double best = 1e9;
      for (int i = 0; i < Count(s->lines); ++i) {
        const Line& l = *s->lines[i];
        if (l.kind == kSlanted && l.u.y > 0 && l.Length() > 0.6 * (s->y1 - s->y0) && AtY(l, s->y1) < best) best = AtY(l, s->y1), k = i;
      }
      std::rotate(s->lines.begin(), s->lines.begin() + k, s->lines.end());
    }
    if (g.size() < 2) continue;
    for (int i = 1; i < Count(g[0]->lines); ++i) {
      if (g[0]->lines[i]->kind != kSlanted) continue;
      const double y = g[0]->lines[i]->c.y;
      std::vector<double> d;
      for (const ShapePtr& s : g) d.push_back(AtY(*s->lines[i], y) - AtY(*s->lines[0], y));
      std::vector<double> o = d;
      std::sort(o.begin(), o.end());
      const double md = (o[(o.size() - 1) / 2] + o[o.size() / 2]) / 2;
      for (std::size_t j = 0; j < g.size(); ++j)
        if (std::abs(d[j] - md) < (small ? 3 : 5)) g[j]->lines[i]->c.x += md - d[j];
    }
  }
}

// ---- outlines ----

constexpr double kCornerRound = 3.2, kCornerBase = 2.0;  // how far the blur rounds a sharp corner

// A smooth curve between fixed ends (`fix` points each): minimises |q - p|^2 + lambda * |3rd difference|^2.
std::vector<Vec> Smooth(const std::vector<Vec>& p, int fix, double lambda) {
  const int n = Count(p);
  std::vector<std::array<double, 7>> A(p.size());
  std::vector<Vec> b(p.size()), q(p.size());
  const double k[4] = {-1, 3, -3, 1};
  for (int i = 0; i < n; ++i) {
    const double w = i < fix || i >= n - fix ? 1e6 : 1;
    A[i][3] += w;
    b[i] = p[i] * w;
  }
  for (int i = 0; i + 3 < n; ++i)
    for (int r = 0; r < 4; ++r)
      for (int c = 0; c < 4; ++c) A[i + r][3 + c - r] += lambda * k[r] * k[c];
  for (int i = 0; i < n; ++i)
    for (int r = 1; r <= 3 && i + r < n; ++r) {
      const double m = A[i + r][3 - r] / A[i][3];
      for (int c = 0; c <= 3; ++c) A[i + r][3 - r + c] -= m * A[i][3 + c];
      b[i + r] = b[i + r] - b[i] * m;
    }
  for (int i = n - 1; i >= 0; --i) {
    Vec s = b[i];
    for (int c = 1; c <= 3 && i + c < n; ++c) s = s - q[i + c] * A[i][3 + c];
    q[i] = {s.x / A[i][3], s.y / A[i][3]};
  }
  return q;
}

void Assemble(Shape& s) {
  s.outl.clear(), s.outSeg.clear();
  for (int i = 0; i < Count(s.lines); ++i) {
    const double len = (s.en[i] - s.st[i]).Dot(s.lines[i]->u);
    const int k = std::max(1, I(std::ceil(std::abs(len))));
    for (int t = 0; t < k; ++t) s.outl.push_back(s.st[i] + (s.en[i] - s.st[i]) * (t / static_cast<double>(k))), s.outSeg.push_back(i);
    for (const Vec z : s.mid[i]) s.outl.push_back(z), s.outSeg.push_back(-1 - i);
  }
}

// Where the curve beside edge l runs into it, when that corner was sharp before the blur. False: the curve leaves the edge smoothly.
bool CurveCorner(const Shape& s, const Line& l, int at, int dir, Vec& x) {
  const auto P = [&](int k) { return s.P(at + dir * k); };
  const Vec v = (P(13) - P(6)).Unit();
  if (std::abs(l.u.Cross(v)) < 0.75) return false;
  const double t = (l.c - P(6)).Cross(l.u) / v.Cross(l.u);
  x = P(6) + v * t;
  double md = 1e9;
  for (int k = -6; k <= 8; ++k) md = std::min(md, (P(k) - x).Len());
  const double th = std::acos(std::clamp((l.u * (dir > 0 ? -1 : 1)).Dot(v), -1.0, 1.0));
  const double limit = kCornerBase + kCornerRound * (1 / std::sin(std::max(0.3, th) / 2) - 1);
  return md <= limit && std::abs(t) < 16;
}

// Is the crossing x of two edges the letter's own corner, or was there a curve?
bool IsCorner(const Shape& s, const Line& a, const Line& b, Vec x, int j0, double cross) {
  double md = 1e9, dev = 0;
  for (int k = a.i1 - 4; k <= j0 + 4; ++k) md = std::min(md, (s.P(k) - x).Len());
  for (int k = a.i1; k <= j0; ++k) dev = std::max(dev, std::min(std::abs(a.u.Cross(s.P(k) - a.c)), std::abs(b.u.Cross(s.P(k) - b.c))));
  const double th = kPi - std::acos(std::clamp(a.u.Dot(b.u), -1.0, 1.0));
  const double limit = (s.ch == '2' ? 1.7 : kCornerBase) + (th < 0.7 ? 1.35 : 1.0) * kCornerRound * (1 / std::sin(th / 2) - 1);
  return (md <= limit && (x - a.c).Dot(a.u) > 0 && (x - b.c).Dot(b.u) < 0 && dev < limit + 2) || IsStraight(s.ch) || (s.ch == 'A' && cross > 0.3);
}

void PlaceOutline(Shape& s, double lambda) {
  const int n = s.N(), m = Count(s.lines);
  s.outl.clear(), s.outSeg.clear();
  s.st.clear(), s.en.clear(), s.mid.clear();
  if (m < 2) {  // one smooth closed curve
    std::vector<Vec> q;
    for (int i = -30; i < n + 30; ++i) q.push_back(s.P(i));
    q = Smooth(q, 0, lambda);
    for (int i = 30; i < n + 30; ++i) s.outl.push_back(q[i]), s.outSeg.push_back(-1);
    return;
  }
  s.st.resize(static_cast<std::size_t>(m)), s.en.resize(static_cast<std::size_t>(m)), s.mid.resize(static_cast<std::size_t>(m));
  const double reach = s.hole ? 3 : 1.5;
  for (int i = 0; i < m; ++i) {
    const Line &a = *s.lines[i], &b = *After(s, i);
    Vec &end = s.en[i], &start = s.st[(i + 1) % m];
    int j0 = FirstAfter(a, b, n);
    if (i == m - 1 && j0 - a.i1 > n) j0 -= n;
    const double cross = std::abs(a.u.Cross(b.u));
    Vec x;
    bool corner = false;
    if (cross > 0.15) x = Meet(a, b), corner = IsCorner(s, a, b, x, j0, cross);
    if (corner && kPi - std::acos(std::clamp(a.u.Dot(b.u), -1.0, 1.0)) < 0.6) {  // a very sharp wedge the artist cut off: so is this one
      const double sg = SignOf((x - (a.c + b.c) * 0.5).y);
      double yb = 1e9;
      for (int k = a.i1 - 4; k <= j0 + 4; ++k) yb = std::min(yb, (x.y - s.P(k).y) * sg);
      if (yb > 11) {
        const double yc = x.y - sg * (yb - 10);
        end = a.c + a.u * ((yc - a.c.y) / a.u.y);
        start = b.c + b.u * ((yc - b.c.y) / b.u.y);
        continue;
      }
    }
    if (corner) {
      end = x, start = x;
      continue;
    }
    end = a.c + a.u * ((s.P(a.i1) - a.c).Dot(a.u) - 2);
    start = b.c + b.u * ((s.P(b.i0) - b.c).Dot(b.u) + 2);
    std::vector<Vec> q;
    for (int k = 8; k >= 1; --k) q.push_back(end - a.u * k);
    q.push_back(end);
    for (int k = a.i1 + 1; k < j0; ++k) {
      Vec z = s.P(k);
      const Vec nn = (s.P(k + 3) - s.P(k - 3)).Unit().Perp();
      const double e = EdgeAt(*s.edge, z, nn, s.hole ? 4 : 3, 1);
      if (!std::isnan(e)) z = z + nn * std::clamp(e, -reach, reach);
      q.push_back(z);
    }
    q.push_back(start);
    Vec xa, xb;
    const bool hasB = CurveCorner(s, b, j0, -1, xb), hasA = CurveCorner(s, a, a.i1, 1, xa);
    constexpr int kCut = 6;
    const bool longEnough = q.size() > 40;
    if (hasB && longEnough) {
      const Vec v = (xb - s.P(j0 - kCut)).Unit();
      q.resize(q.size() - kCut);
      start = xb;
      const Vec q0 = q.back();
      const int kk = std::max(1, I(std::nearbyint((xb - q0).Len())));
      for (int k = 1; k <= kk; ++k) q.push_back(q0 + (xb - q0) * (k / static_cast<double>(kk)));
      for (int k = 1; k <= 8; ++k) q.push_back(xb + v * k);
    } else {
      for (int k = 1; k <= 8; ++k) q.push_back(start + b.u * k);
    }
    if (hasA && longEnough) {
      const Vec v = (s.P(a.i1 + kCut) - xa).Unit();
      q.erase(q.begin(), q.begin() + 9 + kCut);
      end = xa;
      const Vec q0 = q[0];
      const int kk = std::max(1, I(std::nearbyint((q0 - xa).Len())));
      std::vector<Vec> pre;
      for (int k = 8; k >= 1; --k) pre.push_back(xa - v * k);
      for (int k = 0; k < kk; ++k) pre.push_back(xa + (q0 - xa) * (k / static_cast<double>(kk)));
      q.insert(q.begin(), pre.begin(), pre.end());
    }
    q = Smooth(q, 8, lambda);
    s.mid[i].assign(q.begin() + 8, q.end() - 8);
  }
  Assemble(s);
}

// A counter only a few pixels wide on the disc: the blur keeps its amount of darkness, not its shape. Same darkness, sides parallel to
// the letter's own edges: a triangle in an A, a parallelogram otherwise.
bool TinyCounter(Shape& s, const Shape& o, double slant, const Field& f, std::string* log) {
  const int x0 = I(s.MinX()), x1 = I(s.MaxX()), y0 = I(s.y0), y1 = I(s.y1);
  double D = 0, mx = 0, my = 0;
  for (int y = y0 - 4; y <= y1 + 4; ++y) {
    std::vector<double> v;
    for (int x = x0 - 14; x <= x1 + 14; ++x)
      if (Inside(o.p, {x + 0.5, y + 0.5})) v.push_back(f.At(x + 0.5, y + 0.5));
    if (v.size() < 8) continue;
    std::sort(v.begin(), v.end());
    const double lv = v[I(static_cast<double>(Count(v)) * 0.85)];
    for (int x = x0 - 4; x <= x1 + 4; ++x) {
      const double d = std::min(1.0, 1 - f.At(x + 0.5, y + 0.5) / lv);
      if (!(d >= 0.15)) continue;
      D += d, mx += d * (x + 0.5), my += d * (y + 0.5);
    }
  }
  if (D <= 0) return true;  // (nothing dark: the contour's own shape stays)
  const double a0 = std::abs(s.area), a = std::clamp(D, a0, 2 * a0);
  const Vec c{mx / D, my / D};
  Vec u = Direction(slant);
  if (u.y < 0) u = u * -1;
  std::vector<Vec> P;
  std::vector<int> kinds;
  if (s.ch == 'A') {
    Lines fr;
    for (const LinePtr& z : o.lines)
      if (z->kind != kLevel) fr.push_back(z);
    std::stable_sort(fr.begin(), fr.end(), [](const LinePtr& p, const LinePtr& q) { return p->Length() > q->Length(); });
    const auto l = std::find_if(fr.begin(), fr.end(), [&](const LinePtr& z) { return z->c.x < c.x; });
    const auto r = std::find_if(fr.begin(), fr.end(), [&](const LinePtr& z) { return z->c.x > c.x; });
    Vec ul = l != fr.end() ? (*l)->u : u, ur = r != fr.end() ? (*r)->u : Vec{0, 1};
    if (ul.y < 0) ul = ul * -1;
    if (ur.y < 0) ur = ur * -1;
    const double h = std::sqrt(2 * a / (ur.x / ur.y - ul.x / ul.y));
    if (!(h > 4 && h < 22)) {
      Say(log, "the counter of an A does not fit its sides");
      return false;
    }
    const Vec bl{ul.x / ul.y * h, h}, br{ur.x / ur.y * h, h}, g = (bl + br) * (1 / 3.0);
    P = {c - g, c - g + br, c - g + bl};
    kinds = {kFree, kLevel, kFree};
  } else {
    double h = std::max(s.y1 - s.y0, std::sqrt(a / 1.8));
    h = std::min(h, std::sqrt(a / 1.1));
    const Vec d = u * (h / u.y), e{a / h, 0}, q = c - (d + e) * 0.5;
    P = {q, q + e, q + e + d, q + d};
    kinds = {kLevel, kSlanted, kLevel, kSlanted};
  }
  const int m = Count(P);
  double ar = 0;
  for (int i = 0; i < m; ++i) ar += P[i].Cross(P[(i + 1) % m]);
  if ((ar > 0) != (s.area > 0)) {
    std::reverse(P.begin(), P.end());
    std::reverse(kinds.begin(), kinds.end());
    std::rotate(kinds.begin(), kinds.begin() + 1, kinds.end());
  }
  s.lines.clear(), s.st = P, s.en.clear();
  s.mid.assign(P.size(), {});
  for (int i = 0; i < m; ++i) {
    const Vec p = P[i], z = P[(i + 1) % m];
    s.lines.push_back(MakeLine(0, 0, (p + z) * 0.5, (z - p).Unit(), kinds[i]));
    s.en.push_back(z);
  }
  Assemble(s);
  return true;
}

double Roughness(const std::vector<Vec>& q) {
  double e = 0, last = 0;
  for (int i = 3; i + 3 < Count(q); ++i) {
    const double t = (q[i] - q[i - 3]).Unit().Cross((q[i + 3] - q[i]).Unit());
    e += t > 0 ? t * 4 : 0;
    if (i > 3) e += std::abs(t - last);
    last = t;
  }
  return e;
}
// The same letter twice in a row has the same curves: the rougher copy takes the smoother one's, fitted to its own two edges.
void ShareCurves(const Shapes& ss) {
  for (const ShapePtr& s : ss)
    for (const ShapePtr& t : ss) {
      if (s == t || s->ch != t->ch || s->hole != t->hole || s->low != t->low || s->st.empty() || t->st.empty() || s->lines.size() != t->lines.size()) continue;
      const int m = Count(s->lines);
      for (int i = 0; i < m; ++i)
        for (int j = 0; j < m; ++j) {
          if (s->mid[i].size() < 6 || t->mid[j].size() < 6) continue;
          const Line &a = *s->lines[i], &b = *After(*s, i), &c = *t->lines[j], &d = *After(*t, j);
          if (a.kind != c.kind || b.kind != d.kind || a.u.Dot(c.u) < 0.95 || b.u.Dot(d.u) < 0.95 || std::abs(a.u.Cross(b.u)) < 0.3) continue;
          if (Roughness(s->mid[i]) > 0.6 * Roughness(t->mid[j])) continue;
          const Vec x = Meet(a, b), y = Meet(c, d);
          const double det = a.u.Cross(b.u);
          const auto map = [&](Vec p) {
            const Vec q = p - x;
            return y + c.u * (q.Cross(b.u) / det) + d.u * (a.u.Cross(q) / det);
          };
          std::vector<Vec> moved;
          for (const Vec p : s->mid[i]) moved.push_back(map(p));
          t->mid[j] = std::move(moved);
          t->en[j] = map(s->en[i]);
          t->st[(j + 1) % m] = map(s->st[(i + 1) % m]);
          Assemble(*t);
        }
    }
}

// Horizontal edges at (nearly) the same height get the same height. cap/base: the row's main lines.
void ShareHeights(const Shapes& ss, bool small, double& cap, double& base) {
  using Cluster = std::shared_ptr<Lines>;
  const auto heightOf = [](const Cluster& k) {
    double sy = 0, sl = 0;
    for (const LinePtr& m : *k)
      if (std::abs(m->c.y - (*k)[0]->c.y) <= 1.6) sy += m->c.y * m->Length(), sl += m->Length();
    return sy / sl;
  };
  for (const bool tall : {true, false})
    for (const int sg : {1, -1}) {
      Lines g;
      for (const ShapePtr& s : ss)
        if (s->low != tall && !(s->ch == 'S' && !small))
          for (const LinePtr& l : s->lines)
            if (l->kind == kLevel && !l->own && SignOf(l->u.x) == sg) g.push_back(l);
      std::vector<Cluster> cl;
      while (!g.empty()) {
        double bw = -1, by = 0;
        for (const LinePtr& l : g) {
          double q = 0;
          for (const LinePtr& m : g)
            if (std::abs(m->c.y - l->c.y) <= 1.6) q += m->Length();
          if (q > bw) bw = q, by = l->c.y;
        }
        const double tol = bw > 200 ? 4.5 : 2.6;
        const auto k = std::make_shared<Lines>();
        Lines rest;
        for (const LinePtr& m : g) (std::abs(m->c.y - by) <= tol ? *k : rest).push_back(m);
        std::stable_sort(k->begin(), k->end(), [by](const LinePtr& a, const LinePtr& b) { return std::abs(a->c.y - by) < std::abs(b->c.y - by); });
        cl.push_back(k);
        g = std::move(rest);
      }
      const auto join = [&cl](const Cluster& to, const Cluster& from) {
        to->insert(to->end(), from->begin(), from->end());
        cl.erase(std::find(cl.begin(), cl.end(), from));
      };
      if (tall)
        for (const Cluster& k : std::vector<Cluster>(cl))
          if (k != cl[0] && std::abs(heightOf(k) - heightOf(cl[0])) < (small ? 4.5 : 7)) join(cl[0], k);
      std::vector<Cluster> few;
      for (const Cluster& k : cl)
        if (k->size() <= 2) few.push_back(k);
      for (const Cluster& k : few) {
        const auto to = std::find_if(cl.begin(), cl.end(), [&](const Cluster& z) { return z->size() >= 3 && std::abs(heightOf(z) - heightOf(k)) < 5; });
        if (to != cl.end()) join(Cluster(*to), k);
      }
      for (const Cluster& k : cl) {
        const double y = heightOf(k);
        for (const LinePtr& m : *k) m->c.y = y;
        if (tall && k == cl[0]) (sg > 0 ? base : cap) = y;
      }
    }
}

struct Fields {
  Field orig;             // the original's metal, levelled for this row
  Field origEdge;         // the same without a level: edges are measured in it
  Field aiTall, aiLow;    // the model's metal, for the curved and the stacked letters
  const Field* aiEdge = nullptr;
};

// Finds the letters of a row and lays out their outlines.
bool BuildRow(Row& R, const Fields& f, std::string* log) {
  const bool small = R.small;
  const double half = small ? 3 : 4;
  Shapes fromOrig, fromTall, fromLow;
  if (!FindLetters(f.orig, R, small ? &f.aiLow : nullptr, fromOrig, log)) return false;
  if (small) {
    R.shapes = fromOrig;
  } else {
    if (!FindLetters(f.aiTall, R, nullptr, fromTall, log) || !FindLetters(f.aiLow, R, nullptr, fromLow, log)) return false;
    R.shapes.clear();
    for (const ShapePtr& s : fromOrig)
      if (IsStraight(s->ch) && !s->low) R.shapes.push_back(s);
    for (const ShapePtr& s : fromTall)
      if (!IsStraight(s->ch) && !s->low) R.shapes.push_back(s);
    for (const ShapePtr& s : fromLow)
      if (s->low) R.shapes.push_back(s);
  }
  const Shapes& ss = R.shapes;
  R.slant = DominantSlant(fromOrig);

  const int minMain = small ? 9 : 11;
  for (const ShapePtr& sp : ss) {
    Shape& s = *sp;
    const bool st = IsStraight(s.ch);
    s.edge = small || (st && !s.low) ? &f.origEdge : f.aiEdge;
    FindLines(s, small ? 1.5 : 1.7, s.low ? 10 : minMain, small ? (s.ch == 'N' || s.ch == 'A' ? 13 : 24) : 45, R.slant, small ? 5 : 4.5);
    if (st) FindLines(s, 3.0, minMain, 1000, R.slant, 9, true);
    if (s.hole && !s.low) FindLines(s, 3.0, I(std::max(12.0, (s.y1 - s.y0) * 0.36)), 1000, R.slant, 8, true);
    if (s.hole && !s.low && !small && s.ch == 'P') OppositeSide(s);
    for (const LinePtr& l : s.lines)
      if (l->kind == kFree && st && !(small && s.ch == 'N') && l->Length() < 60 && AngleBetween(l->Angle(), R.slant) < 9) l->kind = kSlanted;
    MergeRuns(s, s.ch == 'R' ? 1.5 : 5.5);
    if (st) DropStubs(s);
    for (const LinePtr& l : s.lines) {
      if (l->kind == kLevel) l->u = {SignOf(l->u.x), 0};
      RefineOwn(s, *l, l->kind != kLevel, half);
    }
  }

  // one slant for the row, with a small drift along it
  struct Seen { double x, angle, len; };
  std::vector<Seen> pts;
  for (const ShapePtr& s : ss)
    for (const LinePtr& l : s->lines)
      if (l->kind == kSlanted) {
        double a = l->Angle();
        if (a < 0) a += 180;
        if (AngleBetween(a, R.slant) < 5) pts.push_back({l->c.x, a, l->Length()});
      }
  R.a0 = R.slant, R.a1 = 0;
  for (int it = 0; it < 20 && pts.size() > 3; ++it) {
    double s0 = 0, s1 = 0, s2 = 0, t0 = 0, t1 = 0;
    for (const Seen& p : pts) {
      const double x = (p.x - R.x0) / (R.x1 - R.x0) - 0.5, e = p.angle - R.a0 - R.a1 * x, q = p.len * p.len / (1 + e * e / 0.25);
      s0 += q, s1 += q * x, s2 += q * x * x, t0 += q * p.angle, t1 += q * x * p.angle;
    }
    const double d = s0 * s2 - s1 * s1;
    if (!(d > 0)) break;
    R.a1 = (s0 * t1 - s1 * t0) / d;
    R.a0 = (t0 - R.a1 * s1) / s0;
  }
  for (const ShapePtr& s : ss)
    for (const LinePtr& l : s->lines)
      if (l->kind == kSlanted) {
        const Vec u = Direction(R.SlantAt(l->c.x));
        l->u = u.Dot(l->u) < 0 ? u * -1 : u;
        RefineOwn(*s, *l, false, half);
      }
  for (const ShapePtr& s : ss) DropFree(*s, R.SlantAt(s->p[0].x), small);

  // shared heights; a letter taller than its row (the "2") keeps the undersides it has
  std::vector<double> hs;
  for (const ShapePtr& s : ss)
    if (!s->low && !s->hole) hs.push_back(s->y1 - s->y0);
  std::sort(hs.begin(), hs.end());
  const double usual = hs.empty() ? 0 : hs[hs.size() / 2];
  const auto oversize = [&](const Shape& s) { return small && !s.hole && s.y1 - s.y0 > 1.2 * usual; };
  for (const ShapePtr& s : ss)
    if (oversize(*s))
      for (const LinePtr& l : s->lines)
        if (l->kind == kLevel && l->u.x > 0) l->own = true;
  double cap = kNaN, base = kNaN;
  ShareHeights(ss, small, cap, base);

  for (const ShapePtr& s : ss)
    if (s->hole && !small && !s->low) DropIf(s->lines, [](const LinePtr& l) { return l->kind == kLevel && l->Length() < 34; });
  for (const ShapePtr& sp : ss) {
    Shape& s = *sp;
    const double sl = R.SlantAt(s.p[0].x);
    if (s.ch == 'S' && !small) {  // a big S is all curves, but for the cuts next to its two horizontals
      DropIf(s.lines, [&](const LinePtr& l) { return l->kind == kLevel && (l->c.y < cap + 4 || l->c.y > base - 4); });
      const int m = Count(s.lines), n = s.N();
      Lines keep;
      for (int i = 0; i < m; ++i) {
        const LinePtr l = s.lines[i], p = s.lines[(i + m - 1) % m], q = After(s, i);
        if (l->kind != kSlanted || (p->kind == kLevel && FirstAfter(*p, *l, n) - p->i1 < 14) || (q->kind == kLevel && FirstAfter(*l, *q, n) - l->i1 < 14)) keep.push_back(l);
      }
      s.lines = keep;
    } else if (!s.low && !s.hole) {
      InsertLevel(s, cap, oversize(s) ? kNaN : base, small ? 12 : 16);
    }
    InsertTips(s, sl, half, small && ((s.ch == 'S' && base - cap < 44) || s.ch == '2'));
    const bool st = IsStraight(s.ch);
    MergeSnapped(s, st ? 9 : s.ch == 'R' ? 1.5 : 5.5);
    if (st) {
      ClosePolygon(s, sl, half);
      if (Count(s.lines) == EdgeCount(s.ch) - 2) AddLostArm(s, sl);
      if (Count(s.lines) != EdgeCount(s.ch)) {
        Say(log, std::string("letter ") + s.ch + ": " + std::to_string(s.lines.size()) + " edges, expected " + std::to_string(EdgeCount(s.ch)));
        return false;
      }
    }
  }
  ShareWidths(ss, small);
  for (const ShapePtr& s : ss) PlaceOutline(*s, small ? 400 : s->low ? 800 : 4000);
  if (small)
    for (const ShapePtr& s : ss)
      if (s->hole && (s->ch == 'P' || s->ch == 'R' || s->ch == 'A') && std::abs(s->area) < 150 && s->lines.size() < 4) {
        const ShapePtr o = *std::find_if(ss.begin(), ss.end(), [&](const ShapePtr& q) { return q->li == s->li && !q->hole; });
        if (!TinyCounter(*s, *o, R.SlantAt(s->p[0].x), f.origEdge, log)) return false;
      }
  ShareCurves(ss);
  return true;
}

// ---- painting ----

struct OutlinePoint {
  Vec p, n;           // the point, the outward normal
  int seg = 0;        // points of one edge or one curve share a number
  bool line = false;
  double del = 0;     // where the model put this edge, along n
  double in = 0, out = 0;  // extra reach where the model left a wide fade
};

template <class Fn> void InParallel(int count, const Fn& fn) {  // rows on up to 4 threads; each writes its own pixels only
  const int threads = std::clamp(static_cast<int>(std::thread::hardware_concurrency()), 1, 4);
  std::atomic<int> next{0};
  const auto run = [&] {
    for (int i = next++; i < count; i = next++) fn(i);
  };
  std::vector<std::thread> pool;
  for (int t = 1; t < threads; ++t) pool.emplace_back(run);
  run();
  for (std::thread& t : pool) t.join();
}

// The outline points of a row, with the model's own edge measured at each.
std::vector<OutlinePoint> OutlineOf(const Row& R, const Field& aiEdge) {
  std::vector<OutlinePoint> e;
  int sid = 0;
  for (const ShapePtr& s : R.shapes) {
    const int n = Count(s->outl);
    int last = std::numeric_limits<int>::min();
    for (int i = 0; i < n; ++i) {
      const int g = s->outSeg[i];
      const Vec q = s->outl[i], ta = (q - s->outl[(i - 3 + n) % n]).Unit(), tb = (s->outl[(i + 3) % n] - q).Unit();
      if (i == 0 || (g != last && std::abs(ta.Cross(tb)) > 0.4)) ++sid;
      last = g;
      const Vec u = g >= 0 ? s->lines[g]->u : (s->outl[(i + 2) % n] - s->outl[(i - 2 + n) % n]).Unit();
      OutlinePoint o;
      o.p = q, o.n = u.Perp(), o.seg = sid, o.line = g >= 0;
      e.push_back(o);
    }
    ++sid;
  }
  const int N = Count(e), reach = R.small ? 10 : 22;
  std::vector<double> raw(e.size());
  for (int i = 0; i < N; ++i) raw[i] = EdgeAt(aiEdge, e[i].p, e[i].n, R.small ? 4 : 6, 1);
  const auto medianOf = [&](int from, int to, int seg, double none) {
    std::vector<double> v;
    for (int k = from; k <= to; ++k)
      if (e[k].seg == seg && !std::isnan(raw[k])) v.push_back(raw[k]);
    if (v.empty()) return none;
    std::sort(v.begin(), v.end());
    return v[v.size() / 2];
  };
  for (int a = 0; a < N;) {
    int b = a;
    while (b < N && e[b].seg == e[a].seg) ++b;
    const double whole = medianOf(a, b - 1, e[a].seg, 0.0), most = 2;
    for (int i = a; i < b; ++i) {
      const double lim = e[i].line ? 1.2 : most;
      e[i].del = std::clamp(medianOf(std::max(0, i - reach), std::min(N - 1, i + reach), e[i].seg, whole), whole - lim, whole + lim);
    }
    a = b;
  }
  return e;
}
// Averages a value of the outline points along their own edge.
void SmoothAlong(std::vector<OutlinePoint>& e, double OutlinePoint::*what, int reach, int times) {
  const int N = Count(e);
  std::vector<double> d(e.size());
  for (int it = 0; it < times; ++it) {
    for (int i = 0; i < N; ++i) {
      double v = 0, q = 0;
      for (int k = std::max(0, i - reach); k <= std::min(N - 1, i + reach); ++k)
        if (e[k].seg == e[i].seg) v += e[k].*what, q += 1;
      d[i] = v / q;
    }
    for (int i = 0; i < N; ++i) e[i].*what = d[i];
  }
}

// Undersides of bars that the model left as a wide fade: the metal is taken from further in and the ground from further out. The cut end
// of an arm: metal right up to the cut. (The slanted sides carry the artist's own bevel and stay.)
void SharpenFades(std::vector<OutlinePoint>& e, const std::array<Field, 3>& A) {
  constexpr double kSoft = 0.497;  // the steepest part of a fade, as a share of its height per pixel
  struct Bar { int a, b; double st, in, out; };
  struct Part { int a, b; double st, in, out; };
  std::vector<Bar> bars;
  const int N = Count(e);
  double bottom = -1e9;
  for (const OutlinePoint& q : e) bottom = std::max(bottom, q.p.y);
  for (int a = 0, end = 0; a < N; a = end) {
    for (end = a; end < N && e[end].seg == e[a].seg;) ++end;
    const int len = end - a;
    if (len < 14) continue;
    std::vector<Part> parts;
    for (int b0 = 0; b0 < len;) {
      int b1 = std::min(len, b0 + 14);
      if (len - b1 < 8) b1 = len;
      const OutlinePoint& mid = e[a + (b0 + b1) / 2];
      std::array<double, 41> pr{};  // brightness across the edge, -10..10 pixels
      for (int k = 0; k < 41; ++k) {
        std::vector<double> v;
        for (int j = b0; j < b1; j += 2) {
          const OutlinePoint& q = e[a + j];
          const Vec z = q.p + q.n * (q.del + (k - 20) * 0.5);
          v.push_back((A[0].At(z.x, z.y) + A[1].At(z.x, z.y) + A[2].At(z.x, z.y)) / 3);
        }
        std::sort(v.begin(), v.end());
        pr[k] = v[v.size() / 2];
      }
      double metal = 0;
      for (int k = 2; k <= 10; ++k) metal += pr[k] / 9;
      int kw = 22;
      for (int k = 22; k <= 36; ++k)
        if (pr[k] < pr[kw] - 1) kw = k;
      const double ground = pr[kw], range = metal - ground;
      Part part{b0, b1, 9, 0, 0};
      const bool above = mid.p.y < bottom - 6;
      if (range > 40 && mid.n.y > 0.85 && above) {
        part.st = 0;
        for (int k = 8; k <= 34; ++k) part.st = std::max(part.st, (pr[k - 2] - pr[k + 2]) / range);
        int ki = 20, ko = 20;
        while (ki > 6 && pr[ki] < metal - 0.12 * range) --ki;
        while (ko < 36 && pr[ko] > ground + 0.22 * range) ++ko;
        part.in = std::min(6.0, (20 - ki) * 0.5), part.out = std::min(7.0, (ko - 20) * 0.5);
      }
      parts.push_back(part);
      if (range > 40 && len < 46 && mid.line && mid.n.x > 0.7 && above) {
        const double brightest = *std::max_element(pr.begin(), pr.begin() + 9);
        int ki = 4;
        while (ki < 20 && pr[ki + 1] > brightest - 0.15 * range) ++ki;
        const double in = (20 - ki) * 0.5;
        if (in > 2)
          for (int k = b0; k < b1; ++k) e[a + k].in = std::min(8.0, in);
      }
      b0 = b1;
    }
    if (e[a + len / 2].line && std::all_of(e.begin() + a, e.begin() + end, [](const OutlinePoint& q) { return q.line; })) {
      std::vector<double> st;
      for (const Part& z : parts) st.push_back(z.st);
      std::sort(st.begin(), st.end());
      if (st[st.size() / 2] < 9) {
        Bar bar{a, end, st[st.size() / 2], -1e9, -1e9};
        for (const Part& z : parts)
          if (z.st < 9) bar.in = std::max(bar.in, z.in), bar.out = std::max(bar.out, z.out);
        bars.push_back(bar);
      }
    } else {
      for (const Part& z : parts)
        if (z.st < kSoft + 0.1)
          for (int k = z.a; k < z.b; ++k) e[a + k].in = z.in, e[a + k].out = z.out;
    }
  }
  for (const Bar& q : bars) {  // the same bar of the same letter is treated alike in every copy
    const bool soft = q.st < kSoft || std::any_of(bars.begin(), bars.end(), [&](const Bar& z) {
                        return z.st < kSoft && std::abs(e[z.a].p.y - e[q.a].p.y) < 1.5 && std::abs((z.b - z.a) - (q.b - q.a)) < 14;
                      });
    if (soft)
      for (int k = q.a; k < q.b; ++k) e[k].in = q.in, e[k].out = std::max(q.out, 4.0);
  }
}

// Paints the letters of a row into `o` (colours on black, as `ai`); `cover` gets the letters' coverage. O: the original at 4x (Lanczos).
void PaintRow(const Row& R, const Bytes& ai, int W, int H, const std::array<Field, 3>& A, const std::array<Field, 3>& O, const Field& aiEdge, Bytes& o, Floats& cover) {
  constexpr int B = 12;      // how far from an edge pixels change
  constexpr int S = 2 * B;   // profile steps of half a pixel
  const bool small = R.small;
  std::vector<OutlinePoint> E = OutlineOf(R, aiEdge);
  if (E.empty()) return;
  SmoothAlong(E, &OutlinePoint::del, 4, 2);
  if (!small) SharpenFades(E, A);
  SmoothAlong(E, &OutlinePoint::in, 5, 3);
  SmoothAlong(E, &OutlinePoint::out, 5, 3);
  const int N = Count(E);
  int x0 = W, y0 = H, x1 = 0, y1 = 0;
  for (const OutlinePoint& q : E) x0 = std::min(x0, I(q.p.x)), x1 = std::max(x1, I(q.p.x)), y0 = std::min(y0, I(q.p.y)), y1 = std::max(y1, I(q.p.y));
  x0 = std::max(0, x0 - B - 1), y0 = std::max(0, y0 - B - 1), x1 = std::min(W - 1, x1 + B + 1), y1 = std::min(H - 1, y1 + B + 1);
  const int w = x1 - x0 + 1, h = y1 - y0 + 1, size = w * h;
  const std::size_t area = static_cast<std::size_t>(size);
  const auto whole = [&](int i) { return (y0 + i / w) * W + x0 + i % w; };  // box index -> picture index

  // coverage: 8 sample rows per pixel, exact along a row
  Floats cov(area);
  std::vector<double> xs;
  for (int y = 0; y < h; ++y)
    for (int k = 0; k < 8; ++k) {
      const double sy = y0 + y + (k + 0.5) / 8;
      xs.clear();
      for (const ShapePtr& s : R.shapes)
        for (int i = 0, n = Count(s->outl); i < n; ++i) {
          const Vec a = s->outl[i], b = s->outl[(i + 1) % n];
          if ((a.y <= sy) != (b.y <= sy)) xs.push_back(a.x + (sy - a.y) * (b.x - a.x) / (b.y - a.y));
        }
      std::sort(xs.begin(), xs.end());
      for (std::size_t i = 0; i + 1 < xs.size(); i += 2) {
        const double l = xs[i] - x0, r = xs[i + 1] - x0;
        for (int x = std::max(0, I(l)); x < w && x < r; ++x) cov[y * w + x] += F(std::max(0.0, std::min(r, x + 1.0) - std::max(l, static_cast<double>(x)))) / 8;
      }
    }

  // the nearest outline point and the distance to its edge
  std::vector<int> near_(area, -1);
  Floats dist(area, 1e9f);
  for (int i = 0; i < N; ++i) {
    const int cx = I(E[i].p.x) - x0, cy = I(E[i].p.y) - y0;
    for (int y = std::max(0, cy - B); y <= std::min(h - 1, cy + B); ++y)
      for (int x = std::max(0, cx - B); x <= std::min(w - 1, cx + B); ++x) {
        const double dx = x0 + x + 0.5 - E[i].p.x, dy = y0 + y + 0.5 - E[i].p.y;
        const float d = F(dx * dx + dy * dy);
        if (d < dist[y * w + x]) dist[y * w + x] = d, near_[y * w + x] = i;
      }
  }
  for (int i = 0; i < size; ++i)
    if (near_[i] >= 0) {
      const OutlinePoint& q = E[near_[i]];
      const Vec d{x0 + i % w + 0.5 - q.p.x, y0 + i / w + 0.5 - q.p.y};
      const double al = std::abs(d.Dot(q.n)), tg = std::abs(d.Cross(q.n));
      dist[i] = F(tg < 0.8 ? al : std::sqrt(al * al + tg * tg));
    }
  std::vector<int> toEnd(E.size());  // points left to the end of the edge
  for (int i = 0, j = 0; i < N; i = j) {
    for (j = i; j < N && E[j].seg == E[i].seg;) ++j;
    for (int k = i; k < j; ++k) toEnd[k] = std::min(k - i, j - 1 - k);
  }

  // how far the picture moves at a pixel, from all edges near it (two edges at a corner fix both directions)
  struct Move { double xx = 0, xy = 0, yy = 0, bx = 0, by = 0; };
  std::vector<Move> move(area);
  constexpr int kMoveReach = 11;
  for (int i = 0; i < N; ++i) {
    const int cx = I(E[i].p.x) - x0, cy = I(E[i].p.y) - y0;
    const Vec q = E[i].n;
    const double de = E[i].del + E[i].out;
    for (int y = std::max(0, cy - kMoveReach); y <= std::min(h - 1, cy + kMoveReach); ++y)
      for (int x = std::max(0, cx - kMoveReach); x <= std::min(w - 1, cx + kMoveReach); ++x) {
        const double dx = x0 + x + 0.5 - E[i].p.x, dy = y0 + y + 0.5 - E[i].p.y, g = std::exp(-(dx * dx + dy * dy) / 18);
        Move& m = move[y * w + x];
        m.xx += g * q.x * q.x, m.xy += g * q.x * q.y, m.yy += g * q.y * q.y, m.bx += g * q.x * de, m.by += g * q.y * de;
      }
  }
  const auto moved = [&](int i) {
    const Move& m = move[i];
    const double a = m.xx + 0.25, b = m.xy, d = m.yy + 0.25, det = a * d - b * b;
    return Vec{(m.bx * d - m.by * b) / det, (a * m.by - b * m.bx) / det};
  };

  // the metal's own shading: blurred along the row, inside the letters only
  std::array<Floats, 3> shade;
  {
    const double rim = small ? 3.4 : 4.2;
    Floats m(area), got(area);
    for (int i = 0; i < size; ++i) m[i] = cov[i] > 0.99f && (near_[i] < 0 || dist[i] > rim) && (small || aiEdge.v[whole(i)] > 105) ? 1.0f : 0.0f;
    std::array<Floats, 3> t;
    for (int c = 0; c < 3; ++c) shade[c].resize(area), t[c].resize(area);
    for (int i = 0; i < size; ++i) {
      if (m[i] <= 0) continue;
      const int z = whole(i);
      double wa = 1;
      if (small) {  // the model's colour where it agrees with the original, else the original's
        double df = 0;
        for (int c = 0; c < 3; ++c) df = std::max<double>(df, std::abs(A[c].v[z] - O[c].v[z]));
        wa = 1 - SmoothStep(22, 48, df);
      }
      for (int c = 0; c < 3; ++c) t[c][i] = small ? F(A[c].v[z] * wa + O[c].v[z] * (1 - wa)) : A[c].v[z];
    }
    const double sg[3][2] = {{small ? 6.0 : 7.0, 1.2}, {12.0, 2.0}, {24.0, 3.5}};
    for (int pass = 0; pass < 3; ++pass) {
      const Floats bw = Blur2(m, w, h, sg[pass][0], sg[pass][1]);
      std::array<Floats, 3> bc;
      for (int c = 0; c < 3; ++c) bc[c] = Blur2(t[c], w, h, sg[pass][0], sg[pass][1]);
      for (int i = 0; i < size; ++i)
        if (got[i] < 1 && bw[i] > 1e-4) {
          const float k = F(std::min<double>(1 - got[i], pass == 2 ? 1.0 : SmoothStep(0.03, 0.3, bw[i])));
          for (int c = 0; c < 3; ++c) shade[c][i] += k * bc[c][i] / bw[i];
          got[i] += k;
        }
    }
    for (int i = 0; i < size; ++i)
      if (got[i] > 0)
        for (int c = 0; c < 3; ++c) shade[c][i] /= got[i];
  }

  // profiles: the model's colours at each distance from an edge, averaged along it without the extremes
  const std::size_t profile = E.size() * static_cast<std::size_t>(S + 1);
  Floats pin(profile * 3), pout(profile * 3), c0(profile * 3), c1(profile * 3);
  std::vector<char> valid(profile * 2);
  const double nearest = small ? 1.0 : 1.3;
  for (int i = 0; i < N; ++i)
    for (int k = 0; k <= S; ++k) {
      const double s = k * 0.5, f = 1 - SmoothStep(4, B, s);
      const int at = i * (S + 1) + k;
      for (int side = 0; side < 2; ++side) {
        const double sg = side == 0 ? -1 : 1;
        const Vec dst = E[i].p + E[i].n * (sg * std::max(s, 0.6));
        const int ix = I(dst.x) - x0, iy = I(dst.y) - y0;
        bool ok = ix >= 0 && iy >= 0 && ix < w && iy < h;
        if (ok) {
          const int j = iy * w + ix;
          ok = near_[j] >= 0 && E[near_[j]].seg == E[i].seg && (side == 0 ? cov[j] > 0.3f : cov[j] < 0.7f);
        }
        const Vec z = E[i].p + E[i].n * ((E[i].del + (side == 0 ? -E[i].in : E[i].out)) * f + sg * std::max(s, nearest));
        if (side == 1 && small && aiEdge.At(z.x, z.y) > 80) ok = false;
        valid[at * 2 + side] = static_cast<char>(ok);
        const int sh = std::clamp(iy, 0, h - 1) * w + std::clamp(ix, 0, w - 1);
        for (int c = 0; c < 3; ++c) {
          const double v = A[c].At(z.x, z.y);
          if (side == 0) c0[at * 3 + c] = F(v - shade[c][sh]);
          else c1[at * 3 + c] = F(v);
        }
      }
    }
  std::vector<std::pair<float, int>> tmp;
  for (int i = 0; i < N; ++i)
    for (int k = 0; k <= S; ++k)
      for (int side = 0; side < 2; ++side) {
        const Floats& src = side == 0 ? c0 : c1;
        Floats& dst = side == 0 ? pin : pout;
        const int own = (i * (S + 1) + k) * 3, win = small ? 7 : 9, reach = E[i].line ? win : win * 2 / 3;
        tmp.clear();
        for (int pass = 0; pass < 2 && tmp.size() < 3; ++pass) {
          tmp.clear();
          const int ww = reach * (1 + 2 * pass);
          for (int j = std::max(0, i - ww); j <= std::min(N - 1, i + ww); ++j)
            if (E[j].seg == E[i].seg && valid[(j * (S + 1) + k) * 2 + side]) {
              const int q = (j * (S + 1) + k) * 3;
              tmp.emplace_back(src[q] + src[q + 1] + src[q + 2], q);
            }
        }
        if (tmp.empty()) {
          for (int c = 0; c < 3; ++c) dst[own + c] = src[own + c];
          continue;
        }
        std::sort(tmp.begin(), tmp.end());
        const int lo = Count(tmp) / 4, hi = Count(tmp) - lo;
        for (int c = 0; c < 3; ++c) {
          float v = 0;
          for (int j = lo; j < hi; ++j) v += src[tmp[j].second + c];
          dst[own + c] = v / static_cast<float>(hi - lo);
        }
      }

  // the ground: the model's picture, moved with the edges; pixels that still show metal walk outwards or are filled from around
  Floats bg(area * 3);
  std::vector<char> patched(area), bad(area);
  const double metal = small ? 70 : 95;
  for (int i = 0; i < size; ++i) {
    if (cov[i] >= 1 || near_[i] < 0) continue;
    const double d = dist[i];
    const Vec nn = E[near_[i]].n;
    Vec z = Vec{x0 + i % w + 0.5, y0 + i / w + 0.5} + moved(i) * (1 - SmoothStep(5, B, d)) + nn * std::max(0.0, nearest - d);
    if (d < 7)
      for (int st = 0; st < 14 && aiEdge.At(z.x, z.y) > metal; ++st) z = z + nn * 0.5, patched[i] = 1;
    bad[i] = static_cast<char>(d < 7 && aiEdge.At(z.x, z.y) > metal);
    for (int c = 0; c < 3; ++c) bg[3 * i + c] = F(A[c].At(z.x, z.y));
  }
  {
    const Floats was = bg;
    for (int i = 0; i < size; ++i) {
      if (!bad[i] || cov[i] >= 1) continue;
      double v[3] = {}, ww = 1e-9;
      for (int q = -9; q <= 9; ++q)
        for (int p = -9; p <= 9; ++p) {
          const int x = i % w + p, y = i / w + q;
          if (x < 0 || y < 0 || x >= w || y >= h) continue;
          const int j = y * w + x;
          if (cov[j] > 0.5 || bad[j]) continue;
          const double g = std::exp(-(p * p + q * q) / 18.0);
          ww += g;
          for (int c = 0; c < 3; ++c) v[c] += g * (near_[j] >= 0 ? was[3 * j + c] : static_cast<float>(ai[whole(j) * 4 + c]));
        }
      if (ww > 1e-3) {
        for (int c = 0; c < 3; ++c) bg[3 * i + c] = F(v[c] / ww);
        patched[i] = 1;
      }
    }
  }
  {
    Floats next = bg;
    for (int y = 2; y < h - 2; ++y)
      for (int x = 2; x < w - 2; ++x) {
        const int i = y * w + x;
        bool any = false;
        for (int q = -1; q <= 1; ++q)
          for (int p = -1; p <= 1; ++p) any = any || patched[i + q * w + p];
        if (!any || cov[i] >= 1) continue;
        double v[3] = {}, ww = 0;
        for (int q = -2; q <= 2; ++q)
          for (int p = -2; p <= 2; ++p) {
            const int j = i + q * w + p;
            if (cov[j] >= 1 || near_[j] < 0) continue;
            const double g = std::exp(-(p * p + q * q) / 3.0);
            ww += g;
            for (int c = 0; c < 3; ++c) v[c] += g * bg[3 * j + c];
          }
        if (ww <= 0) continue;
        for (int c = 0; c < 3; ++c) next[3 * i + c] = F(v[c] / ww);
      }
    bg = std::move(next);
  }

  // narrow notches of the lower row: colour learnt from the clean ground of the same row that has the same letter parts around it
  Floats learnt(area * 3), learntShare(area);
  if (small) {
    for (int i = 0; i < size; ++i) {
      if (near_[i] < 0 || cov[i] >= 1 || dist[i] >= 8) continue;
      const int y = i / w;
      bool up = false, down = false;
      for (int q = 1; q <= 6; ++q) {
        if (y - q >= 0 && cov[i - q * w] > 0.5) up = true;
        if (y + q < h && cov[i + q * w] > 0.5) down = true;
      }
      if (patched[i] || bad[i] || (up && down)) learntShare[i] = 1;
    }
    const Floats hard = learntShare;
    learntShare = Blur2(learntShare, w, h, 1.3, 1.3);
    const Floats around = Blur2(cov, w, h, 1.2, 1.2);
    std::array<Floats, 3> tone;  // the ground's slow colour changes
    {
      Floats open(area);
      for (int i = 0; i < size; ++i) open[i] = cov[i] <= 0 && (near_[i] < 0 || dist[i] > 4) ? 1.0f : 0.0f;
      const Floats openBlur = Blur2(open, w, h, 9, 4);
      for (int c = 0; c < 3; ++c) {
        Floats t(area);
        for (int i = 0; i < size; ++i)
          if (open[i] > 0) t[i] = O[c].v[whole(i)];
        tone[c] = Blur2(t, w, h, 9, 4);
        for (int i = 0; i < size; ++i) tone[c][i] = openBlur[i] > 1e-4 ? tone[c][i] / openBlur[i] : 0.0f;
      }
    }
    constexpr int kLook = 10, kFeatures = kLook + 4;
    constexpr int lookX[kLook] = {0, 0, 0, -4, 4, -4, -7, 4, 0, -8}, lookY[kLook] = {-3, -7, 4, 0, 0, -4, -7, -4, 8, 0};
    using Features = std::array<float, kFeatures>;
    const auto featuresOf = [&](int i) {
      Features f{};
      const int x = i % w, y = i / w;
      for (int k = 0; k < kLook; ++k) {
        const int xx = x + lookX[k], yy = y + lookY[k];
        f[k] = xx < 0 || yy < 0 || xx >= w || yy >= h ? 0.0f : around[yy * w + xx];
      }
      f[kLook] = static_cast<float>(y) / 12.0f;
      for (int c = 0; c < 3; ++c) f[kLook + 1 + c] = tone[c][i] / 45.0f;
      return f;
    };
    std::vector<std::pair<Features, int>> donors;
    for (int i = 0; i < size; ++i) {
      if (near_[i] < 0 || cov[i] > 0 || dist[i] <= 1.2 || dist[i] >= 9 || hard[i] != 0 || learntShare[i] >= 0.3) continue;
      const int z = whole(i);
      double df = 0;
      for (int c = 0; c < 3; ++c) df = std::max<double>(df, std::abs(bg[3 * i + c] - O[c].v[z]));
      if (df < 45 && aiEdge.v[z] < 50) donors.emplace_back(featuresOf(i), i);
    }
    if (donors.size() > 200) {
      InParallel(h, [&](int y) {
        std::vector<float> ds(donors.size());
        for (int i = y * w; i < (y + 1) * w; ++i) {
          if (learntShare[i] <= 0.02 || cov[i] >= 1) continue;
          const Features f = featuresOf(i);
          double v[3] = {}, ws = 0, bd = 1e9;
          for (std::size_t j = 0; j < ds.size(); ++j) {
            float s = 0;
            for (int k = 0; k < kFeatures; ++k) {
              const float d = donors[j].first[k] - f[k];
              s += d * d;
            }
            ds[j] = s;
            if (s < bd) bd = s;
          }
          const double sg = bd + 0.12;
          for (std::size_t j = 0; j < ds.size(); ++j)
            if (ds[j] < bd + 6 * sg * 0.5) {
              const double g = std::exp(-(ds[j] - bd) / (0.25 * sg));
              ws += g;
              for (int c = 0; c < 3; ++c) v[c] += g * bg[donors[j].second * 3 + c];
            }
          for (int c = 0; c < 3; ++c) learnt[3 * i + c] = F(v[c] / ws);
        }
      });
    } else {
      std::fill(learntShare.begin(), learntShare.end(), 0.0f);
    }
  }

  // where the nearest edge changes between the two sides of a wedge, both walls meet: they are mixed over about two pixels
  Floats meet(area);
  if (!small) {
    for (int y = 1; y < h - 1; ++y)
      for (int x = 1; x < w - 1; ++x) {
        const int i = y * w + x;
        if (cov[i] >= 1 || near_[i] < 0 || dist[i] > 7) continue;
        const OutlinePoint& a = E[near_[i]];
        for (int q = -1; q <= 1; ++q)
          for (int p = -1; p <= 1; ++p) {
            const int j = i + q * w + p;
            if (near_[j] >= 0 && cov[j] < 1 && E[near_[j]].seg != a.seg && E[near_[j]].n.Dot(a.n) < -0.5) meet[i] = 1;
          }
      }
    meet = Blur2(meet, w, h, 1.2, 1.2);
  }
  const auto fromProfile = [&](const Floats& p, int i, int c) {
    const double k = std::min(dist[i] * 2.0, S - 0.001);
    const int kk = I(k), q = (near_[i] * (S + 1) + kk) * 3 + c;
    const double kf = k - kk;
    return p[q] * (1 - kf) + p[std::min(q + 3, Count(p) - 3 + c)] * kf;
  };
  const auto groundAt = [&](int i, int c) {
    const double d = dist[i], wl = SmoothStep(0.6 * d + 2, 0.6 * d + 8, toEnd[near_[i]]) * (1 - SmoothStep(small ? 3 : 5, B - 2, d));
    return fromProfile(pout, i, c) * wl + bg[3 * i + c] * (1 - wl);
  };

  for (int i = 0; i < size; ++i) {
    const int z = whole(i), oi = z * 4;
    const double d = near_[i] >= 0 ? static_cast<double>(dist[i]) : 99.0;
    const float a = cov[i];
    cover[z] = std::max(cover[z], a);
    if (a <= 0 && d >= B - 1) continue;
    double df = 0;
    for (int c = 0; c < 3; ++c) df = std::max<double>(df, std::abs(static_cast<float>(ai[oi + c]) - shade[c][i]));
    for (int c = 0; c < 3; ++c) {
      const double cur = ai[oi + c];
      double inner = 0, outer = 0;
      if (a > 0) {
        const double sh = shade[c][i];
        inner = small ? sh : cur + (sh - cur) * SmoothStep(10, 32, df);
        if (near_[i] >= 0) {
          double e = sh + fromProfile(pin, i, c);
          if (small && d > 0.7) e = std::max(e, sh - 10);
          const double wi = 1 - SmoothStep(small ? 2 : 4, small ? 5 : 10, d);
          inner = e * wi + inner * (1 - wi);
        }
      }
      if (a < 1) {
        outer = cur;
        if (near_[i] >= 0) {
          outer = groundAt(i, c);
          if (meet[i] > 0.05) {
            double v = 0, ww = 0;
            for (int q = -3; q <= 3; ++q)
              for (int p = -3; p <= 3; ++p) {
                const int xx = i % w + p, yy = i / w + q;
                if (xx < 0 || yy < 0 || xx >= w || yy >= h) continue;
                const int j = yy * w + xx;
                if (near_[j] < 0 || cov[j] >= 0.9) continue;
                const double g = std::exp(-(p * p + q * q) / 3.4) * (1 - cov[j]);
                ww += g, v += g * groundAt(j, c);
              }
            if (ww > 0.05) {
              const double t = std::min(1.0, meet[i] * 2.5);
              outer = outer * (1 - t) + v / ww * t;
            }
          }
          if (learntShare[i] > 0.02) {
            const double t = std::min(1.0, learntShare[i] * 1.6);
            outer = outer * (1 - t) + learnt[3 * i + c] * t;
          }
        }
      }
      o[oi + c] = ToByte(inner * a + outer * (1 - a));
    }
  }
}

// ---- the menu logos ----

// The average of `f` over a box, by bilinear samples about a pixel apart.
double AreaMean(const Floats& f, int W, int H, double x0, double y0, double x1, double y1) {
  double s = 0, n = 0;
  const int nx = std::max(2, I(std::ceil(x1 - x0))), ny = std::max(2, I(std::ceil(y1 - y0)));
  for (int j = 0; j < ny; ++j)
    for (int i = 0; i < nx; ++i) {
      const double x = x0 + (i + 0.5) * (x1 - x0) / nx - 0.5, y = y0 + (j + 0.5) * (y1 - y0) / ny - 0.5;
      if (x < 0 || y < 0 || x >= W - 1 || y >= H - 1) continue;
      const int a = I(x), b = I(y), k = b * W + a;
      const double fx = x - a, fy = y - b;
      s += (f[k] * (1 - fx) + f[k + 1] * fx) * (1 - fy) + (f[k + W] * (1 - fx) + f[k + W + 1] * fx) * fy;
      n += 1;
    }
  return n > 0 ? s / n : 0;
}

using Place = std::array<double, 5>;  // Register's result
struct Source {
  Place p{};
  std::array<double, 3> add{};  // the menu banner's blue less the loading banner's
  bool banner = true;           // the banner itself comes from here too, not only the letters
};

struct LogoRows {
  const char* key;
  const char* lower;                 // the lower line's text
  int dx, dy;                        // where the logo lies in the picture, against the loading pages
  float lowerLo, lowerHi;
};
constexpr LogoRows kLogoRows[] = {
    {"3361A69E988F55C9-512x184", "HOTPURSUIT2", 0, 0, 60, 110},          // loading page, English
    {"70EC7019CDD5018C-512x184", "POURSUITEINFERNA&2", 0, 0, 70, 150},   // loading page, French
    {"9379EBEC8F4DC01A-512x448", "HOTPURSUIT2", 8, 372, 60, 110},        // title
};
struct MenuPair { const char *menu, *loading; bool french; };
constexpr MenuPair kMenuPairs[] = {
    {"7BB821C724420A72-296x80", "3361A69E988F55C9-512x184", false},
    {"3BF7AAE9E9266E00-296x80", "70EC7019CDD5018C-512x184", true},
};

bool SizesFit(const std::vector<std::uint32_t>& big, const std::vector<std::uint32_t>& orig, int w, int h) {
  if (w < 8 || h < 8) return false;
  const std::size_t n = static_cast<std::size_t>(w) * static_cast<std::size_t>(h);
  return orig.size() == n && big.size() == n * 16;
}

}  // namespace

std::array<double, 5> Register(const std::vector<float>& big, int W, int H, const std::vector<float>& sm, int w, int h, const std::array<double, 4>& start,
                               int x0, int y0, int x1, int y1) {
  std::array<double, 4> p = start;
  x0 = std::max(0, x0), y0 = std::max(0, y0), x1 = std::min(w, x1), y1 = std::min(h, y1);
  if (x1 <= x0 || y1 <= y0) return {p[0], p[1], p[2], p[3], 1e9};
  const auto residual = [&](const std::array<double, 4>& q) {
    std::vector<double> o;
    o.reserve(static_cast<std::size_t>(x1 - x0) * static_cast<std::size_t>(y1 - y0));
    for (int y = y0; y < y1; ++y)
      for (int x = x0; x < x1; ++x)
        o.push_back(AreaMean(big, W, H, (4 * x - q[0]) / q[1], (4 * y - q[2]) / q[3], (4 * x + 4 - q[0]) / q[1], (4 * y + 4 - q[2]) / q[3]) - sm[y * w + x]);
    return o;
  };
  constexpr double step[4] = {0.2, 0.0004, 0.2, 0.0008};
  double e0 = 1e18;
  for (int it = 0; it < 12; ++it) {  // Gauss-Newton with difference quotients
    const std::vector<double> r = residual(p);
    double e = 0;
    for (const double z : r) e += z * z;
    e = std::sqrt(e / static_cast<double>(Count(r)));
    if (e > e0 - 0.002) break;
    e0 = e;
    std::array<std::vector<double>, 4> J;
    for (int k = 0; k < 4; ++k) {
      std::array<double, 4> q = p;
      q[k] += step[k];
      J[k] = residual(q);
      for (std::size_t i = 0; i < r.size(); ++i) J[k][i] = (J[k][i] - r[i]) / step[k];
    }
    double A[4][5] = {};
    for (int a = 0; a < 4; ++a) {
      for (int b = 0; b < 4; ++b)
        for (std::size_t i = 0; i < r.size(); ++i) A[a][b] += J[a][i] * J[b][i];
      for (std::size_t i = 0; i < r.size(); ++i) A[a][4] -= J[a][i] * r[i];
    }
    for (int a = 0; a < 4; ++a) {
      const double d = A[a][a];
      if (!(std::abs(d) > 1e-12)) return {p[0], p[1], p[2], p[3], 1e9};
      for (int c = a; c < 5; ++c) A[a][c] /= d;
      for (int b = 0; b < 4; ++b) {
        if (b == a) continue;
        const double m = A[b][a];
        for (int c = a; c < 5; ++c) A[b][c] -= m * A[a][c];
      }
    }
    for (int a = 0; a < 4; ++a) p[a] += A[a][4];
    if (!(p[1] > 0.05 && p[3] > 0.05)) return {p[0], p[1], p[2], p[3], 1e9};
  }
  return {p[0], p[1], p[2], p[3], e0};
}

std::string LoadingKeyOf(const std::string& menuKey) {
  for (const MenuPair& m : kMenuPairs)
    if (menuKey == m.menu) return m.loading;
  return {};
}
std::string MenuKeyOf(const std::string& loadingKey) {
  for (const MenuPair& m : kMenuPairs)
    if (loadingKey == m.loading) return m.menu;
  return {};
}

bool StraightenRows(const std::vector<RowSpec>& specs, std::vector<std::uint32_t>& big, const std::vector<std::uint32_t>& orig, int w, int h, Straight& out,
                    std::string* log) {
  out = {};
  if (!SizesFit(big, orig, w, h)) {
    Say(log, "wrong picture size");
    return false;
  }
  const int W = 4 * w, H = 4 * h;
  for (const RowSpec& r : specs)
    if (r.text.empty() || r.x0 < 0 || r.y0 < 0 || r.x1 >= W || r.y1 >= H || r.x1 <= r.x0 || r.y1 <= r.y0) {
      Say(log, "a row lies outside the picture");
      return false;
    }
  const Bytes a = ToBytes(orig), was = ToBytes(big);
  const Floats cold = Face(a, 4), aiCold = Face(was, 10);
  const Field aiEdge{Face(was, 1), W, H};
  Fields f;
  f.origEdge = {Up4(Face(a, 1), w, h), W, H};
  f.aiTall = {Less(BlurClamped(aiCold, W, H, 2.3), 135), W, H};
  f.aiLow = {Less(BlurClamped(aiCold, W, H, 1.0), 130), W, H};
  f.aiEdge = &aiEdge;
  std::vector<Row> rows;
  for (const RowSpec& r : specs) {
    f.orig = LevelledField(cold, w, h, r);
    Row R;
    R.spec = &r, R.small = r.lower, R.x0 = r.x0, R.y0 = r.y0, R.x1 = r.x1, R.y1 = r.y1;
    if (!BuildRow(R, f, log)) return false;
    for (const ShapePtr& s : R.shapes)  // (an outline that ran away would be a fit gone wrong, never a letter)
      for (const Vec q : s->outl)
        if (!(q.x > r.x0 - 40 && q.x < r.x1 + 40 && q.y > r.y0 - 40 && q.y < r.y1 + 40 && q.x > 0 && q.y > 0 && q.x < W - 1 && q.y < H - 1)) {
          Say(log, std::string("the outline of ") + s->ch + " leaves its row");
          return false;
        }
    rows.push_back(std::move(R));
  }

  const Bytes ai = OnBlack(was), black = OnBlack(a);
  std::array<Field, 3> A, O;
  for (int c = 0; c < 3; ++c) A[c] = {Channel(ai, c), W, H}, O[c] = {Up4(Channel(black, c), w, h), W, H};
  Bytes o = ai;
  Floats cover(static_cast<std::size_t>(W) * H);
  for (const Row& R : rows) PaintRow(R, ai, W, H, A, O, aiEdge, o, cover);
  o = OffBlack(o, was, cover);
  std::memcpy(big.data(), o.data(), o.size());

  out.w = W, out.h = H;
  out.bgra = OnBlack(o);
  out.cover = std::move(cover);
  for (float& v : out.cover) v = F(std::nearbyint(255.0 * v)) / 255.0f;
  // the boundary before the "2", along the letters' slant (0.58 of a pixel left per pixel down)
  double lastLetter = -1e18, two = 1e18;
  for (const Row& R : rows)
    for (const ShapePtr& s : R.shapes)
      for (const Vec q : s->st) {
        if (s->ch == '&') lastLetter = std::max(lastLetter, q.x + 0.58 * q.y);
        if (s->ch == '2') two = std::min(two, q.x + 0.58 * q.y);
      }
  if (lastLetter > -1e17 && two < 1e17) out.gap = (lastLetter + two) / 2;
  out.ok = true;
  return true;
}

bool StraightenLogo(const std::string& key, std::vector<std::uint32_t>& big, const std::vector<std::uint32_t>& orig, int w, int h, Straight& out,
                    std::string* log) {
  out = {};
  for (const LogoRows& l : kLogoRows) {
    if (key != l.key) continue;
    RowSpec top, low;
    top.text = "NEEDSPEED|FOR";
    top.x0 = 425 + l.dx, top.y0 = 264 + l.dy, top.x1 = 1660 + l.dx, top.y1 = 456 + l.dy;
    low.text = l.lower;
    low.x0 = 425 + l.dx, low.y0 = 472 + l.dy, low.x1 = 1660 + l.dx, low.y1 = 576 + l.dy;
    low.levelLo = l.lowerLo, low.levelHi = l.lowerHi, low.levelShare = 0.5f, low.lower = true;
    return StraightenRows({top, low}, big, orig, w, h, out, log);
  }
  return false;
}

bool StraightenMenu(const std::string& key, std::vector<std::uint32_t>& big, const std::vector<std::uint32_t>& orig, int w, int h, const Straight& loading,
                    std::string* log) {
  const MenuPair* pair = nullptr;
  for (const MenuPair& m : kMenuPairs)
    if (key == m.menu) pair = &m;
  if (!pair) return false;
  if (!loading.ok || !SizesFit(big, orig, w, h) || w != 296 || h != 80) {
    Say(log, "no straightened loading logo, or a wrong picture size");
    return false;
  }
  constexpr int kBx0 = 205, kBy0 = 112, kBx1 = 1100, kBy1 = 298, kBanner = 226;  // the lettering, and where the banner starts (4x)
  const int W = 4 * w, H = 4 * h;
  const Bytes a = ToBytes(orig), ai = ToBytes(big);
  const Floats sm = DarkestChannel(a);
  Floats dark(loading.cover.size());
  for (std::size_t i = 0; i < dark.size(); ++i) dark[i] = std::min(loading.bgra[4 * i], std::min(loading.bgra[4 * i + 1], loading.bgra[4 * i + 2]));
  const auto find = [&](std::array<double, 4> p, int x0, int y0, int x1, int y1) { return Register(dark, loading.w, loading.h, sm, w, h, p, x0, y0, x1, y1); };

  // the upper line, the lower line and (French: drawn at another size) the "2" each have their own place
  std::vector<Source> src(1);
  src[0].p = find({-68, 0.7031, -36, 0.57}, 58, 28, 275, 55);
  if (!pair->french) {
    src.emplace_back();
    src[1].p = find({src[0].p[0], src[0].p[1], src[0].p[2], src[0].p[3]}, 52, 57, 268, 75);
  } else {
    if (std::isnan(loading.gap)) {
      Say(log, "no boundary before the 2");
      return false;
    }
    src.resize(3);
    src[1].p = find({-68.6, 0.695, -89.6, 0.688}, 56, 59, 234, 70);  // the words
    src[2].p = find({-20, 0.667, -112, 0.73}, 236, 58, 263, 74);     // the "2"
    src[2].banner = false;
    // the banner's blue: this disc's menu logo against this disc's loading logo
    const auto blue = [](const std::uint8_t* q) { return q[0] > 120 && q[2] < 60; };
    double sb[3] = {}, sa[3] = {}, nb = 0, na = 0;
    for (int y = 478; y < 526 && y < loading.h; y += 2)
      for (int x = 460; x < 1420 && x < loading.w; x += 2) {
        const std::size_t i = static_cast<std::size_t>(y) * loading.w + x;
        const std::uint8_t* q = &loading.bgra[4 * i];
        if (loading.cover[i] > 0 || !blue(q)) continue;
        for (int c = 0; c < 3; ++c) sb[c] += q[c];
        nb += 1;
      }
    for (int y = 59; y < 68; ++y)
      for (int x = 56; x < 262; ++x) {
        const std::uint8_t* q = &a[4 * (static_cast<std::size_t>(y) * w + x)];
        if (!blue(q) || q[3] <= 240) continue;
        for (int c = 0; c < 3; ++c) sa[c] += q[c];
        na += 1;
      }
    if (nb > 0 && na > 0)
      for (int c = 0; c < 3; ++c) src[1].add[c] = src[2].add[c] = sa[c] / na - sb[c] / nb;
  }
  for (const Source& s : src)
    if (!(s.p[4] < 60) || std::abs(s.p[1] - 0.69) > 0.06 || std::abs(s.p[3] - 0.64) > 0.14) {
      Say(log, "the loading logo's artwork was not found in the menu logo");
      return false;
    }
  const auto pick = [&](int X, int Y) {
    if (Y < 226) return 0;
    if (!pair->french) return 1;
    const auto beyond = [&](const Place& p) { return (X + 0.5 - p[0]) / p[1] + 0.58 * (Y + 0.5 - p[2]) / p[3] >= loading.gap; };
    if (Y >= 232 && beyond(src[2].p)) return 2;
    return Y >= 236 && Y < 270 && !beyond(src[1].p) ? 1 : -1;
  };
  const auto mean = [&](const Floats& f, const Place& p, int X, int Y) {
    return AreaMean(f, loading.w, loading.h, (X - p[0]) / p[1], (Y - p[2]) / p[3], (X + 1 - p[0]) / p[1], (Y + 1 - p[2]) / p[3]);
  };

  Bytes o = ai;
  int opq = 1;
  for (std::size_t i = 3; i < a.size(); i += 4) opq = std::max<int>(opq, a[i]);
  const Floats al = Up4(Channel(a, 3), w, h);
  std::array<Floats, 3> B, oc;
  for (int c = 0; c < 3; ++c) B[c] = Channel(loading.bgra, c), oc[c] = Up4(Channel(a, c), w, h);
  Floats cov(static_cast<std::size_t>(W) * H);
  for (int Y = kBy0; Y < kBy1; ++Y)
    for (int X = kBx0; X < kBx1; ++X) {
      const int k = pick(X, Y);
      if (k >= 0) cov[Y * W + X] = F(mean(loading.cover, src[k].p, X, Y));
    }
  const Floats close = BlurClamped(cov, W, H, 2.0), wide = BlurClamped(cov, W, H, 6.0);

  // inside the box (soft border) the small logo is the large one seen at this size; its own transparency stays
  for (int Y = kBy0; Y < kBy1; ++Y)
    for (int X = kBx0; X < kBx1; ++X) {
      const int i = Y * W + X, k = pick(X, Y);
      if (k < 0) continue;
      const Source& s = src[k];
      double m = Clamp01((close[i] - 0.02) / 0.10);
      const double solid = al[i] / static_cast<float>(opq);
      if (Y < kBanner) {
        const bool high = Y < kBanner - 14;
        m = std::max(m, Clamp01((wide[i] - 0.02) / 0.10) * Clamp01((solid - (high ? 0.30 : 0.80)) / (high ? 0.25 : 0.15)));
      } else if (s.banner) {
        m = std::max(m, Clamp01((solid - 0.90) / 0.08) * Clamp01((Y - kBanner) / 4.0) * Clamp01(wide[i] / 0.04));
      }
      if (m <= 0) continue;
      const double alpha = std::clamp<double>(std::max(cov[i] * static_cast<float>(opq), al[i]), 0.0, opq);
      // the disc's small logo keeps plain colours beside its transparency, so colours are mixed as they are
      for (int c = 0; c < 3; ++c) {
        double v = mean(B[c], s.p, X, Y);
        v += s.add[c] * (1 - cov[i]) * Clamp01((v - 12) / 48);
        o[4 * i + c] = ToByte(ai[4 * i + c] + (v - ai[4 * i + c]) * m);
      }
      o[4 * i + 3] = ToByte(ai[4 * i + 3] + (alpha - ai[4 * i + 3]) * m);
    }

  // dark ground: where the disc is dark and smooth the model's sparks are noise; the disc's own colour, enlarged
  for (int Y = kBy0; Y < kBanner - 6; ++Y)
    for (int X = kBx0; X < kBx1; ++X) {
      const int i = Y * W + X;
      if (cov[i] >= 1 || al[i] > 0.95 * opq) continue;
      const double alpha = std::clamp<double>(al[i], 0.0, opq) / opq;
      double lo = 0, now = 0, plain = 0;
      const double fx0 = std::clamp((X + 0.5) / 4 - 0.5, 0.0, w - 1.001), fy0 = std::clamp((Y + 0.5) / 4 - 0.5, 0.0, h - 1.001);
      const int ax = I(fx0), ay = I(fy0);
      const double fx = fx0 - ax, fy = fy0 - ay;
      for (int c = 0; c < 3; ++c) {
        double v = 0;  // (bilinear: no ringing next to the bright letters)
        for (int q = 0; q < 4; ++q) {
          const int j = 4 * ((ay + q / 2) * w + ax + q % 2);
          v += a[j + c] * static_cast<double>(a[j + 3]) / opq * (q % 2 == 0 ? 1 - fx : fx) * (q / 2 == 0 ? 1 - fy : fy);
        }
        plain = std::max(plain, v);
        lo = std::max(lo, oc[c][i] * alpha);
        now = std::max(now, o[4 * i + c] * static_cast<double>(o[4 * i + 3]) / opq);
      }
      const double m = Clamp01((90 - lo) / 40) * Clamp01((now - lo) / 8) * std::max(Clamp01((now - 46) / 8), Clamp01((26 - plain) / 10)) *
                       Clamp01(wide[i] / 0.02) * (1 - cov[i]);
      if (m <= 0.02) continue;
      for (int c = 0; c < 3; ++c) o[4 * i + c] = ToByte(o[4 * i + c] + (std::max(0.0f, oc[c][i]) - o[4 * i + c]) * m);
      o[4 * i + 3] = ToByte(o[4 * i + 3] + (alpha * opq - o[4 * i + 3]) * m);
    }
  std::memcpy(big.data(), o.data(), o.size());
  return true;
}

}  // namespace texup::logogeom
