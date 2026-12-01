#include "units.h"

#include <cwchar>
#include <cwctype>
#include <iterator>

#include <windows.h>

namespace units {
namespace {

// Roads signed in miles per hour (the speed limit and the speedometer): the United States and its territories, the United Kingdom
// and the Crown dependencies, Liberia, Myanmar, and the Caribbean / Pacific states and territories that keep the British signs.
const wchar_t* const kMphRegions[] = {L"US", L"GB", L"GG", L"JE", L"IM", L"LR", L"MM", L"PR", L"GU", L"VI", L"AS", L"MP", L"BS", L"BZ", L"AG", L"DM",
                                      L"GD", L"KN", L"LC", L"VC", L"KY", L"FK", L"GI", L"WS", L"AI", L"MS", L"VG", L"TC", L"BM", L"SH"};

bool EqualNoCase(const wchar_t* a, const wchar_t* b) { return _wcsicmp(a, b) == 0; }

// The user's country as ISO 3166 alpha-2 ("" when unknown). GetUserDefaultGeoName is Windows 10 2004+: found at run time, the
// older GetUserGeoID / GetGeoInfoW pair answers on the other systems.
std::wstring HostRegion() {
  using GeoNameFn = int(WINAPI*)(LPWSTR, int);
  wchar_t name[16] = {};
  if (const HMODULE k = GetModuleHandleW(L"kernel32.dll")) {
    const auto fn = reinterpret_cast<GeoNameFn>(reinterpret_cast<void*>(GetProcAddress(k, "GetUserDefaultGeoName")));
    if (fn && fn(name, static_cast<int>(std::size(name))) > 0 && wcslen(name) == 2) return name;
  }
  const GEOID id = GetUserGeoID(GEOCLASS_NATION);
  if (id != GEOID_NOT_AVAILABLE && GetGeoInfoW(id, GEO_ISO2, name, static_cast<int>(std::size(name)), 0) > 0 && wcslen(name) == 2) return name;
  return L"";
}

int HostMeasure() {
  DWORD value = 0;
  if (GetLocaleInfoEx(LOCALE_NAME_USER_DEFAULT, LOCALE_IMEASURE | LOCALE_RETURN_NUMBER, reinterpret_cast<LPWSTR>(&value),
                      static_cast<int>(sizeof value / sizeof(wchar_t))) > 0)
    return static_cast<int>(value);
  return -1;
}

}  // namespace

bool PrefersMetricFor(const wchar_t* regionIso2, int imeasure) {
  if (regionIso2 && std::wcslen(regionIso2) == 2) {
    for (const wchar_t* r : kMphRegions)
      if (EqualNoCase(regionIso2, r)) return false;
    return true;
  }
  return imeasure != 1;
}

bool HostPrefersMetric() { return PrefersMetricFor(HostRegion().c_str(), HostMeasure()); }

SpeedUnits Resolve(SpeedUnits u) { return u == SpeedUnits::Auto ? (HostPrefersMetric() ? SpeedUnits::Kph : SpeedUnits::Mph) : u; }

SpeedUnits ParseSpeedUnits(const std::wstring& s) {
  if (EqualNoCase(s.c_str(), L"kph") || EqualNoCase(s.c_str(), L"km/h") || EqualNoCase(s.c_str(), L"metric")) return SpeedUnits::Kph;
  if (EqualNoCase(s.c_str(), L"mph") || EqualNoCase(s.c_str(), L"imperial")) return SpeedUnits::Mph;
  return SpeedUnits::Auto;
}

SpeedUnits ParseSpeedUnits(const char* s) {
  if (!s) return SpeedUnits::Auto;
  std::wstring w;
  for (; *s; ++s) w.push_back(static_cast<wchar_t>(static_cast<unsigned char>(*s)));
  return ParseSpeedUnits(w);
}

const wchar_t* IniName(SpeedUnits u) { return u == SpeedUnits::Kph ? L"kph" : u == SpeedUnits::Mph ? L"mph" : L"auto"; }
const wchar_t* Label(SpeedUnits u) { return u == SpeedUnits::Kph ? L"KPH" : u == SpeedUnits::Mph ? L"MPH" : L"AUTO"; }

}  // namespace units
