// launcher.ini -> hp2-texup's command line: the Hardware Usage chain of the HD generation (no GUI, no process started).
#include "hd_gen_usage.h"
#include "tasks.h"
#include "minitest.h"

#include <windows.h>

#include <filesystem>

namespace {
launcher::Paths TestPaths() {
  launcher::Paths p;
  p.data = std::filesystem::path(HP2_TEST_DATA_DIR);  // (a folder in the build tree)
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

MINITEST_MAIN()
