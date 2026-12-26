// OOBE part 1: quick-profile selection, ini state and migration, resume step, installer language seed (no GUI).
#include "auto_scale.h"
#include "i18n.h"
#include "oobe_profile.h"
#include "tasks.h"
#include "minitest.h"

#include <windows.h>

#include <process.h>
#include <filesystem>
#include <fstream>

namespace {
struct DataRoot {
  std::filesystem::path dir = std::filesystem::path(HP2_TEST_DATA_DIR) / std::to_string(_getpid());
  ~DataRoot() {
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
  }
};
const DataRoot g_dataRoot;
launcher::Paths TestPaths() {
  launcher::Paths p;
  p.data = g_dataRoot.dir;
  p.dir = g_dataRoot.dir / "app";
  std::error_code ec;
  std::filesystem::create_directories(p.data, ec);
  std::filesystem::create_directories(p.dir, ec);
  return p;
}

std::vector<hw::HwProfile> Profiles() {
  using hw::kGiB;
  std::vector<hw::HwProfile> v;
  for (const int h : {768, 1080, 1440, 2160}) {
    hw::HwProfile a; a.screenH = h; v.push_back(a);                                       // nothing known
    hw::HwProfile g = a; g.vramDedicated = 8 * kGiB; g.physicalCores = 8; g.ramBytes = 16 * kGiB; v.push_back(g);  // strong
    hw::HwProfile i = a; i.vramDedicated = 512 * hw::kMiB; i.integrated = true; v.push_back(i);                  // GPU limit
    hw::HwProfile c = a; c.physicalCores = 2; v.push_back(c);                              // CPU limit
    hw::HwProfile r = a; r.ramBytes = 4 * kGiB; v.push_back(r);                            // RAM limit
    hw::HwProfile f = a; f.featureLevel = 100; v.push_back(f);                             // feature level
    hw::HwProfile w = a; w.softwareAdapter = true; v.push_back(w);
    hw::HwProfile m = a; m.vramDedicated = 3 * kGiB; m.physicalCores = 4; v.push_back(m);
  }
  return v;
}
}  // namespace

TEST(recommended_equals_hw_recommend_for_every_preset_and_limit) {
  bool seen[hw::kPresetCount] = {}, limits[5] = {};
  for (const hw::HwProfile& h : Profiles()) {
    const hw::Recommendation r = hw::Recommend(h);
    const oobe::ProfileCard c = oobe::Select(oobe::Profile::Recommended, h, 60.0);
    CHECK(c.preset == r.preset);
    const hw::PresetValues pv = hw::PresetFor(r.preset, h.screenH);
    CHECK_EQ(c.resolution, pv.resolution);
    CHECK_EQ(c.fps, pv.frameRate);
    CHECK_EQ(c.fxaa, pv.antialias);
    CHECK_EQ(c.aniso, pv.aniso);
    CHECK_EQ(c.sharpen, pv.sharpen);
    CHECK(c.textures == pv.pack);
    CHECK_EQ(c.aspect, 0);
    CHECK(c.vsync);
    seen[static_cast<int>(r.preset)] = true;
    limits[static_cast<int>(r.limit)] = true;
  }
  for (const bool s : seen) CHECK(s);
  for (const bool l : limits) CHECK(l);
}

TEST(other_profiles_never_exceed_the_hardware) {
  for (const hw::HwProfile& h : Profiles()) {
    const hw::Recommendation r = hw::Recommend(h);
    const hw::Preset ceiling = oobe::HardwareCeiling(h);
    for (const oobe::Profile p : {oobe::Profile::Balanced, oobe::Profile::Quality, oobe::Profile::LowEnd}) {
      const oobe::ProfileCard c = oobe::Select(p, h);
      CHECK(c.preset <= ceiling);
      CHECK(c.fps == 0 || c.fps == 1);
    }
    CHECK(oobe::Select(oobe::Profile::Balanced, h).preset <= r.preset);
    CHECK(oobe::Select(oobe::Profile::LowEnd, h).preset <= hw::Preset::Low || r.preset == hw::Preset::Minimum);
    CHECK(oobe::Select(oobe::Profile::LowEnd, h).preset <= r.preset);
    const hw::Preset q = oobe::Select(oobe::Profile::Quality, h).preset;
    CHECK(static_cast<int>(q) <= static_cast<int>(r.preset) + 1);
    CHECK(q >= r.preset);
    if (r.limit != hw::Limit::Screen) CHECK(q == r.preset);
  }
}

