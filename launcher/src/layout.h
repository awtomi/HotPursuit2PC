// Launcher layout: spacing tokens and pure rectangle helpers (stacks, grid). No GDI+ here, so tests link it alone.
#pragma once

#include <vector>

namespace hp2layout {

struct Rect {
  float x, y, w, h;
};

constexpr int kGapXS = 8, kGapS = 12, kGapM = 20, kGapL = 32;
constexpr int kRowH = 34, kHeadGap = 40, kBtnH = 44, kPanelPad = 32;

namespace detail {
// Size of one of n cells along an axis of `total` with `gap` between cells: never negative.
inline float Cell(float total, int n, float gap) {
  const float c = (total - gap * static_cast<float>(n - 1)) / static_cast<float>(n);
  return c > 0.f ? c : 0.f;
}
}  // namespace detail

// n equal rows stacked top to bottom; the last row ends exactly on r's bottom edge when the gaps fit. n <= 0: empty.
inline std::vector<Rect> VStack(const Rect& r, int n, float gap) {
  std::vector<Rect> out;
  if (n <= 0) return out;
  const float h = detail::Cell(r.h, n, gap);
  for (int i = 0; i < n; ++i) out.push_back({r.x, r.y + (h + gap) * static_cast<float>(i), r.w, h});
  return out;
}

// n equal columns left to right.
inline std::vector<Rect> HStack(const Rect& r, int n, float gap) {
  std::vector<Rect> out;
  if (n <= 0) return out;
  const float w = detail::Cell(r.w, n, gap);
  for (int i = 0; i < n; ++i) out.push_back({r.x + (w + gap) * static_cast<float>(i), r.y, w, r.h});
  return out;
}

// cols x rows equal cells, row-major. cols <= 0 or rows <= 0: empty.
inline std::vector<Rect> Grid(const Rect& r, int cols, int rows, float gapX, float gapY) {
  std::vector<Rect> out;
  if (cols <= 0 || rows <= 0) return out;
  const float w = detail::Cell(r.w, cols, gapX), h = detail::Cell(r.h, rows, gapY);
  for (int j = 0; j < rows; ++j)
    for (int i = 0; i < cols; ++i)
      out.push_back({r.x + (w + gapX) * static_cast<float>(i), r.y + (h + gapY) * static_cast<float>(j), w, h});
  return out;
}

}  // namespace hp2layout
