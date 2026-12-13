// [graphics] framerate: 0 = 30, 1 = 60, 2 = 120, 3 = 180 (3x), 4 = 240 (4x), 5 = 360 (6x), 6 = Auto-match. Values >= 2 are the experimental
// "presentation multiples": the SAME game frame is presented n times per 59.94 Hz tick, the simulation stays 60 (ADR 0038). Old files only
// hold 0 / 1 / 2 and keep their meaning. The value is clamped on read, so an unknown number never selects a missing option.
// [graphics] present_cap_n (1..6, default 4, ini only): the largest multiple Auto-match may choose.
// Shared by the game and the launcher; Windows only.
#pragma once
#include <windows.h>

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <string>

namespace framerate {

inline constexpr int kCount = 7;
inline constexpr int kExperimental = 2;  // the first experimental mode (120)
inline constexpr int kAuto = 6;
inline constexpr int kDefaultCap = 4;

inline int Clamp(int v) { return std::clamp(v, 0, kCount - 1); }
inline int LoadFile(const std::wstring& ini, int fallback) {
  return Clamp(static_cast<int>(GetPrivateProfileIntW(L"graphics", L"framerate", fallback, ini.c_str())));
}
inline void SaveFile(const std::wstring& ini, int value) {
  WritePrivateProfileStringW(L"graphics", L"framerate", std::to_wstring(Clamp(value)).c_str(), ini.c_str());
}
inline int LoadCap(const std::wstring& ini) {
  return std::clamp(static_cast<int>(GetPrivateProfileIntW(L"graphics", L"present_cap_n", kDefaultCap, ini.c_str())), 1, 6);
}
// The number shown in the launcher's summary lines ("{n} fps").
inline const wchar_t* FpsText(int mode) {
  switch (Clamp(mode)) {
    case 0: return L"30";
    case 1: return L"60";
    case 2: return L"120";
    case 3: return L"180";
    case 4: return L"240";
    case 5: return L"360";
    default: return L"auto";
  }
}
// HP2_FPS: 30 | 60 | 120 | 180 | 240 | 360 | auto. Other numbers map down to the nearest mode at or below them (150 -> 120, 1000 -> 360);
// below 60 is 30; text that is not a number is 30 as before (atoi).
inline int FromEnv(const char* e) {
  if (!e) return 1;
  if (!_stricmp(e, "auto")) return kAuto;
  const int v = std::atoi(e);
  return v >= 360 ? 5 : v >= 240 ? 4 : v >= 180 ? 3 : v >= 120 ? 2 : v >= 60 ? 1 : 0;
}

}  // namespace framerate
