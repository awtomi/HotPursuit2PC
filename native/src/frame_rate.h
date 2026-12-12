// [graphics] framerate: 0 = 30, 1 = 60, 2 = 120 (experimental presents; the simulation stays 60). Old files only hold 0 / 1. The
// value is clamped on read, so an unknown number never selects a missing option. Shared by the game and the launcher; Windows only.
#pragma once
#include <windows.h>

#include <algorithm>
#include <string>

namespace framerate {

inline constexpr int kCount = 3;
inline constexpr int kExperimental = 2;

inline int Clamp(int v) { return std::clamp(v, 0, kCount - 1); }
inline int LoadFile(const std::wstring& ini, int fallback) {
  return Clamp(static_cast<int>(GetPrivateProfileIntW(L"graphics", L"framerate", fallback, ini.c_str())));
}
inline void SaveFile(const std::wstring& ini, int value) {
  WritePrivateProfileStringW(L"graphics", L"framerate", std::to_wstring(Clamp(value)).c_str(), ini.c_str());
}
// The number shown in the launcher's summary lines ("{n} fps").
inline const wchar_t* FpsText(int mode) { return mode >= kExperimental ? L"120" : mode == 1 ? L"60" : L"30"; }

}  // namespace framerate
