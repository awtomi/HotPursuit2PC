// The F1 menu's "HD Textures" row: Original (1x / Off), 2x, 4x, 8x <-> hp2native.ini [textures] replace + hd_scale (the keys the
// launcher uses). Pure functions (unit-tested, no Windows). 1x = replacements off (replace=0); the generated pack stays on disk.
#pragma once
#include <algorithm>

namespace hdopt {

constexpr int kCount = 4;  // 0 Original (1x / Off), 1 2x, 2 4x, 3 8x
constexpr int kDefaultScale = 4;

inline int Clamp(int option) { return std::clamp(option, 0, kCount - 1); }
// The option for the ini's values: replace=0 is Original; else hd_scale (2, 4, 8; anything else rounds up to the next step, max 8).
inline int FromIni(bool replaceOn, int hdScale) {
  if (!replaceOn) return 0;
  return hdScale <= 2 ? 1 : hdScale <= 4 ? 2 : 3;
}
// The one decision: HD replacements (and the text/UI glyph shader that goes with them) run for 2x, 4x, 8x; the factor 1 (Original) never.
inline bool HdReplacementActive(int factor) { return factor >= 2; }
// The factor an option stands for: 1 (Original), 2, 4, 8.
inline int FactorOf(int option) {
  switch (Clamp(option)) {
    case 1: return 2;
    case 2: return 4;
    case 3: return 8;
    default: return 1;
  }
}
// The real-time upscaler's factor for an ini hd_scale: the same rounding as the F1 option (3 -> 4x), capped at 4.
inline int AutoScale(int hdScale) { return FactorOf(FromIni(true, hdScale)) >= 4 ? 4 : 2; }
inline bool Enabled(int option) { return HdReplacementActive(FactorOf(option)); }
// The hd_scale an option stands for (2, 4, 8); Original keeps `current` (the pack's scale is not touched).
inline int ScaleOf(int option, int current) {
  switch (Clamp(option)) {
    case 1: return 2;
    case 2: return 4;
    case 3: return 8;
    default: return current;
  }
}

}  // namespace hdopt
