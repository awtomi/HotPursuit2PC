// launcher.ini -> hp2-texup's command line: the Hardware Usage chain of the HD generation (no GUI, no process started).
#include "hd_estimate.h"
#include "hd_gen_usage.h"
#include "i18n.h"
#include "tasks.h"
#include "ui_scale.h"
#include "minitest.h"

#include <windows.h>

#include <process.h>
#include <chrono>
#include <filesystem>
#include <fstream>

namespace {
// This process's own data folder in the build tree (per pid: parallel ctest runs never share files); removed when the process ends.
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
  std::error_code ec;
  std::filesystem::create_directories(p.data, ec);
  return p;
}
}  // namespace

TEST(launcher_ini_round_trips_every_preset_and_reaches_the_command_line) {
  const launcher::Paths p = TestPaths();
  const wchar_t* const want[] = {L"--usage maximum --threads 14", L"--usage high --threads 12", L"--usage balanced --threads 9",
                                 L"--usage moderate --threads 7", L"--usage low --threads 4", L"--usage background --threads 2"};
  for (int u = 0; u < hw::kGenUsageCount; ++u) {
    launcher::Config c;
    c.hdGenUsage = u;
    launcher::SaveConfig(p, c);
    CHECK_EQ(launcher::LoadConfig(p).hdGenUsage, u);
    std::wstring problem;
    const std::wstring args = launcher::HdGenUsageArgs(p, 16, &problem);  // 16 logical processors
    CHECK(args == want[u]);
    CHECK(problem.empty());
  }
}

TEST(an_unknown_value_is_reported_and_never_silently_changes_the_args) {
  const launcher::Paths p = TestPaths();
  launcher::SaveConfig(p, launcher::Config{});
  WritePrivateProfileStringW(L"textures", L"hd_gen_usage", L"turbo", (p.data / L"launcher.ini").c_str());
  std::wstring problem;
  const std::wstring args = launcher::HdGenUsageArgs(p, 16, &problem);
  CHECK(!problem.empty());  // the error goes to texup.log
  CHECK(args == L"--usage balanced --threads 9");
  // a fresh install (no value at all) is Balanced without an error
  WritePrivateProfileStringW(L"textures", L"hd_gen_usage", nullptr, (p.data / L"launcher.ini").c_str());
  problem.clear();
  CHECK(launcher::HdGenUsageArgs(p, 16, &problem) == L"--usage balanced --threads 9");
  CHECK(problem.empty());
}

TEST(interface_scale_persists_clamps_and_snaps_to_a_step) {
  const launcher::Paths p = TestPaths();
  CHECK_EQ(launcher::Config{}.uiScale, 100);
  CHECK_EQ(launcher::Config{}.cinematic, 1);
  for (const int pct : {75, 90, 100, 110, 125, 150}) {
    launcher::Config c;
    c.uiScale = pct;
    launcher::SaveConfig(p, c);
    CHECK_EQ(launcher::LoadConfig(p).uiScale, pct);
  }
  const auto load = [&](const wchar_t* v) {
    WritePrivateProfileStringW(L"launcher", L"ui_scale", v, (p.data / L"launcher.ini").c_str());
    return launcher::LoadConfig(p).uiScale;
  };
  CHECK_EQ(load(L"10"), 75);    // below the range
  CHECK_EQ(load(L"300"), 150);  // above it
  CHECK_EQ(load(L"-5"), 75);
  CHECK_EQ(load(L"118"), 125);  // between steps: the nearest
  CHECK_EQ(load(L"95"), 90);    // a tie goes to the smaller step
  CHECK_EQ(load(L"junk"), 75);  // unreadable text reads as 0, then clamps
  WritePrivateProfileStringW(L"launcher", L"ui_scale", nullptr, (p.data / L"launcher.ini").c_str());
  CHECK_EQ(launcher::LoadConfig(p).uiScale, 100);  // a fresh install
  // Cinematic Background: on by default, off persists
  launcher::Config c;
  c.cinematic = 0;
  launcher::SaveConfig(p, c);
  CHECK_EQ(launcher::LoadConfig(p).cinematic, 0);
  WritePrivateProfileStringW(L"launcher", L"cinematic", nullptr, (p.data / L"launcher.ini").c_str());
  CHECK_EQ(launcher::LoadConfig(p).cinematic, 1);
}

