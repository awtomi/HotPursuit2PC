// Usage: test_icon_resource <exe>...  Each exe must carry an RT_GROUP_ICON resource with id 1 (the embedded app icon).
//        test_icon_resource --dpi-manifest <exe>...  Each exe must carry an application manifest (RT_MANIFEST id 1) that declares
//        Per-Monitor-V2 DPI awareness (the game and the launcher must not be DPI-unaware).
#include <windows.h>

#include <cstdio>
#include <cstring>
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
}  // namespace

int wmain(int argc, wchar_t** argv) {
  if (argc < 2) return 2;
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