TEST(a_large_screen_with_a_strong_pc_reaches_one_level_up_only_when_the_screen_limited_it) {
  hw::HwProfile h; h.screenH = 768; h.vramDedicated = 8 * hw::kGiB; h.physicalCores = 8; h.ramBytes = 16 * hw::kGiB;
  CHECK(hw::Recommend(h).preset == hw::Preset::Medium);
  CHECK(oobe::Select(oobe::Profile::Quality, h).preset == hw::Preset::High);
  CHECK(oobe::Select(oobe::Profile::Balanced, h).preset == hw::Preset::Low);
  CHECK(oobe::Select(oobe::Profile::LowEnd, h).preset == hw::Preset::Low);
  h.screenH = 2160;
  CHECK(oobe::Select(oobe::Profile::Quality, h).preset == hw::Preset::Ultra);  // Ultra stays Ultra
}

TEST(120_fps_is_never_selected_and_allow120_follows_the_refresh) {
  for (const hw::HwProfile& h : Profiles())
    for (int p = 0; p < oobe::kProfileCount; ++p) CHECK(oobe::Select(static_cast<oobe::Profile>(p), h, 119.88).fps <= 1);
  CHECK(oobe::Allow120(119.88));
  CHECK(oobe::Allow120(239.76));
  CHECK(oobe::Allow120(119.9));
  CHECK(!oobe::Allow120(60.0));
  CHECK(!oobe::Allow120(144.0));
  CHECK(!oobe::Allow120(75.0));
  CHECK(!oobe::Allow120(0.0));
}

TEST(oobe_ini_round_trips_and_defaults) {
  const launcher::Paths p = TestPaths();
  launcher::Config d = launcher::LoadConfig(p);
  CHECK_EQ(d.oobe.version, 0);
  CHECK_EQ(d.oobe.completed, 0);
  CHECK_EQ(d.oobe.step, 0);
  launcher::Config c;
  c.oobe.version = 1; c.oobe.step = 3; c.oobe.completed = 0;
  launcher::SaveConfig(p, c);
  launcher::Config r = launcher::LoadConfig(p);
  CHECK_EQ(r.oobe.version, 1);
  CHECK_EQ(r.oobe.step, 3);
  CHECK_EQ(r.oobe.completed, 0);
  c.oobe.completed = oobe::kOobeVersion;
  launcher::SaveConfig(p, c);
  CHECK_EQ(launcher::LoadConfig(p).oobe.completed, oobe::kOobeVersion);
}

TEST(needs_oobe_matrix) {
  using oobe::NeedsOobe; using oobe::OobeState;
  OobeState fresh;
  CHECK(NeedsOobe(fresh, false, -1));                 // new install
  CHECK(!NeedsOobe(fresh, true, -1));                 // existing: valid disc
  CHECK(!NeedsOobe(fresh, false, 1));                 // existing: performance answered
  CHECK(!NeedsOobe(fresh, false, 0));
  OobeState m = fresh;
  CHECK(oobe::MigrateExisting(m, true, -1));
  CHECK_EQ(m.completed, oobe::kOobeVersion);
  CHECK(!oobe::MigrateExisting(m, true, -1));         // already migrated: unchanged
  OobeState fr = fresh;
  CHECK(!oobe::MigrateExisting(fr, false, -1));
  OobeState done; done.completed = oobe::kOobeVersion;
  CHECK(!NeedsOobe(done, false, -1));
  OobeState older; older.completed = oobe::kOobeVersion - 1;  // a bumped kOobeVersion re-shows only when completed is lower and non-zero
  if (older.completed > 0) CHECK(NeedsOobe(older, true, 1));
  OobeState newer; newer.completed = oobe::kOobeVersion + 1;  // a downgrade never re-shows
  CHECK(!NeedsOobe(newer, false, -1));
  OobeState mc = fresh; oobe::MarkCompleted(mc);
  CHECK(!NeedsOobe(mc, false, -1));
}

TEST(resume_step_is_clamped_and_version_scoped) {
  oobe::OobeState s;
  CHECK_EQ(oobe::ResumeStep(s), 0);                   // nothing saved
  s.version = oobe::kOobeVersion;
  for (int k = 0; k < oobe::kStepCount; ++k) { s.step = k; CHECK_EQ(oobe::ResumeStep(s), k); }
  s.step = 99; CHECK_EQ(oobe::ResumeStep(s), oobe::kStepCount - 1);
  s.step = -4; CHECK_EQ(oobe::ResumeStep(s), 0);
  s.version = oobe::kOobeVersion + 1; s.step = 3; CHECK_EQ(oobe::ResumeStep(s), 0);  // another version's step
}

