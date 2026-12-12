// Usage: test_icon_resource <exe>...  Each exe must carry an RT_GROUP_ICON resource with id 1 (the embedded app icon).
#include <windows.h>

#include <cstdio>

int wmain(int argc, wchar_t** argv) {
  if (argc < 2) return 2;
  int bad = 0;
  for (int i = 1; i < argc; ++i) {
    HMODULE m = LoadLibraryExW(argv[i], nullptr, LOAD_LIBRARY_AS_DATAFILE);
    const bool group = m && FindResourceW(m, MAKEINTRESOURCEW(1), RT_GROUP_ICON);
    wprintf(L"%ls: %ls\n", argv[i], group ? L"icon resource present" : L"NO icon resource");
    if (!group) ++bad;
    if (m) FreeLibrary(m);
  }
  return bad ? 1 : 0;
}
