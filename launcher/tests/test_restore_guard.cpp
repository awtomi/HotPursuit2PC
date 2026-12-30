// A memory card backup is never restored while the game runs (game_running.h; both restore actions of launcher/src/main.cpp).
#include "minitest.h"
#include <process.h>

#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

#include "game_running.h"
#include "i18n.h"

namespace {
std::string Source(const char* path) {
  std::ifstream in(std::filesystem::path(HP2_SOURCE_DIR) / path, std::ios::binary);
  std::stringstream s;
  s << in.rdbuf();
  return s.str();
}
// The guard stands between `from` and the call that restores.
bool Guarded(const std::string& text, const char* from, const char* before) {
  const auto a = text.find(from);
  if (a == std::string::npos) return false;
  const auto b = text.find(before, a), guard = text.find("if (RefuseRestoreWhileGameRuns()) return;", a);
  return b != std::string::npos && guard < b;
}
}  // namespace

TEST(the_game_counts_as_running_by_its_handle_or_its_window) {
  const std::wstring cls = L"HP2RestoreGuardTest" + std::to_wstring(_getpid());
  CHECK(!hp2::GameRunning(nullptr, cls.c_str()));
  CHECK(hp2::GameRunning(&cls, cls.c_str()));  // started by this launcher, no window yet
  WNDCLASSW wc{};
  wc.lpfnWndProc = DefWindowProcW;
  wc.lpszClassName = cls.c_str();
  REQUIRE(RegisterClassW(&wc) != 0);
  const HWND w = CreateWindowExW(0, cls.c_str(), L"", WS_OVERLAPPED, 0, 0, 1, 1, nullptr, nullptr, nullptr, nullptr);  // never shown
  REQUIRE(w != nullptr);
  CHECK(hp2::GameRunning(nullptr, cls.c_str()));  // a game the launcher did not start, or a second launcher
  DestroyWindow(w);
  UnregisterClassW(cls.c_str(), nullptr);
  CHECK(Source("native/src/gs.cpp").find("lpszClassName = L\"HP2NativeWindow\"") != std::string::npos);
  CHECK(std::wstring(hp2::kGameWindowClass) == L"HP2NativeWindow");
}

TEST(both_restore_actions_refuse_while_the_game_runs) {
  const std::string main = Source("launcher/src/main.cpp");
  CHECK(Guarded(main, "if (id >= kSaveRow && id < kSaveRow + 50) {", "g.armed = id;"));  // before the row is armed
  CHECK(Guarded(main, "case kSaveImport: {", "PickBackupZip()"));                          // before the file dialog
  CHECK(main.find("Close the game before restoring a backup.") != std::string::npos);
  for (int lang = 0; lang < i18n::kLangCount; ++lang) {
    if (lang == i18n::kEnglish) continue;
    i18n::Set(lang);
    CHECK(std::wstring(i18n::T(L"Close the game before restoring a backup.")) != L"Close the game before restoring a backup.");
  }
  i18n::Set(i18n::kEnglish);
}

TEST(an_update_waits_for_the_game_to_end) {
  const std::string main = Source("launcher/src/main.cpp");
  const auto at = main.find("void OnUpdateInstalled(int code) {"), wait = main.find("if (code == 0 && hp2::GameRunning(g.game)) {", at);
  REQUIRE(at != std::string::npos && wait != std::string::npos);
  CHECK(wait < main.find("switchbackup::Make(", at));  // before the card is copied
  CHECK(wait < main.find("ShellExecuteW(", at));       // and before the setup starts
  CHECK(main.find("if (g.updWaiting && !hp2::GameRunning(g.game)) OnUpdateInstalled(0);") != std::string::npos);
  for (int lang = 0; lang < i18n::kLangCount; ++lang) {
    if (lang == i18n::kEnglish) continue;
    i18n::Set(lang);
    CHECK(std::wstring(i18n::T(L"The update is ready. It is installed when you close the game.")) != L"The update is ready. It is installed when you close the game.");
  }
  i18n::Set(i18n::kEnglish);
}

MINITEST_MAIN()