TEST(language_seed_precedence_and_sources) {
  CHECK_EQ(oobe::LanguageFromInnoCode("spanish"), 1);
  CHECK_EQ(oobe::LanguageFromInnoCode("BrazilianPortuguese\r"), 2);
  CHECK_EQ(oobe::LanguageFromInnoCode("italian"), 5);
  CHECK_EQ(oobe::LanguageFromInnoCode("klingon"), -1);
  CHECK_EQ(oobe::ParseLanguageSeed("installed\r\nlanguage=german\r\n"), 4);
  CHECK_EQ(oobe::ParseLanguageSeed("installed\r\n"), -1);
  CHECK_EQ(oobe::ParseLanguageSeed(""), -1);
  CHECK_EQ(oobe::ResolveLanguage(3, 1, 0), 3);        // saved wins
  CHECK_EQ(oobe::ResolveLanguage(-1, 1, 0), 1);       // then the seed
  CHECK_EQ(oobe::ResolveLanguage(-1, -1, 4), 4);      // then Windows
  CHECK_EQ(oobe::ResolveLanguage(0, 2, 4), 0);        // English saved is still saved

  const launcher::Paths p = TestPaths();
  {
    std::ofstream f(p.dir / L"installed.flag", std::ios::binary);
    f << "installed\r\nlanguage=french\r\n";
  }
  CHECK_EQ(launcher::LoadConfig(p).oobe.languageSeed, 3);
  WritePrivateProfileStringW(L"oobe", L"language_seed", L"italian", (p.data / L"launcher.ini").wstring().c_str());  // the ini overrides the flag
  CHECK_EQ(launcher::LoadConfig(p).oobe.languageSeed, 5);
}

TEST(step_sequence_forward_and_back) {
  using namespace oobe;
  CHECK(kOobeControlsStepReady);                                    // part 3 flipped it: the defaults include Controls
  CHECK_EQ(NextStep(kLook, true), kControls);
  CHECK_EQ(PrevStep(kSummary, true), kControls);
  CHECK_EQ(NextStep(kLanguage, false, false), kDisc);               // no disc yet: the disc steps come next
  CHECK_EQ(NextStep(kLanguage, true, false), kProfile);             // a valid disc skips them
  CHECK_EQ(NextStep(kDisc, true, false), kProfile);
  CHECK_EQ(NextStep(kProfile, true, false), kLook);
  CHECK_EQ(NextStep(kLook, true, false), kSummary);                 // Controls skipped while not ready
  CHECK_EQ(NextStep(kLook, true, true), kControls);                 // ... and present once ready
  CHECK_EQ(NextStep(kControls, true, true), kSummary);
  CHECK_EQ(NextStep(kSummary, true, true), kSummary);               // the end stays
  CHECK_EQ(PrevStep(kSummary, true, false), kLook);
  CHECK_EQ(PrevStep(kSummary, true, true), kControls);
  CHECK_EQ(PrevStep(kControls, true, true), kLook);
  CHECK_EQ(PrevStep(kLook, true, false), kProfile);
  CHECK_EQ(PrevStep(kProfile, true, false), kLanguage);             // the disc steps are skipped going back too
  CHECK_EQ(PrevStep(kProfile, false, false), kDisc);
  CHECK_EQ(PrevStep(kDisc, false, false), kLanguage);
  CHECK_EQ(PrevStep(kLanguage, true, false), kLanguage);            // the start stays
  for (const bool disc : {false, true})                             // walking forward then back from any step never leaves the sequence
    for (const bool ctl : {false, true})
      for (int k = 0; k < kStepCount; ++k) {
        const Step n = NextStep(static_cast<Step>(k), disc, ctl);
        CHECK(n >= kLanguage && n < kStepCount);
        if (n != static_cast<Step>(k) && n != kControls) CHECK(PrevStep(n, disc, ctl) >= kLanguage);
      }
}

TEST(resume_target_follows_disc_and_controls) {
  using namespace oobe;
  OobeState s;
  CHECK_EQ(ResumeTarget(s, true, false), kLanguage);                // nothing saved
  s.version = kOobeVersion;
  s.step = kProfile;
  CHECK_EQ(ResumeTarget(s, true, false), kProfile);
  CHECK_EQ(ResumeTarget(s, false, false), kDisc);                   // the disc went missing: back to the disc steps
  s.step = kDisc;
  CHECK_EQ(ResumeTarget(s, true, false), kProfile);                 // the disc is there now: skip them
  CHECK_EQ(ResumeTarget(s, false, false), kDisc);
  s.step = kControls;
  CHECK_EQ(ResumeTarget(s, true, false), kSummary);                 // Controls not ready
  CHECK_EQ(ResumeTarget(s, true, true), kControls);
  s.step = kLanguage;
  CHECK_EQ(ResumeTarget(s, true, false), kLanguage);
}

