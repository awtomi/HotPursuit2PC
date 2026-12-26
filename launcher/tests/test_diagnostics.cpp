// Diagnostics text (diagnostics.h): path / name redaction and a stable block layout.
#include <string>

#include "diagnostics.h"
#include "minitest.h"

using namespace diagnostics;

TEST(home_folder_becomes_a_placeholder) {
  CHECK(RedactPath(L"C:\\Users\\Quinn\\AppData\\Local\\HP2\\nfshp2.log", L"Quinn") == L"%USERPROFILE%\\AppData\\Local\\HP2\\nfshp2.log");
  CHECK(RedactPath(L"d:/users/Quinn/x", L"") == L"%USERPROFILE%/x");
  CHECK(RedactPath(L"open 'C:\\Users\\Someone Else\\a'", L"Quinn") == L"open '%USERPROFILE%\\a'");
}

TEST(other_paths_are_kept) {
  CHECK(RedactPath(L"D:\\Games\\HP2\\hp2code.dll", L"Quinn") == L"D:\\Games\\HP2\\hp2code.dll");
}

TEST(user_name_inside_arbitrary_lines) {
  CHECK(RedactPath(L"profile of quinn loaded for QUINN", L"Quinn") == L"profile of <user> loaded for <user>");
  CHECK(RedactPath(L"host DESKTOP-9X", L"Quinn", L"desktop-9x") == L"host <pc>");
  CHECK(RedactPath(L"a b", L"a") == L"a b");  // one letter would mangle the text
}

TEST(user_called_like_the_placeholder_is_safe) {
  CHECK(RedactPath(L"C:\\Users\\profile\\x and profile", L"profile") == L"%USERPROFILE%\\x and <user>");
}

static Diag Sample() {
  Diag d;
  d.launcher = L"0.5.5";
  d.game = L"0.5.5 (SLUS-20362)";
  d.windows = L"10.0 build 26300";
  d.cpu = L"Some CPU";
  d.threads = 16;
  d.ramBytes = 32ull << 30;
  d.gpu = L"Some GPU";
  d.vramBytes = 8ull << 30;
  d.driver = L"1.2.3.4";
  d.settings = {{L"Aspect", L"16:9"}, {L"HD textures", L"4x"}};
  d.dataRoot = L"C:\\Users\\Quinn\\AppData\\Local\\HotPursuit2PC";
  d.cacheMeasured = true;
  d.shaderCacheFiles = 3;
  d.shaderCacheBytes = 3u << 20;
  d.hdPackPresent = true;
  d.hdFiles = 10;
  d.hdBytes = 5u << 20;
  d.disc = L"verified";
  d.user = L"Quinn";
  return d;
}

TEST(block_is_stable_and_private) {
  const std::wstring t = Compose(Sample());
  CHECK(t == Compose(Sample()));
  CHECK(t.find(L"Quinn") == std::wstring::npos);
  CHECK(t.find(L"Data folder: %USERPROFILE%\\AppData\\Local\\HotPursuit2PC\n") != std::wstring::npos);
  const std::size_t a = t.find(L"Launcher:"), b = t.find(L"Windows:"), c = t.find(L"GPU:"), e = t.find(L"Settings:"), f = t.find(L"Shader cache:"),
                    g = t.find(L"Disc:"), h = t.find(L"Game log");
  CHECK(a < b && b < c && c < e && e < f && f < g && g < h);
  CHECK(t.find(L"RAM: 32.0 GB") != std::wstring::npos);
  CHECK(t.find(L"GPU: Some GPU, 8.0 GB VRAM") != std::wstring::npos);
}

TEST(log_keeps_last_20_lines_redacted) {
  Diag d = Sample();
  for (int i = 0; i < 30; ++i) d.logLines.push_back(L"line " + std::to_wstring(i) + L" C:\\Users\\Quinn\\x");
  const std::wstring t = Compose(d);
  CHECK(t.find(L"line 9 ") == std::wstring::npos);
  CHECK(t.find(L"line 10 %USERPROFILE%\\x") != std::wstring::npos);
  CHECK(t.find(L"line 29 ") != std::wstring::npos);
  CHECK(t.find(L"(last 20 lines)") != std::wstring::npos);
}

TEST(missing_values_say_unknown) {
  CHECK(Compose(Diag{}).find(L"Windows: unknown\n") != std::wstring::npos);
  CHECK(Compose(Diag{}).find(L"Game log (last 0 lines):\n  (none)\n") != std::wstring::npos);
}

MINITEST_MAIN()