TEST(scale_steps_layout_and_scroll_limits) {
  CHECK_EQ(uiscale::IndexOf(100), 2);
  CHECK_EQ(uiscale::IndexOf(7), 0);
  CHECK_EQ(uiscale::IndexOf(999), uiscale::kStepCount - 1);
  CHECK(uiscale::Factor(150) == 1.5f && uiscale::Factor(75) == 0.75f);
  CHECK(!uiscale::StackColumns(924.0f, 924.0f, 1.0f));  // two columns at 100% and below
  CHECK(!uiscale::StackColumns(924.0f, 924.0f, 0.75f));
  CHECK(uiscale::StackColumns(924.0f, 924.0f, 1.1f));   // stacked from 110%
  CHECK(uiscale::MaxScroll(500.0f, 500.0f) == 0.0f);
  CHECK(uiscale::MaxScroll(505.0f, 500.0f) == 0.0f);    // a few pixels over: no scrollbar
  CHECK(uiscale::MaxScroll(800.0f, 500.0f) == 300.0f);
  CHECK(uiscale::ClampScroll(-4.0f, 800.0f, 500.0f) == 0.0f);
  CHECK(uiscale::ClampScroll(999.0f, 800.0f, 500.0f) == 300.0f);
}

TEST(estimate_grows_with_pixels_and_scale_native_beats_d3d12_and_presets_slow_it) {
  const std::uint64_t px = 40000000;  // input pixels still to make
  for (int u = 0; u < 6; ++u) {
    CHECK(hdest::Seconds(px, 4, u, true) < hdest::Seconds(px, 4, u, false));  // native Vulkan beats the Direct3D 12 layer
    CHECK(hdest::Seconds(px, 4, u, true) < hdest::Seconds(px * 2, 4, u, true));
    CHECK(hdest::Seconds(px, 2, u, false) < hdest::Seconds(px, 4, u, false));
    CHECK(hdest::Seconds(px, 4, u, false) < hdest::Seconds(px, 8, u, false));
    if (u > 0) CHECK(hdest::Seconds(px, 4, u - 1, true) < hdest::Seconds(px, 4, u, true));  // Maximum is fastest, Background slowest
  }
  // the measured anchor: 9.5 output Mpx/s at Maximum on the native device (one input Mpx at 4x is 16 output Mpx)
  CHECK(std::fabs(hdest::Seconds(1000000, 4, 0, true) - 16.0 / 9.5) < 1e-6);
  CHECK(std::fabs(hdest::Seconds(1000000, 4, 0, false) - 16.0 / 0.55) < 1e-6);
  CHECK(hdest::Seconds(0, 4, 2, true) == 0.0);
  // which device "auto" resolves to
  CHECK(hdest::UsesNative(true, false, L""));                       // Fast: always native
  CHECK(hdest::UsesNative(false, true, L""));                       // auto, a native discrete GPU, nothing stored
  CHECK(hdest::UsesNative(false, true, L"pc|gpu|1=good\n"));
  CHECK(!hdest::UsesNative(false, true, L"pc|gpu|1=bad:black output\n"));  // a failed probe was stored
  CHECK(!hdest::UsesNative(false, false, L""));                     // no native discrete GPU: the Safe device
  CHECK(hdest::UsesNative(true, true, L"pc|gpu|1=bad:x\n"));        // an explicit Fast ignores the verdict
}

