// HD Textures page: a live, approximate "Estimated time" of the next Generate (v0.5.4).
// Calibrated on an RTX 5070 Ti with realesrgan-x4plus and 64 mixed textures at Maximum (-j 4:4:6): the native Vulkan device makes about
// 9.5 output megapixels a second, the Direct3D 12 layer about 0.55. Other Hardware Usage presets scale roughly with their share of the PC.
// The 2x / 8x scales change the output pixels by scale^2. The launcher cannot cheaply enumerate Vulkan devices, so the device the "auto"
// run will pick is inferred from the PC profile (a native discrete GPU) and from a stored bad verdict in gpu-verdict.ini.
#pragma once
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cwctype>
#include <filesystem>
#include <string>

#include "esrgan_policy.h"
#include "i18n.h"

namespace hdest {

constexpr double kNativeMpxPerSec = 9.5;
constexpr double kD3d12MpxPerSec = 0.55;
// hw::GenUsage order: Maximum, High, Balanced, Moderate, Low, Background.
constexpr double kUsageFactor[6] = {1.0, 0.85, 0.7, 0.5, 0.35, 0.2};

// True when the Real-ESRGAN run would use the native Vulkan device: "Fast" always; "auto" when this PC has a native discrete GPU and
// no stored verdict says the native device failed here (any "bad" entry counts: the key holds a driver version the launcher cannot read).
inline bool UsesNative(bool fastChosen, bool hasNativeDiscrete, const std::wstring& verdictText) {
  if (fastChosen) return true;
  if (!hasNativeDiscrete) return false;
  for (const auto& e : esrgan::ParseVerdicts(verdictText))
    if (e.second.compare(0, 3, L"bad") == 0) return false;
  return true;
}

inline double Seconds(std::uint64_t pendingInputPixels, int scale, int usageIndex, bool native) {
  const double out = static_cast<double>(pendingInputPixels) * static_cast<double>(scale) * static_cast<double>(scale) / 1.0e6;  // output Mpx
  if (scale <= 0) return 0.0;
  const int u = usageIndex < 0 ? 0 : usageIndex > 5 ? 5 : usageIndex;
  const double rate = (native ? kNativeMpxPerSec : kD3d12MpxPerSec) * kUsageFactor[u];
  return out / rate;
}

// "Less than 1 min" / "About 12 min" / "1 h 20 min" (hours: whole 5 minutes).
inline std::wstring FormatTime(double seconds) {
  if (!std::isfinite(seconds) || seconds < 60.0) return i18n::T(L"Less than 1 min");
  const long long mins = static_cast<long long>(seconds / 60.0 + 0.5);
  if (mins < 60) return i18n::F(L"About {0} min", {std::to_wstring(mins)});
  const long long r = (mins + 2) / 5 * 5;
  return i18n::F(L"{0} h {1} min", {std::to_wstring(r / 60), std::to_wstring(r % 60)});
}
inline std::wstring Estimate(double seconds) { return i18n::F(L"Estimated time: {0}", {FormatTime(seconds)}); }

// "<hash>-<w>x<h>.png" -> w, h (false for any other name).
inline bool ParseDumpSize(const std::wstring& name, unsigned& w, unsigned& h) {
  if (name.size() < 9 || name.compare(name.size() - 4, 4, L".png") != 0) return false;
  const std::size_t dash = name.rfind(L'-');
  if (dash == std::wstring::npos) return false;
  wchar_t* end = nullptr;
  if (!std::iswdigit(name[dash + 1])) return false;
  const unsigned long a = std::wcstoul(name.c_str() + dash + 1, &end, 10);
  if (!end || *end != L'x' || !std::iswdigit(end[1])) return false;
  const unsigned long b = std::wcstoul(end + 1, &end, 10);
  if (!end || std::wstring(end) != L".png" || a == 0 || b == 0 || a > 65536 || b > 65536) return false;
  w = static_cast<unsigned>(a);
  h = static_cast<unsigned>(b);
  return true;
}

// Input pixels still to make: the originals (textures\disc) that have no result in `replace` yet (all of them when `all`: a new scale
// or Generate Again).
inline std::uint64_t PendingInputPixels(const std::filesystem::path& originals, const std::filesystem::path& replace, bool all) {
  std::uint64_t px = 0;
  std::error_code ec;
  for (std::filesystem::directory_iterator it(originals, ec), end; !ec && it != end; it.increment(ec)) {
    unsigned w = 0, h = 0;
    const std::wstring name = it->path().filename().wstring();
    if (!ParseDumpSize(name, w, h)) continue;
    if (!all && std::filesystem::exists(replace / name, ec)) continue;
    px += static_cast<std::uint64_t>(w) * h;
  }
  return px;
}

}  // namespace hdest
