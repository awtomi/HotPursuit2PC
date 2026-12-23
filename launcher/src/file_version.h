// The version a program was built with, from its VERSIONINFO resource ("" when it has none). Link version.lib.
#pragma once
#include <windows.h>

#include <string>
#include <vector>

inline std::wstring FileVersionOf(const wchar_t* exe) {
  DWORD ignored = 0;
  const DWORD n = GetFileVersionInfoSizeW(exe, &ignored);
  if (!n) return L"";
  std::vector<unsigned char> data(n);
  VS_FIXEDFILEINFO* v = nullptr;
  UINT len = 0;
  if (!GetFileVersionInfoW(exe, 0, n, data.data()) || !VerQueryValueW(data.data(), L"\\", reinterpret_cast<void**>(&v), &len) || len < sizeof *v)
    return L"";
  return std::to_wstring(HIWORD(v->dwFileVersionMS)) + L"." + std::to_wstring(LOWORD(v->dwFileVersionMS)) + L"." + std::to_wstring(HIWORD(v->dwFileVersionLS));
}
