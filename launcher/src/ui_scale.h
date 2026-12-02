// The launcher's Interface Scale (v0.5.4): percent steps, clamping, and the page layout maths shared by the GUI and its tests.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace uiscale {

constexpr int kSteps[] = {75, 90, 100, 110, 125, 150};
constexpr int kStepCount = static_cast<int>(sizeof kSteps / sizeof kSteps[0]);
constexpr int kMin = 75, kMax = 150, kDefault = 100;

// Any stored value -> the nearest step inside 75..150 (ties go to the smaller step).
inline int Clamp(long long pct) {
  pct = std::clamp<long long>(pct, kMin, kMax);
  int best = kDefault;
  long long bestD = 1000;
  for (int s : kSteps) {
    const long long d = std::llabs(pct - s);
    if (d < bestD) {
      bestD = d;
      best = s;
    }
  }
  return best;
}
inline int IndexOf(int pct) {
  const int c = Clamp(pct);
  for (int i = 0; i < kStepCount; ++i)
    if (kSteps[i] == c) return i;
  return 2;
}
inline float Factor(int pct) { return static_cast<float>(Clamp(pct)) / 100.0f; }

// A page's content is laid out in 1/Factor-th of the viewport width, so at 150% a two-column page has room for one column only.
// `contentWidth` is the unscaled width a two-column layout needs; true when it no longer fits and the page must stack its columns.
inline bool StackColumns(float viewportWidth, float contentWidth, float factor) { return contentWidth * factor > viewportWidth + 0.5f; }

// Scrolling: the largest offset, in window units, of content `contentH` tall in a viewport `viewportH` tall (small overflows are ignored).
inline float MaxScroll(float contentH, float viewportH) {
  const float over = contentH - viewportH;
  return over > 8.0f ? over : 0.0f;
}
inline float ClampScroll(float v, float contentH, float viewportH) { return std::clamp(v, 0.0f, MaxScroll(contentH, viewportH)); }

}  // namespace uiscale
