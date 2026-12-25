// First run of a standalone game (no settings in hp2native.ini yet, so no launcher preset): the hardware's recommended preset is
// applied once, so a weak PC does not start at 4x / aniso 16x / pack on. Pure decision; main.cpp writes the values.
// Same rule as the launcher's ApplyRecommended: a PC limited only by its screen keeps the defaults (the resolution follows the
// screen); a PC limited by its hardware gets the whole preset.
#pragma once

#include "auto_scale.h"
#include "hw_budget.h"

namespace firstrun {

struct Plan {
  bool apply = false;        // write the plan before the first settings Load
  bool wholePreset = false;  // every preset option (else only the resolution)
  hw::Preset preset = hw::Preset::High;
  hw::PresetValues values{};
  int resolution = autoscale::kIndex;  // a fresh install renders at Automatic, not at values.resolution (auto_scale.h)
};

inline Plan Decide(bool iniHasSettings, const hw::HwProfile& profile) {
  Plan p;
  if (iniHasSettings) return p;  // settings exist: unchanged
  const hw::Recommendation rec = hw::Recommend(profile);
  p.apply = true;
  p.wholePreset = rec.limit != hw::Limit::Screen;
  p.preset = rec.preset;
  p.values = hw::PresetFor(rec.preset, profile.screenH);
  return p;
}

}  // namespace firstrun