TEST(estimate_text_formats_minutes_hours_and_a_name_parser_reads_the_dump_names) {
  i18n::Set(i18n::kEnglish);
  CHECK(hdest::FormatTime(0.0) == L"Less than 1 min");
  CHECK(hdest::FormatTime(59.0) == L"Less than 1 min");
  CHECK(hdest::FormatTime(60.0) == L"About 1 min");
  CHECK(hdest::FormatTime(12.0 * 60) == L"About 12 min");
  CHECK(hdest::FormatTime(59.0 * 60) == L"About 59 min");
  CHECK(hdest::FormatTime(80.0 * 60) == L"1 h 20 min");
  CHECK(hdest::FormatTime(3.0 * 3600 + 2.0 * 60) == L"3 h 0 min");  // hours round to 5 minutes
  CHECK(hdest::Estimate(12.0 * 60) == L"Estimated time: About 12 min");
  i18n::Set(i18n::kSpanish);
  CHECK(hdest::Estimate(12.0 * 60) == L"Tiempo estimado: Unos 12 min");
  CHECK(hdest::FormatTime(5.0) == L"Menos de 1 min");
  i18n::Set(i18n::kEnglish);
  unsigned w = 0, h = 0;
  CHECK(hdest::ParseDumpSize(L"0123abcd-512x256.png", w, h) && w == 512 && h == 256);
  CHECK(!hdest::ParseDumpSize(L"manifest.ini", w, h));
  CHECK(!hdest::ParseDumpSize(L"0123abcd-0x256.png", w, h));
  CHECK(!hdest::ParseDumpSize(L"0123abcd-512x256.png.part", w, h));
  CHECK(!hdest::ParseDumpSize(L"0123abcd-x256xx.png", w, h));      // a digit is required after '-' and after 'x'
  CHECK(!hdest::ParseDumpSize(L"0123abcd-512x.png.png", w, h));
  CHECK(!hdest::ParseDumpSize(L"0123abcd-70000x256.png", w, h));   // over 65536
  CHECK(hdest::ParseDumpSize(L"0123abcd-65536x1.png", w, h) && w == 65536 && h == 1);
  CHECK(hdest::FormatTime(std::nan("")) == L"Less than 1 min");
  CHECK(hdest::FormatTime(-5.0) == L"Less than 1 min");
  CHECK(hdest::Seconds(1000, 0, 0, true) == 0.0);                  // a zero/negative scale never divides or overflows
  CHECK(hdest::Seconds(1000, -2, 0, true) == 0.0);
}

TEST(pending_pixels_count_only_what_is_not_made_yet) {
  namespace fs = std::filesystem;
  const fs::path root = g_dataRoot.dir / L"pending";
  std::error_code ec;
  fs::remove_all(root, ec);
  fs::create_directories(root / L"disc", ec);
  fs::create_directories(root / L"replace", ec);
  const auto touch = [](const fs::path& f) {
    if (std::FILE* x = _wfopen(f.c_str(), L"wb")) std::fclose(x);
  };
  touch(root / L"disc" / L"aaaa-100x100.png");
  touch(root / L"disc" / L"bbbb-200x50.png");
  touch(root / L"disc" / L"notes.txt");
  touch(root / L"replace" / L"aaaa-100x100.png");  // made already
  CHECK_EQ(hdest::PendingInputPixels(root / L"disc", root / L"replace", false), 10000u);
  CHECK_EQ(hdest::PendingInputPixels(root / L"disc", root / L"replace", true), 20000u);  // a new scale: everything again
  CHECK_EQ(hdest::PendingInputPixels(root / L"missing", root / L"replace", false), 0u);
  fs::remove_all(root, ec);
}

