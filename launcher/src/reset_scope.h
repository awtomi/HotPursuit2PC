// "Reset to Defaults" puts back only the rows of the page it is on (Display or Performance). The language, sound, controls and
// everything else stay. Pure: tested without the launcher.
#pragma once
#include "auto_scale.h"
#include "hw_budget.h"
#include "overlay.h"

namespace resetscope {

enum class Page { Display, Performance };

// `rec`: what suits this PC. A PC limited by its hardware gets the preset's values for the page's rows; one limited only by its
// screen gets the defaults with the resolution that follows the screen (the rule of a new installation).
inline ui::Settings Reset(ui::Settings now, Page page, const hw::Recommendation& rec, int screenH) {
  const ui::Settings def;
  const hw::PresetValues v = hw::PresetFor(rec.preset, screenH);
  const bool limited = rec.limit != hw::Limit::Screen;
  if (page == Page::Performance) {
    now.renderer = def.renderer;
    if (now.resolution != autoscale::kIndex) now.resolution = v.resolution;  // (automatic already follows this PC)
    now.frameRate = limited ? v.frameRate : def.frameRate;
    now.vsync = def.vsync;
    now.antialias = limited ? v.antialias : def.antialias;
    now.aniso = limited ? v.aniso : def.aniso;
  } else {
    now.aspect = def.aspect;
    now.fullscreen = def.fullscreen;
    now.monitor = def.monitor;
    now.filter = def.filter;
    now.sharpen = limited ? v.sharpen : def.sharpen;
    now.scanlines = def.scanlines;
    now.sideBars = def.sideBars;
    now.hudEdges = def.hudEdges;
    now.letterboxWide = def.letterboxWide;
  }
  return now;
}

}  // namespace resetscope
