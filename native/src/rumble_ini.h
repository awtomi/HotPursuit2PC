// hp2native.ini [controls] rumble (percent), read with the HP2_RUMBLE override, written only when it changed. Shared by the game
// (main.cpp) and the launcher's Settings; Windows only.
#pragma once
#include "rumble.h"

#include <windows.h>

#include <string>

namespace rumble {

inline int LoadFile(const std::wstring& ini) {  // (the launcher: its row shows and writes the file's value)
  return Clamp(static_cast<int>(GetPrivateProfileIntW(kSection, kKey, kDefault, ini.c_str())));
}
inline int Load(const std::wstring& ini) {
  int v = LoadFile(ini), e;
  if (ParseEnv(std::getenv(kEnv), e)) v = e;
  return v;
}
inline void Save(const std::wstring& ini, int percent) {
  wchar_t old[16] = {};
  const std::wstring now = std::to_wstring(Clamp(percent));
  GetPrivateProfileStringW(kSection, kKey, L"?", old, 16, ini.c_str());
  if (now != old) WritePrivateProfileStringW(kSection, kKey, now.c_str(), ini.c_str());
}

}  // namespace rumble