TEST(every_new_launcher_string_has_all_six_languages_and_plurals_differ) {
  const wchar_t* const keys[] = {
      L"Interface Scale",
      L"Scales the launcher's text, buttons and spacing inside the window (75% to 150%). Larger values render sharper, bigger text; smaller values fit more options on screen.",
      L"Reduce animations and effects",
      L"Turns off the launcher's background motion, zoom effects and translucency for snappier menus on slow PCs. Applies to the launcher only. Game animations and the 120 FPS mode are set separately in F1 (System).",
      L"Applies to the launcher only. Game animations and the 120 FPS mode are set separately in F1 (System).",
      L"Reduce in-game animations",
      L"Also makes the experimental 120 FPS mode run at 60.",
      L"Cinematic Background",
      L"A slow, looping camera movement over the background pictures, with a dark vignette that keeps the text easy to read. Off keeps the picture still. Not used while Reduce animations and effects is on.",
      L"Estimated time: {0}",
      L"About {0} min",
      L"Less than 1 min",
      L"2x: fast build for 720p/1080p screens and 2-4 GB VRAM. 4x (recommended): best balance of sharp text, HUD and car detail for 1080p/1440p (6+ GB VRAM). 8x: ultra detail for 4K screens and 10+ GB VRAM, with longer build time."};
  for (const wchar_t* k : keys) {
    for (int lang = i18n::kSpanish; lang < i18n::kLangCount; ++lang) {
      i18n::Set(lang);
      CHECK(std::wstring(i18n::T(k)) != k);  // translated, not the English key
    }
  }
  for (int lang = i18n::kEnglish; lang < i18n::kLangCount; ++lang) {  // placeholders survive translation
    i18n::Set(lang);
    CHECK(std::wstring(i18n::T(L"Estimated time: {0}")).find(L"{0}") != std::wstring::npos);
    CHECK(std::wstring(i18n::T(L"About {0} min")).find(L"{0}") != std::wstring::npos);
  }
  // singular and plural wording of the thread line differ in every language
  for (int lang = i18n::kEnglish; lang < i18n::kLangCount; ++lang) {
    i18n::Set(lang);
    const wchar_t* const one = L"Uses 1 CPU thread and up to {1} of video memory per batch";
    const wchar_t* const many = L"Uses {0} CPU threads and up to {1} of video memory per batch";
    const std::wstring a = i18n::Plural(1, one, many, {L"1", L"2 GB"}), b = i18n::Plural(4, one, many, {L"4", L"2 GB"});
    CHECK(a != b);
    CHECK(b.find(L"4") != std::wstring::npos);
  }
  i18n::Set(i18n::kEnglish);
}

namespace {
std::wstring IniRead(const launcher::Paths& p, const wchar_t* key) {
  wchar_t b[64] = {};
  GetPrivateProfileStringW(L"textures", key, L"", b, 64, (p.data / L"launcher.ini").c_str());
  return b;
}
void IniWrite(const launcher::Paths& p, const wchar_t* key, const wchar_t* v) {
  WritePrivateProfileStringW(L"textures", key, v, (p.data / L"launcher.ini").c_str());
}
}  // namespace

TEST(upscaler_settings_round_trip_default_to_all_x4plus_and_write_the_legacy_key) {
  launcher::Paths p = TestPaths();
  launcher::SaveConfig(p, launcher::Config{});
  launcher::Config d = launcher::LoadConfig(p);
  CHECK_EQ(d.upscaleTarget, 1);  // all
  CHECK(d.upscalerAll == "realesrgan-x4plus" && d.upscalerUi == "realesrgan-x4plus" && d.upscalerWorld == "realesrgan-x4plus");
  CHECK_EQ(d.hdUpscaler, 0);  // derived: standard
  CHECK(IniRead(p, L"upscale_target") == L"all");
  CHECK(IniRead(p, L"hd_upscaler") == L"standard");
  for (int t = 0; t < upscalers::kTargetCount; ++t) {
    launcher::Config c;
    c.upscaleTarget = t;
    c.upscalerAll = "nomos8ksc";
    c.upscalerUi = "builtin";
    c.upscalerWorld = "auto";
    launcher::SaveConfig(p, c);
    const launcher::Config r = launcher::LoadConfig(p);
    CHECK_EQ(r.upscaleTarget, t);
    CHECK(r.upscalerAll == "nomos8ksc" && r.upscalerUi == "builtin" && r.upscalerWorld == "auto");
  }
  {  // the legacy word kept for one release: world = auto -> balanced (custom / world), ui-only -> standard, off -> lanczos, all nomos -> nomos
    launcher::Config c;
    c.upscalerAll = "nomos8ksc";
    c.upscalerWorld = "auto";
    c.upscaleTarget = 1;
    launcher::SaveConfig(p, c);
    CHECK(IniRead(p, L"hd_upscaler") == L"nomos");
    c.upscaleTarget = 4;
    launcher::SaveConfig(p, c);
    CHECK(IniRead(p, L"hd_upscaler") == L"balanced");
    c.upscaleTarget = 2;
    launcher::SaveConfig(p, c);
    CHECK(IniRead(p, L"hd_upscaler") == L"standard");
    c.upscaleTarget = 0;
    launcher::SaveConfig(p, c);
    CHECK(IniRead(p, L"hd_upscaler") == L"lanczos");
  }
  CHECK(!launcher::NomosInstalled(p));  // nothing installed
}