TEST(oobe_under_way_is_never_migrated_and_effects_level_counts) {
  using namespace oobe;
  OobeState s;
  s.version = kOobeVersion;  // started, not finished
  CHECK(NeedsOobe(s, true, 0));                                     // a prepared disc or an answered question does not end it
  CHECK(!MigrateExisting(s, true, 0));
  CHECK_EQ(s.completed, 0);
  ProfileCard c;
  c.fxaa = 0; c.aniso = 0; c.sharpen = 0;
  CHECK_EQ(EffectsLevel(c), 0);
  c.fxaa = 1; CHECK_EQ(EffectsLevel(c), 1);
  c.aniso = 3; c.sharpen = 2; CHECK_EQ(EffectsLevel(c), 3);
}

TEST(controls_default_preset_follows_the_device) {
  using namespace oobe;
  CHECK(DefaultControlsPreset(true) == ControlsPreset::Classic);    // a controller found: the PS2 layout
  CHECK(DefaultControlsPreset(false) == ControlsPreset::Keyboard);  // none: the keyboard's Default
  CHECK_EQ(kControlsPresetCount, 4);
}

TEST(controls_preset_maps_to_config_keys) {
  using namespace oobe;
  ctl::Config c;
  c.padLayout = ctl::kPadCustom;
  c.keyLayout = ctl::kKeyCustom;
  ApplyControlsPreset(c, ControlsPreset::Classic);
  CHECK_EQ(c.padLayout, ctl::kClassic);
  CHECK_EQ(c.keyLayout, ctl::kKeyCustom);                           // the keyboard is not touched by a controller card
  ApplyControlsPreset(c, ControlsPreset::Modern);
  CHECK_EQ(c.padLayout, ctl::kModern);
  CHECK_EQ(c.modernContextSwitch, 1);
  ApplyControlsPreset(c, ControlsPreset::Keyboard);
  CHECK_EQ(c.keyLayout, ctl::kKeyDefault);
  CHECK_EQ(c.padLayout, ctl::kClassic);                             // a pad plugged in later starts from the PS2 layout
  c.padLayout = ctl::kModern;
  c.keyLayout = ctl::kKeyCustom;
  ApplyControlsPreset(c, ControlsPreset::Custom);                   // Custom changes nothing: the Controls page edits the bindings
  CHECK_EQ(c.padLayout, ctl::kModern);
  CHECK_EQ(c.keyLayout, ctl::kKeyCustom);
  CHECK(LayoutOf(ControlsPreset::Custom) == nullptr);
  CHECK(LayoutOf(ControlsPreset::Modern) == &ctl::ModernPad());
}

TEST(controls_preset_round_trips_through_the_controls_save_path) {
  using namespace oobe;
  const launcher::Paths p = TestPaths();
  const std::wstring ini = (p.data / L"hp2native-controls.ini").wstring();  // (ctl::Save is the call the Controls page and the step make)
  const ControlsPreset all[] = {ControlsPreset::Classic, ControlsPreset::Modern, ControlsPreset::Keyboard, ControlsPreset::Custom};
  const int pad[] = {ctl::kClassic, ctl::kModern, ctl::kClassic, ctl::kClassic};  // (Custom keeps what the previous card left)
  const int key[] = {ctl::kKeyDefault, ctl::kKeyDefault, ctl::kKeyDefault, ctl::kKeyDefault};
  ctl::Config c;
  for (int i = 0; i < kControlsPresetCount; ++i) {
    ApplyControlsPreset(c, all[i]);
    ctl::Save(ini, c);
    const ctl::Config back = ctl::Load(ini);
    CHECK_EQ(back.padLayout, pad[i]);
    CHECK_EQ(back.keyLayout, key[i]);
    CHECK_EQ(back.modernContextSwitch, c.modernContextSwitch);
    CHECK_EQ(back.modernMenuConfirm, c.modernMenuConfirm);
  }
}

