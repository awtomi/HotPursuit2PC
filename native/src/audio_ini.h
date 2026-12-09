// hp2native.ini [audio] (Master / Music / Effects / Radio, percent): read with the HP2_VOL_* overrides, written only when a value changed.
// Shared by the game (audio.cpp, the F1 menu) and the launcher's Settings; Windows only.
#pragma once
#include "audio_gain.h"

#include <windows.h>

#include <string>

namespace audioini {

inline audiogain::Volumes Load(const std::wstring& ini) {
  audiogain::Volumes v;
  for (int i = 0; i < 4; ++i) {
    int* f = v.Field(i);
    *f = audiogain::Clamp(static_cast<int>(GetPrivateProfileIntW(audiogain::kSection, audiogain::kKeys[i], audiogain::kDefault, ini.c_str())));
    int e;
    if (audiogain::ParseEnv(std::getenv(audiogain::kEnv[i]), e)) *f = e;  // tests: without touching the file
  }
  return v;
}

// (the launcher passes env = false: its sliders show and write the file's values)
inline audiogain::Volumes LoadFile(const std::wstring& ini) {
  audiogain::Volumes v;
  for (int i = 0; i < 4; ++i)
    *v.Field(i) = audiogain::Clamp(static_cast<int>(GetPrivateProfileIntW(audiogain::kSection, audiogain::kKeys[i], audiogain::kDefault, ini.c_str())));
  return v;
}

inline void Save(const std::wstring& ini, audiogain::Volumes v) {
  for (int i = 0; i < 4; ++i) {
    wchar_t old[16] = {};
    const std::wstring now = std::to_wstring(audiogain::Clamp(*v.Field(i)));
    GetPrivateProfileStringW(audiogain::kSection, audiogain::kKeys[i], L"?", old, 16, ini.c_str());
    if (now != old) WritePrivateProfileStringW(audiogain::kSection, audiogain::kKeys[i], now.c_str(), ini.c_str());
  }
}

}  // namespace audioini