TEST(old_hd_upscaler_key_migrates_when_upscale_target_is_absent_and_is_never_deleted) {
  launcher::Paths p = TestPaths();
  struct Case { const wchar_t* old; int target; const char* all; const char* ui; const char* world; } cases[] = {
      {L"standard", 1, "realesrgan-x4plus", "realesrgan-x4plus", "realesrgan-x4plus"},
      {L"nomos", 1, "nomos8ksc", "realesrgan-x4plus", "realesrgan-x4plus"},
      {L"lanczos", 0, "realesrgan-x4plus", "realesrgan-x4plus", "realesrgan-x4plus"},
      {L"balanced", 4, "realesrgan-x4plus", "realesrgan-x4plus", "auto"},
      {L"bogus", 1, "realesrgan-x4plus", "realesrgan-x4plus", "realesrgan-x4plus"},
  };
  for (const Case& k : cases) {
    launcher::SaveConfig(p, launcher::Config{});
    IniWrite(p, L"upscale_target", nullptr);  // as launchers before ADR 0037 left the file
    IniWrite(p, L"hd_upscaler", k.old);
    const launcher::Config c = launcher::LoadConfig(p);
    CHECK_EQ(c.upscaleTarget, k.target);
    CHECK(c.upscalerAll == k.all && c.upscalerUi == k.ui && c.upscalerWorld == k.world);
    CHECK(IniRead(p, L"hd_upscaler") == k.old);  // read, never deleted
    CHECK(IniRead(p, L"upscale_target").empty());  // (written only when the settings are saved)
  }
  launcher::SaveConfig(p, launcher::Config{});
  IniWrite(p, L"upscale_target", L"bogus");  // a present but unknown target is the default, not a migration
  CHECK_EQ(launcher::LoadConfig(p).upscaleTarget, 1);
}

TEST(generated_ini_tracks_the_effective_pair_per_slot) {
  launcher::Paths p = TestPaths();
  p.textures = p.data / L"textures";
  std::filesystem::create_directories(p.textures / L"replace" / L"disc");
  const auto gen = [&](const char* extra) {
    if (std::FILE* f = _wfopen((p.textures / L"replace" / L"disc" / L"generated.ini").c_str(), L"wb")) {
      std::fprintf(f, "[generated]\nscale=4\ncount=3\n%s", extra);
      std::fclose(f);
    }
  };
  gen("");  // no keys = made by Standard
  launcher::Config c;
  launcher::SaveConfig(p, c);
  CHECK(!launcher::HdMethodChanged(p, true));
  c.upscaleTarget = 0;  // off: the built-in filter everywhere
  launcher::SaveConfig(p, c);
  CHECK(launcher::HdMethodChanged(p, true));
  c.upscaleTarget = 1;
  c.upscalerAll = "nomos8ksc";  // Nomos without the model installed is x4plus: nothing to redo
  launcher::SaveConfig(p, c);
  CHECK(!launcher::HdMethodChanged(p, true));
  c.upscaleTarget = 2;  // ui only: the World is now built in, the UI stays x4plus
  c.upscalerUi = "realesrgan-x4plus";
  launcher::SaveConfig(p, c);
  CHECK(launcher::HdMethodChanged(p, true));
  // a folder made by the ui-only pair records both tokens; the same setting is then up to date, a world-only one is not
  const upscalers::Pair uiOnly{"realesrgan-x4plus", "builtin"};
  gen(upscalers::IniLines(upscalers::Target::UiOnly, uiOnly).c_str());
  CHECK(!launcher::HdMethodChanged(p, true));
  c.upscaleTarget = 3;
  c.upscalerWorld = "realesrgan-x4plus";
  launcher::SaveConfig(p, c);
  CHECK(launcher::HdMethodChanged(p, true));
  CHECK(launcher::HdMethodChanged(p, false));  // no tool: everything is built in; the folder holds a UI slot made by x4plus -> redo
}