TEST(controls_skip_applies_the_device_default_unless_one_was_picked) {
  using namespace oobe;
  CHECK(ControlsOnSkip(false, ControlsPreset::Modern, true) == ControlsPreset::Classic);    // nothing picked: the default for a pad
  CHECK(ControlsOnSkip(false, ControlsPreset::Modern, false) == ControlsPreset::Keyboard);  // ... and for none
  CHECK(ControlsOnSkip(true, ControlsPreset::Modern, true) == ControlsPreset::Modern);      // a pick stays
  CHECK(ControlsOnSkip(true, ControlsPreset::Custom, false) == ControlsPreset::Custom);
}

TEST(controls_test_press_lights_the_actions_bound_to_it) {
  using namespace oobe;
  const std::uint32_t rt = 1u << ctl::kRT, a = 1u << ctl::kA;
  CHECK_EQ(ActionsForSources(ctl::ModernPad(), rt), 1u << ctl::kAccelerate);                // Modern: RT accelerates
  CHECK_EQ(ActionsForSources(ctl::ModernPad(), a), 1u << ctl::kAccelerate);                 // ... and so does A (its second binding)
  CHECK_EQ(ActionsForSources(ctl::ClassicPad(), rt), 1u << ctl::kShiftUp);                  // Classic: RT is R2 (shift up), not a labelled action
  CHECK_EQ(ActionsForSources(ctl::ClassicPad(), a), 1u << ctl::kAccelerate);
  CHECK_EQ(ActionsForSources(ctl::ClassicPad(), 0u), 0u);                                   // nothing held: nothing lit
  CHECK_EQ(ActionsForKey(ctl::DefaultKeys(), 'Z'), 1u << ctl::kAccelerate);
  CHECK_EQ(ActionsForKey(ctl::DefaultKeys(), VK_RETURN), 1u << ctl::kPause);
  CHECK_EQ(ActionsForKey(ctl::DefaultKeys(), 0), 0u);
  for (const int act : kDiagramActions) CHECK(ctl::ModernPad().pad[act][0] != ctl::kNone);  // every labelled action has a button on the cards
}

TEST(skipping_without_a_disc_leaves_the_setup_to_be_finished) {
  oobe::OobeState s;
  oobe::Restart(s);
  oobe::Finish(s, false);
  CHECK(s.completed == 0);
  CHECK(oobe::NeedsOobe(s, false, 0));
  CHECK(oobe::ResumeTarget(s, false) == oobe::kDisc);
  oobe::Finish(s, true);
  CHECK(!oobe::NeedsOobe(s, true, 0));
}

TEST(automatic_resolution_is_the_default_of_a_fresh_install_only) {
  oobe::OobeState s;
  CHECK(oobe::IsFreshInstall(true, s));
  CHECK(oobe::IsFreshInstall(false, s));  // a setup under way, not finished
  CHECK(oobe::MigrateExisting(s, true, -1));
  CHECK(!oobe::IsFreshInstall(false, s));  // an existing install
  CHECK(oobe::IsFreshInstall(true, s));    // no hp2native.ini at all
}

TEST(launcher_profiles_keep_automatic_resolution) {
  const launcher::Paths p = TestPaths();
  const std::wstring ini = (p.data / L"launcher.ini").wstring();
  hw::HwProfile strong;
  strong.vramDedicated = 8 * hw::kGiB;
  strong.physicalCores = 8;
  strong.ramBytes = 16 * hw::kGiB;
  ui::SetAutoHardware(strong);
  ui::SetOutputHeight(1440);  // table 3x / 4x / 6x: 4x, index 3
  profiles::Values v;
  v.set.resolution = autoscale::kIndex;
  launcher::StoreProfile(p, profiles::Kind::Enhanced, v);
  CHECK_EQ(static_cast<int>(GetPrivateProfileIntW(L"profile_enhanced", L"resolution", -1, ini.c_str())), 3);
  CHECK_EQ(static_cast<int>(GetPrivateProfileIntW(L"profile_enhanced", L"resolution_automatic", -1, ini.c_str())), 4);
  profiles::Values back;
  REQUIRE(launcher::ReadStoredProfile(p, profiles::Kind::Enhanced, back));
  CHECK_EQ(back.set.resolution, autoscale::kIndex);
  v.set.resolution = 4;
  launcher::StoreProfile(p, profiles::Kind::Enhanced, v);
  REQUIRE(launcher::ReadStoredProfile(p, profiles::Kind::Enhanced, back));
  CHECK_EQ(back.set.resolution, 4);
  CHECK_EQ(static_cast<int>(GetPrivateProfileIntW(L"profile_enhanced", L"resolution_automatic", -1, ini.c_str())), -1);
  ui::SetOutputHeight(0);
}

MINITEST_MAIN()
