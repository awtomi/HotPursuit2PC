// Usage: test_icon_resource <exe>...  Each exe must carry an RT_GROUP_ICON resource with id 1 (the embedded app icon).
//        test_icon_resource --dpi-manifest <exe>...  Each exe must carry an application manifest (RT_MANIFEST id 1) that declares
//        Per-Monitor-V2 DPI awareness (the game and the launcher must not be DPI-unaware).
//        test_icon_resource --version <x.y.z> <launcher> <game>  The version header, both manifests, both version resources and
//        the version the game writes in its log all equal project(VERSION).
#include <windows.h>

#include "file_version.h"
#include "hp2_version.h"

#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>

namespace {
bool HasDpiManifest(HMODULE m) {
  HRSRC r = FindResourceW(m, MAKEINTRESOURCEW(1), RT_MANIFEST);
  if (!r) return false;
  HGLOBAL g = LoadResource(m, r);
  const DWORD n = SizeofResource(m, r);
  const char* p = g ? static_cast<const char*>(LockResource(g)) : nullptr;
  if (!p || n == 0) return false;
  const std::string xml(p, n);
  return xml.find("PerMonitorV2") != std::string::npos;
}
std::string Manifest(const wchar_t* exe) {
  std::string xml;
  if (HMODULE m = LoadLibraryExW(exe, nullptr, LOAD_LIBRARY_AS_DATAFILE)) {
    if (HRSRC r = FindResourceW(m, MAKEINTRESOURCEW(1), RT_MANIFEST)) {
      if (HGLOBAL g = LoadResource(m, r)) xml.assign(static_cast<const char*>(LockResource(g)), SizeofResource(m, r));
    }
    FreeLibrary(m);
  }
  return xml;
}

int CheckVersion(const wchar_t* expected, const wchar_t* launcher, const wchar_t* game) {
  const std::wstring w = expected;
  std::string v;
  for (const wchar_t c : w) v += static_cast<char>(c);
  int bad = 0;
  const auto check = [&](bool ok, const char* what) {
    printf("%s: %s\n", what, ok ? "ok" : "WRONG");
    if (!ok) ++bad;
  };
  check(v == HP2_VERSION && w == HP2_VERSION_W, "hp2_version.h");
  for (const wchar_t* exe : {launcher, game}) {
    check(FileVersionOf(exe) == w, "version resource");
    check(Manifest(exe).find("version=\"" + v + ".0\"") != std::string::npos, "manifest");
  }
  std::ifstream f(game, std::ios::binary);
  const std::string image((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
  check(image.find("nfshp2 " + v + " - native runtime") != std::string::npos, "the game's log line");
  return bad ? 1 : 0;
}
}  // namespace

int wmain(int argc, wchar_t** argv) {
  if (argc < 2) return 2;
  if (std::wcscmp(argv[1], L"--version") == 0) return argc == 5 ? CheckVersion(argv[2], argv[3], argv[4]) : 2;
  const bool dpi = std::wcscmp(argv[1], L"--dpi-manifest") == 0;
  const int first = dpi ? 2 : 1;
  if (first >= argc) return 2;
  int bad = 0;
  for (int i = first; i < argc; ++i) {
    HMODULE m = LoadLibraryExW(argv[i], nullptr, LOAD_LIBRARY_AS_DATAFILE);
    const bool ok = m && (dpi ? HasDpiManifest(m) : FindResourceW(m, MAKEINTRESOURCEW(1), RT_GROUP_ICON) != nullptr);
    wprintf(L"%ls: %ls\n", argv[i], ok ? (dpi ? L"PerMonitorV2 manifest present" : L"icon resource present") : (dpi ? L"NO PerMonitorV2 manifest" : L"NO icon resource"));
    if (!ok) ++bad;
    if (m) FreeLibrary(m);
  }
  return bad ? 1 : 0;
}
