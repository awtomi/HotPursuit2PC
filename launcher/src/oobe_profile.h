// First-run experience (OOBE), pure logic: the quick-profile cards derived from hw::Recommend, the persisted state's rules
// (when to show it, migration of existing installs, resume step) and the installer's language seed. No UI, no windows, no files.
#pragma once
#include <algorithm>
#include <cmath>
#include <string>

#include "hw_budget.h"
#include "pacing.h"

namespace oobe {

// ---- steps and state ----
constexpr int kOobeVersion = 1;
enum Step { kLanguage = 0, kDisc, kProfile, kLook, kControls, kSummary, kStepCount };

struct OobeState {
  int version = 0;       // [oobe] version: the OOBE version the saved step belongs to (0: none saved)
  int step = 0;          // [oobe] step: the step the player reached
  int completed = 0;     // [oobe] completed: the OOBE version the player finished or skipped (0 never)
  int languageSeed = -1; // i18n index from the installer ([oobe] language_seed or installed.flag), -1 none; read only
};

// Existing installs (a disc already prepared, or the old first-start prompt answered) are never nagged: they count as completed.
inline bool IsExistingInstall(bool hasValidDisc, int performanceSetting) { return hasValidDisc || performanceSetting != -1; }
// (An OOBE already under way, version != 0, is never migrated: its own progress -- a prepared disc, an answered effects question --
// would otherwise make it look like an existing install after a restart.)
inline bool NeedsOobe(const OobeState& s, bool hasValidDisc, int performanceSetting) {
  if (s.completed >= kOobeVersion) return false;           // done (a newer OOBE shows only when kOobeVersion > completed)
  if (s.completed == 0 && s.version == 0 && IsExistingInstall(hasValidDisc, performanceSetting)) return false;  // migrated silently
  return true;
}
// Applies the silent migration: returns true when `s` changed (the caller saves it).
inline bool MigrateExisting(OobeState& s, bool hasValidDisc, int performanceSetting) {
  if (s.completed == 0 && s.version == 0 && IsExistingInstall(hasValidDisc, performanceSetting)) { s.completed = kOobeVersion; s.version = kOobeVersion; s.step = 0; return true; }
  return false;
}
inline void MarkCompleted(OobeState& s) { s.completed = kOobeVersion; s.version = kOobeVersion; s.step = 0; }
inline void Restart(OobeState& s) { s.version = kOobeVersion; s.step = 0; }  // "run again" from Settings (completed stays)
// Where to resume: step 0 when nothing (or another OOBE version's step) was saved, else the saved step clamped to the range.
inline int ResumeStep(const OobeState& s) { return s.version != kOobeVersion ? 0 : std::clamp(s.step, 0, static_cast<int>(kStepCount) - 1); }

// ---- step sequencing (pure; the launcher maps its wizard screens onto these) ----
// The Controls step belongs to OOBE part 3: it sits in the sequence but is skipped while this is false. Part 3 sets it true and
// paints the step (main.cpp, PaintWizard, Step::Controls); nothing else in the sequence changes.
constexpr bool kOobeControlsStepReady = false;

// The step after `s`. The Disc step (copy, check, prepare) is skipped when the disc is already valid.
inline Step NextStep(Step s, bool discValid, bool controlsReady = kOobeControlsStepReady) {
  switch (s) {
    case kLanguage: return discValid ? kProfile : kDisc;
    case kDisc: return kProfile;
    case kProfile: return kLook;
    case kLook: return controlsReady ? kControls : kSummary;
    case kControls: return kSummary;
    default: return kSummary;  // the last step stays
  }
}
// The step before `s` (the first stays).
inline Step PrevStep(Step s, bool discValid, bool controlsReady = kOobeControlsStepReady) {
  switch (s) {
    case kSummary: return controlsReady ? kControls : kLook;
    case kControls: return kLook;
    case kLook: return kProfile;
    case kProfile: return discValid ? kLanguage : kDisc;
    default: return kLanguage;
  }
}
// Where a restarted OOBE continues: the saved step, but the disc steps only while the disc is not valid, and never past the disc
// without one; a saved Controls step with Controls not ready goes to the Summary.
inline Step ResumeTarget(const OobeState& s, bool discValid, bool controlsReady = kOobeControlsStepReady) {
  Step st = static_cast<Step>(ResumeStep(s));
  if (st == kControls && !controlsReady) st = kSummary;
  if (st == kDisc && discValid) st = kProfile;
  if (st > kDisc && !discValid) st = kDisc;
  return st;
}

// ---- installer language seed (Inno language code -> i18n index: English, Espanol, Portugues (Brasil), Francais, Deutsch, Italiano) ----
inline int LanguageFromInnoCode(const std::string& code) {
  std::string c;
  for (const char ch : code) if (ch > ' ') c.push_back(static_cast<char>(ch >= 'A' && ch <= 'Z' ? ch - 'A' + 'a' : ch));
  if (c == "english") return 0;
  if (c == "spanish") return 1;
  if (c == "brazilianportuguese") return 2;
  if (c == "french") return 3;
  if (c == "german") return 4;
  if (c == "italian") return 5;
  if (c.size() == 1 && c[0] >= '0' && c[0] <= '5') return c[0] - '0';  // already an index
  return -1;
}
// installed.flag's text ("installed", then "language=<code>"); -1 when absent or unknown.
inline int ParseLanguageSeed(const std::string& flagText) {
  std::size_t pos = 0;
  while (pos < flagText.size()) {
    std::size_t end = flagText.find('\n', pos);
    if (end == std::string::npos) end = flagText.size();
    const std::string line = flagText.substr(pos, end - pos);
    if (line.compare(0, 9, "language=") == 0) return LanguageFromInnoCode(line.substr(9));
    pos = end + 1;
  }
  return -1;
}
// The saved language wins, then the installer's seed, then Windows' display language.
inline int ResolveLanguage(int saved, int seed, int detected) { return saved >= 0 ? saved : seed >= 0 ? seed : detected; }

// ---- quick profiles ----
enum class Profile { Recommended, Balanced, Quality, LowEnd };
constexpr int kProfileCount = 4;

struct ProfileCard {
  Profile id = Profile::Recommended;
  hw::Preset preset = hw::Preset::High;  // the preset level the card is made from
  hw::PresetValues values{};             // resolution step, frame rate (0 30 / 1 60), FXAA, anisotropic, sharpen, pack, mip skip, budgets
  int resolution = 0;   // ui::Settings::resolution index
  int fps = 1;          // 0 30, 1 60 (never 120)
  int aspect = 0;       // 0 = 16:9 (ui::Settings::aspect)
  bool vsync = true;
  bool textures = true; // texture pack replacements / upscaler on
  int fxaa = 0, aniso = 0, sharpen = 0;
};

// How many of the three picture effects (edge smoothing, anisotropic filtering, sharpening) a card turns on: 0 none .. 3 all.
inline int EffectsLevel(const ProfileCard& c) { return (c.fxaa > 0 ? 1 : 0) + (c.aniso > 0 ? 1 : 0) + (c.sharpen > 0 ? 1 : 0); }

// 120 fps (experimental) only on a display whose refresh is an integer multiple of 119.88 Hz (pacing::SyncIntervalFor). Never auto-selected.
inline bool Allow120(double refreshHz) { return pacing::SyncIntervalFor(refreshHz, 119.88) != 0; }

// The highest preset the hardware (GPU, CPU, RAM, feature level) allows, whatever the screen: Recommend with an unbounded screen.
inline hw::Preset HardwareCeiling(hw::HwProfile h) { h.screenH = 2160; return hw::Recommend(h).preset; }

inline hw::Preset Shift(hw::Preset p, int d) { return static_cast<hw::Preset>(std::clamp(static_cast<int>(p) + d, 0, hw::kPresetCount - 1)); }

// The preset behind a profile. Recommended is hw::Recommend's. Balanced one level below it (Minimum stays). LowEnd never above Low.
// Quality one above it, but never above what the hardware allows (Limit): when a GPU / CPU / RAM / feature-level limit set the
// recommendation, Quality is the recommendation itself.
inline hw::Preset PresetOf(Profile p, const hw::HwProfile& h) {
  const hw::Recommendation r = hw::Recommend(h);
  switch (p) {
    case Profile::Recommended: return r.preset;
    case Profile::Balanced: return Shift(r.preset, -1);
    case Profile::LowEnd: return std::min(r.preset, hw::Preset::Low);
    case Profile::Quality: {
      if (r.limit != hw::Limit::Screen) return r.preset;
      return std::min(Shift(r.preset, +1), HardwareCeiling(h));
    }
  }
  return r.preset;
}

// The card for a profile. refreshHz is accepted so the UI can pair it with Allow120; the card itself is 30/60 only.
inline ProfileCard Select(Profile p, const hw::HwProfile& h, double refreshHz = 60.0) {
  (void)refreshHz;
  ProfileCard c;
  c.id = p;
  c.preset = PresetOf(p, h);
  c.values = hw::PresetFor(c.preset, h.screenH);
  c.resolution = c.values.resolution;
  c.fps = std::clamp(c.values.frameRate, 0, 1);
  c.aspect = 0;
  c.vsync = true;
  c.textures = c.values.pack;
  c.fxaa = c.values.antialias;
  c.aniso = c.values.aniso;
  c.sharpen = c.values.sharpen;
  return c;
}

}  // namespace oobe
