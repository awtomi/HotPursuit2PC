// hp2native.ini [overlay]: startup_controls (the controls card at start, default 1; HP2_STARTUP_CARD=0|1 wins) and reduce_motion
// (the game's own F1 > System row; the launcher no longer writes it; default 0). Written only when the value changed. Shared by the game
// (overlay.cpp, gs.cpp) and the launcher (ADR 0037 A / C); Windows only.
#pragma once
#include <windows.h>

#include <cstdlib>
#include <string>

namespace overlayini {

inline constexpr const wchar_t* kSection = L"overlay";

inline int LoadFlag(const std::wstring& ini, const wchar_t* key, int fallback) {
  return GetPrivateProfileIntW(kSection, key, fallback, ini.c_str()) != 0 ? 1 : 0;
}
inline void SaveFlag(const std::wstring& ini, const wchar_t* key, int value) {
  wchar_t old[16] = {};
  const std::wstring now = value ? L"1" : L"0";
  GetPrivateProfileStringW(kSection, key, L"?", old, 16, ini.c_str());
  if (now != old) WritePrivateProfileStringW(kSection, key, now.c_str(), ini.c_str());
}

// What the file says (the launcher's row shows and writes this).
inline int LoadStartupCardFile(const std::wstring& ini) { return LoadFlag(ini, L"startup_controls", 1); }
inline int LoadStartupCard(const std::wstring& ini) {
  int v = LoadStartupCardFile(ini);
  if (const char* e = std::getenv("HP2_STARTUP_CARD"); e && *e) v = std::atoi(e) ? 1 : 0;
  return v;
}
inline void SaveStartupCard(const std::wstring& ini, int on) { SaveFlag(ini, L"startup_controls", on); }

inline int LoadReduceMotion(const std::wstring& ini) { return LoadFlag(ini, L"reduce_motion", 0); }
inline void SaveReduceMotion(const std::wstring& ini, int on) { SaveFlag(ini, L"reduce_motion", on); }

}  // namespace overlayini
