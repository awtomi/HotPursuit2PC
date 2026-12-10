// shortcuts: the pure plan, then the real IShellLink code on .lnk files in a scratch folder (never the user's Desktop / Start Menu).
#include <windows.h>
#include <process.h>
#include <shlobj.h>

#include <filesystem>

#include "minitest.h"
#include "shortcuts.h"

namespace fs = std::filesystem;
using namespace shortcuts;

namespace {
fs::path Scratch(const char* name) {
  fs::path p = fs::path(HP2_SOURCE_DIR) / ".cache" / "scratch" / "branding" / std::to_string(_getpid()) / name;
  std::error_code ec;
  fs::remove_all(p, ec);
  fs::create_directories(p);
  return p;
}

bool MakeLink(const fs::path& file, const std::wstring& target, const std::wstring& desc) {
  IShellLinkW* sl = nullptr;
  if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&sl)))) return false;
  sl->SetPath(target.c_str());
  sl->SetDescription(desc.c_str());
  IPersistFile* pf = nullptr;
  const bool ok = SUCCEEDED(sl->QueryInterface(IID_PPV_ARGS(&pf))) && SUCCEEDED(pf->Save(file.c_str(), TRUE));
  if (pf) pf->Release();
  sl->Release();
  return ok;
}
}  // namespace

TEST(plan_touches_only_our_links_that_differ) {
  const std::wstring exe = L"C:\\Games\\HP2\\HotPursuit2Launcher.exe", ico = L"C:\\Data\\branding\\hp2.ico";
  const std::vector<Link> found = {
      {"a.lnk", exe, L"", 0},                                   // ours, default icon
      {"b.lnk", L"c:\\games\\hp2\\HOTPURSUIT2LAUNCHER.EXE", ico, 0},  // ours (case differs), already the disc icon
      {"c.lnk", L"C:\\Other\\app.exe", L"", 0},                 // not ours
      {"d.lnk", exe, ico, 3},                                   // ours, disc icon but another index
  };
  const auto apply = PlanIcons(found, exe, ico);
  REQUIRE(apply.size() == 2u);
  CHECK(apply[0].file == fs::path("a.lnk") && apply[0].icon == ico && apply[0].index == 0);
  CHECK(apply[1].file == fs::path("d.lnk"));
  const auto restore = PlanIcons(found, exe, L"");
  REQUIRE(restore.size() == 2u);  // b (disc icon) and d
  CHECK(restore[0].file == fs::path("b.lnk") && restore[0].icon == exe);
  CHECK(PlanIcons({}, exe, ico).empty());
}

TEST(candidates_are_the_current_and_the_legacy_name) {
  const auto c = Candidates("X");
  REQUIRE(c.size() == 2u);
  CHECK(c[0].filename() == fs::path(L"Hot Pursuit 2 PC.lnk"));
  CHECK(c[1].filename() == fs::path(L"Hot Pursuit 2 (PC).lnk"));
}

TEST(apply_and_restore_on_scratch_shortcuts) {
  CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
  const fs::path base = Scratch("lnk"), desk = base / "desk", menu = base / "menu";
  fs::create_directories(desk);
  fs::create_directories(menu);
  const std::wstring exe = (base / "game" / "HotPursuit2Launcher.exe").make_preferred().wstring(), ico = (base / "data" / "hp2.ico").make_preferred().wstring();
  REQUIRE(MakeLink(desk / L"Hot Pursuit 2 PC.lnk", exe, L"ours"));
  REQUIRE(MakeLink(desk / L"Hot Pursuit 2 (PC).lnk", exe, L"ours legacy"));
  REQUIRE(MakeLink(menu / L"Hot Pursuit 2 PC.lnk", exe, L"ours menu"));
  REQUIRE(MakeLink(desk / L"Other.lnk", exe, L"our target but another name"));   // not a name we own
  REQUIRE(MakeLink(menu / L"Hot Pursuit 2 (PC).lnk", (base / "elsewhere.exe").wstring(), L"foreign"));  // our name, not our exe
  const std::vector<fs::path> dirs = {desk, menu};

  CHECK_EQ(Apply(dirs, exe, ico, false), 3);
  for (const Link& l : Read(dirs)) {
    if (l.target == exe) {
      CHECK(l.icon == ico);
      CHECK_EQ(l.index, 0);
    } else {
      CHECK(l.icon.empty());  // the foreign one is untouched
    }
  }
  CHECK_EQ(Apply(dirs, exe, ico, false), 0);  // idempotent
  // Properties other than the icon survive (here the description).
  IShellLinkW* sl = nullptr;
  REQUIRE(SUCCEEDED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&sl))));
  IPersistFile* pf = nullptr;
  REQUIRE(SUCCEEDED(sl->QueryInterface(IID_PPV_ARGS(&pf))));
  REQUIRE(SUCCEEDED(pf->Load((desk / L"Hot Pursuit 2 PC.lnk").c_str(), STGM_READ)));
  wchar_t d[256] = {};
  sl->GetDescription(d, 256);
  CHECK(std::wstring(d) == L"ours");
  pf->Release();
  sl->Release();

  CHECK_EQ(Restore(dirs, exe, false), 3);
  for (const Link& l : Read(dirs))
    if (l.target == exe) CHECK(l.icon.empty() || _wcsicmp(l.icon.c_str(), exe.c_str()) == 0);
  CHECK_EQ(Restore(dirs, exe, false), 0);
  CHECK_EQ(Read(dirs).size(), 4u);  // no shortcut was created or removed
  std::error_code ec;
  fs::remove_all(base, ec);
  CoUninitialize();
}

TEST(default_folders_can_be_replaced_for_tests) {
  _wputenv_s(L"HP2_SHORTCUT_DIRS", L"X:\\a;X:\\b;;");
  const auto d = DefaultFolders();
  REQUIRE(d.size() == 2u);
  CHECK(d[1] == fs::path(L"X:\\b"));
  _wputenv_s(L"HP2_SHORTCUT_DIRS", L"");
}

MINITEST_MAIN()
