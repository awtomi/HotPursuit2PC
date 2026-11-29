// Internal resolution limits (ADR 0020): which scales a render target can have. A GPU target is (fbw * 64) x 1024 GS pixels
// times the scale, and Direct3D 11 textures are at most 16384 pixels per side (8192 on feature level 10). Pure logic (the
// renderer asks; a test checks it).
#pragma once

#include <cmath>

namespace gpuscale {

constexpr int kScales[] = {1, 2, 3, 4, 6, 8, 16};  // the Internal resolution choices, ascending
constexpr int kScaleCount = sizeof kScales / sizeof kScales[0];
constexpr int kLimit11 = 16384;  // largest texture side, feature level 11
constexpr int kLimit10 = 8192;   // feature level 10

// A target of fbw * 64 x height GS pixels at `scale` stays within `limit` pixels per side (inclusive).
inline bool Fits(int fbw, int height, int scale, int limit) {
  const long long w = (fbw < 1 ? 1LL : fbw) * 64 * scale, h = static_cast<long long>(height) * scale;
  return w <= limit && h <= limit;
}

// The largest scale in kScales that is <= `want` and fits (1 always: the PS2's own size is the floor).
inline int Fit(int want, int fbw, int height, int limit) {
  int best = 1;
  for (int s : kScales)
    if (s <= want && Fits(fbw, height, s, limit)) best = s;
  return best;
}

// The next lower scale in kScales than `scale` (1 stays 1): after a failed allocation.
inline int Lower(int scale) {
  int best = 1;
  for (int s : kScales)
    if (s < scale) best = s;
  return best;
}

// An allocation counts as done only with a success HRESULT (>= 0) and an object: E_OUTOFMEMORY, device removal and every other
// failure take the step-down path.
inline bool Allocated(long hr, bool haveObject) { return hr >= 0 && haveObject; }

// Sample limits along one axis of a flat 2D quad covering [a0, a1] (GS pixels) whose texture coordinate runs from `ua` at a0 with
// slope `s` (texels per pixel, signed). The 1x GS draws only the pixels whose centres (k + 0.5) fall inside the quad, so its
// edge pixels sample at the first and last such centres, which are NOT always half a pixel inside (a fractional edge puts the
// last centre closer to it). Samples at N x stay between those two centres: nothing past what 1x samples, nothing less. `inset`
// (pixels, 0 for textures) pulls both further in (a render target's border texels hold leftovers). Narrower than the inset
// allows: both limits sit at the middle. lo <= hi on return.
inline void AxisLimit(float a0, float a1, float ua, float s, float inset, float& lo, float& hi) {
  float c0 = std::ceil(a0 - 0.5f) + 0.5f + inset, c1 = std::ceil(a1 - 0.5f) - 0.5f - inset;
  if (c0 > c1) c0 = c1 = 0.5f * (a0 + a1);
  const float p = ua + (c0 - a0) * s, q = ua + (c1 - a0) * s;
  lo = p < q ? p : q;
  hi = p < q ? q : p;
}

}  // namespace gpuscale