TEST(install_state_probe_reaches_the_launcher_through_the_config) {
  launcher::Paths p = TestPaths();
  launcher::Config c;
  CHECK(launcher::ProbeUpscaler(p, c, "builtin") == upscalers::InstallState::Builtin);
  CHECK(launcher::ProbeUpscaler(p, c, "nomos8ksc") == upscalers::InstallState::NotInstalled);
  CHECK(launcher::ProbeUpscaler(p, c, "no-such-upscaler") == upscalers::InstallState::NotInstalled);
  const upscalers::Pair eff = launcher::EffectiveUpscalers(p, c, false);  // no tool: every slot is built in
  CHECK(eff.ui == "builtin" && eff.world == "builtin");
}

TEST(launcher_reduce_animations_is_not_mirrored_into_the_games_reduce_motion) {
  const launcher::Paths p = TestPaths();
  const std::wstring game = (p.data / L"hp2native.ini").wstring();
  // a fresh game ini: saving the launcher setting (on or off) never creates reduce_motion
  launcher::Config c;
  c.performance = 1;
  launcher::SaveConfig(p, c);
  CHECK_EQ(launcher::LoadConfig(p).performance, 1);
  CHECK_EQ(static_cast<int>(GetPrivateProfileIntW(L"overlay", L"reduce_motion", 99, game.c_str())), 99);
  c.performance = 0;
  launcher::SaveConfig(p, c);
  CHECK_EQ(static_cast<int>(GetPrivateProfileIntW(L"overlay", L"reduce_motion", 99, game.c_str())), 99);
  // an existing value (old launcher mirror, or the player's own F1 choice) is left exactly as it is, either way
  WritePrivateProfileStringW(L"overlay", L"reduce_motion", L"1", game.c_str());
  launcher::SaveConfig(p, c);  // performance off
  CHECK_EQ(static_cast<int>(GetPrivateProfileIntW(L"overlay", L"reduce_motion", 99, game.c_str())), 1);
  WritePrivateProfileStringW(L"overlay", L"reduce_motion", L"0", game.c_str());
  c.performance = 1;
  launcher::SaveConfig(p, c);
  CHECK_EQ(static_cast<int>(GetPrivateProfileIntW(L"overlay", L"reduce_motion", 99, game.c_str())), 0);
}

TEST(a_retried_disc_copy_keeps_the_files_already_copied) {
  namespace fs = std::filesystem;
  const fs::path from = TestPaths().data / L"drive", to = TestPaths().data / L"disc";
  fs::create_directories(from);
  std::ofstream(from / "ONE.BIN", std::ios::binary) << "first file";
  std::ofstream(from / "TWO.BIN", std::ios::binary) << "second file";
  const auto copy = [&] {
    launcher::Progress pr;
    CHECK(launcher::StartCopy(pr, from, to, nullptr, 0));
    launcher::JoinWorker();
    CHECK(pr.Error().empty());
    CHECK_EQ(pr.bytes.load(), 21ull);
  };
  copy();
  const auto old = fs::last_write_time(to / "ONE.BIN") - std::chrono::hours(48);
  fs::last_write_time(to / "ONE.BIN", old);                     // left alone by the retry
  std::ofstream(to / "TWO.BIN", std::ios::binary) << "second ...";  // cut short: copied again
  copy();
  CHECK(fs::last_write_time(to / "ONE.BIN") == old);
  CHECK_EQ(fs::file_size(to / "TWO.BIN"), 11ull);
}

MINITEST_MAIN()
