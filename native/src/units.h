// Speed units (km/h or mph) of the HUD and the menus: the player's choice (hp2native.ini [game] speed_units = auto | kph | mph,
// HP2_UNITS overrides it for tests) and what "auto" means on this PC (the system's region). Shared by the game and the launcher.
#pragma once
#include <string>

namespace units {

enum class SpeedUnits { Auto = 0, Kph = 1, Mph = 2 };

// Region first: the countries whose road signs show miles per hour (ISO 3166 alpha-2) are mph even when their number format is
// metric (the United Kingdom); any other region is metric. Without a region the system's measurement setting (LOCALE_IMEASURE:
// 0 metric, 1 US) decides, and without that metric. `imeasure` < 0 means unknown. Pure (tests).
bool PrefersMetricFor(const wchar_t* regionIso2, int imeasure);
bool HostPrefersMetric();                 // PrefersMetricFor() with this PC's region and measurement system
SpeedUnits Resolve(SpeedUnits u);         // Auto -> Kph / Mph for this PC; the others unchanged
SpeedUnits ParseSpeedUnits(const std::wstring& s);   // "auto" / "kph" / "mph" (any case); anything else is Auto
SpeedUnits ParseSpeedUnits(const char* s);           // (null: Auto)
const wchar_t* IniName(SpeedUnits u);     // "auto" / "kph" / "mph"
const wchar_t* Label(SpeedUnits u);       // "AUTO" / "KPH" / "MPH"

constexpr float kMphPerKph = 0.621371f;
constexpr float KphToMph(float kph) { return kph * kMphPerKph; }
constexpr float MphToKph(float mph) { return mph / kMphPerKph; }

}  // namespace units
