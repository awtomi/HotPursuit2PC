// Fitting a label into a width (pure, no GDI: the measure is injected). The launcher's and the game menu's tight labels run in six
// languages; a translation that does not fit first shrinks (never below `minScale` of its size, 78 % by default), then is cut with "...".
#pragma once

#include <algorithm>
#include <functional>
#include <string>

namespace hp2style {

// Width of `text` drawn at `size` (any unit, as long as maxW uses it too).
using MeasureFn = std::function<float(const std::wstring&, float)>;

struct FitResult {
  std::wstring text;
  float size = 0;
  bool shrunk = false, ellipsized = false;
};

// The longest prefix of `s` that, with an ellipsis appended, fits `maxW` (trailing spaces before the ellipsis are dropped); `s` itself
// when it fits already.
inline std::wstring EllipsizeToWidth(const std::wstring& s, float maxW, float size, const MeasureFn& measure) {
  if (measure(s, size) <= maxW) return s;
  const std::wstring dots = L"\u2026";
  std::size_t lo = 0, hi = s.size();  // the best n is in [lo, hi): measure(prefix(n) + dots) <= maxW holds for lo
  while (lo + 1 < hi) {
    const std::size_t mid = (lo + hi) / 2;
    if (measure(s.substr(0, mid) + dots, size) <= maxW) lo = mid;
    else hi = mid;
  }
  std::wstring head = s.substr(0, lo);
  while (!head.empty() && head.back() == L' ') head.pop_back();
  return head + dots;
}

inline FitResult FitLabel(const std::wstring& s, float maxW, float size, const MeasureFn& measure, float minScale = 0.78f) {
  FitResult r{s, size, false, false};
  if (maxW <= 0 || s.empty()) return r;
  const float w = measure(s, size);
  if (w <= maxW) return r;
  const float floorSize = size * minScale;
  float sz = std::max(floorSize, size * maxW / w);
  while (sz > floorSize && measure(s, sz) > maxW) sz = std::max(floorSize, sz - 0.5f);
  r.size = sz;
  r.shrunk = true;
  if (measure(s, sz) <= maxW) return r;
  r.text = EllipsizeToWidth(s, maxW, sz, measure);
  r.ellipsized = true;
  return r;
}

}  // namespace hp2style
