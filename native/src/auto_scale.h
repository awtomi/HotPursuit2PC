// Automatic internal resolution: one more value of the "Internal resolution" setting. Pure logic (the game and the launcher pass
// the screen and the PC in; a test checks it).
//
// Rounding rule: the first step of kTable whose `lines` is at least the screen's height gives the scale (16x stays manual). The
// PC's hardware preset then caps it: Minimum / Low 1x, Medium 2x, High 4x, Ultra the table's top.
#pragma once
#include <algorithm>
#include <climits>
#include <iterator>

#include "gs_scale.h"
#include "hw_budget.h"

namespace autoscale {

constexpr int kIndex = gpuscale::kScaleCount;  // ui::Settings::resolution: the value after 16x (indices 0..6 keep their meaning)
constexpr int kUnknownLines = 1080;
struct Step { int lines, scale; };  // screens up to `lines` tall get `scale`
// THE TABLE (one line; test_auto_scale says which one it checks): 1080p 3x, 1440p 4x, 4K 6x, from 448 x scale >= lines.
// Under discussion (review 62r, to be decided with captures), 4x / 6x / 8x, every column of a 16:9 screen covered:
// {{288, 1}, {576, 2}, {864, 3}, {1152, 4}, {1728, 6}, {INT_MAX, 8}}
constexpr Step kTable[] = {{448, 1}, {896, 2}, {1344, 3}, {1792, 4}, {INT_MAX, 6}};
constexpr int kMaxScale = kTable[std::size(kTable) - 1].scale;

// The preset the PC's parts allow, whatever its screen (hw::Recommend with the largest screen).
inline hw::Preset Hardware(hw::HwProfile h) {
  h.screenH = 2160;
  return hw::Recommend(h).preset;
}
inline int CapFor(hw::Preset hardware) {
  switch (hardware) {
    case hw::Preset::Minimum:
    case hw::Preset::Low: return 1;
    case hw::Preset::Medium: return 2;
    case hw::Preset::High: return 4;
    default: return kMaxScale;
  }
}
// `outputHeight`: the screen's lines (<= 0 unknown). `featureLevel` as hw::HwProfile (110 = 11.0, 0 unknown).
inline int Scale(int outputHeight, int featureLevel, hw::Preset hardware) {
  if (featureLevel && featureLevel < 110) return 1;  // no Direct3D 11: the software renderer
  const int lines = outputHeight > 0 ? outputHeight : kUnknownLines;
  int want = kMaxScale;
  for (const Step& s : kTable)
    if (lines <= s.lines) {
      want = s.scale;
      break;
    }
  return std::min(want, CapFor(hardware));
}
// The setting's index for a listed scale.
inline int IndexOf(int scale) {
  for (int i = 0; i < gpuscale::kScaleCount; ++i)
    if (gpuscale::kScales[i] == scale) return i;
  return 0;
}

// hp2native.ini keeps `resolution` a real index (0..6), so that an older version reads a sensible value, and marks the automatic
// choice with `resolution_automatic` = that index + 1. A `resolution` changed by anything else (an older version, a hand edit)
// no longer matches the mark, and wins.
constexpr const wchar_t* kMarkKey = L"resolution_automatic";
inline int FromIni(int resolution, int mark) { return mark == resolution + 1 ? kIndex : resolution; }

}  // namespace autoscale
