// Windows side of the monitor selection (ADR 0040, header only so the game and the launcher share it): lists the connected monitors with
// a friendly name and a stable id, and reads / writes hp2native.ini [display]. An HMONITOR is only valid for one enumeration: it is
// never stored. The pure choice lives in monitor_pick.h.
#pragma once
#include "monitor_pick.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <string>
#include <vector>

namespace monenum {

struct Monitor {
  monpick::MonInfo info;
  HMONITOR handle = nullptr;
  RECT rcMonitor = {};
  RECT rcWork = {};
};

inline std::string Narrow(const std::wstring& w) {
  if (w.empty()) return std::string();
  const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
  std::string s(static_cast<std::size_t>(n > 0 ? n : 0), '\0');
  if (n > 0) WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), s.data(), n, nullptr, nullptr);
  return s;
}
inline std::wstring Widen(const std::string& s) {
  if (s.empty()) return std::wstring();
  const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
  std::wstring w(static_cast<std::size_t>(n > 0 ? n : 0), L'\0');
  if (n > 0) MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
  return w;
}

namespace detail {
struct TargetName {
  std::wstring gdiDevice, friendly, path;
};
// The active display paths: for each, the GDI device name of its source and the friendly name / device path of its target monitor.
inline std::vector<TargetName> QueryTargets() {
  std::vector<TargetName> out;
  UINT32 paths = 0, modes = 0;
  if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &paths, &modes) != ERROR_SUCCESS || paths == 0) return out;
  std::vector<DISPLAYCONFIG_PATH_INFO> pi(paths);
  std::vector<DISPLAYCONFIG_MODE_INFO> mi(modes);
  if (QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &paths, pi.data(), &modes, mi.data(), nullptr) != ERROR_SUCCESS) return out;
  for (UINT32 i = 0; i < paths; ++i) {
    TargetName t;
    DISPLAYCONFIG_SOURCE_DEVICE_NAME src = {};
    src.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME;
    src.header.size = sizeof src;
    src.header.adapterId = pi[i].sourceInfo.adapterId;
    src.header.id = pi[i].sourceInfo.id;
    if (DisplayConfigGetDeviceInfo(&src.header) == ERROR_SUCCESS) t.gdiDevice = src.viewGdiDeviceName;
    DISPLAYCONFIG_TARGET_DEVICE_NAME tgt = {};
    tgt.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_TARGET_NAME;
    tgt.header.size = sizeof tgt;
    tgt.header.adapterId = pi[i].targetInfo.adapterId;
    tgt.header.id = pi[i].targetInfo.id;
    if (DisplayConfigGetDeviceInfo(&tgt.header) == ERROR_SUCCESS) {
      t.friendly = tgt.monitorFriendlyDeviceName;
      t.path = tgt.monitorDevicePath;
    }
    if (!t.gdiDevice.empty()) out.push_back(std::move(t));
  }
  return out;
}
}  // namespace detail

// The connected monitors in EnumDisplayMonitors order (the primary one is flagged, not necessarily first).
inline std::vector<Monitor> Enumerate() {
  std::vector<Monitor> mons;
  EnumDisplayMonitors(
      nullptr, nullptr,
      [](HMONITOR h, HDC, LPRECT, LPARAM p) -> BOOL {
        MONITORINFOEXW mi = {};
        mi.cbSize = sizeof mi;
        if (!GetMonitorInfoW(h, &mi)) return TRUE;
        Monitor m;
        m.handle = h;
        m.rcMonitor = mi.rcMonitor;
        m.rcWork = mi.rcWork;
        m.info.primary = (mi.dwFlags & MONITORINFOF_PRIMARY) != 0;
        m.info.device = Narrow(mi.szDevice);
        m.info.w = mi.rcMonitor.right - mi.rcMonitor.left;
        m.info.h = mi.rcMonitor.bottom - mi.rcMonitor.top;
        DEVMODEW dm = {};
        dm.dmSize = sizeof dm;
        if (EnumDisplaySettingsW(mi.szDevice, ENUM_CURRENT_SETTINGS, &dm)) {
          if (dm.dmPelsWidth && dm.dmPelsHeight) {
            m.info.w = static_cast<int>(dm.dmPelsWidth);
            m.info.h = static_cast<int>(dm.dmPelsHeight);
          }
          m.info.hz = dm.dmDisplayFrequency > 1 ? static_cast<double>(dm.dmDisplayFrequency) : 0.0;
        }
        reinterpret_cast<std::vector<Monitor>*>(p)->push_back(std::move(m));
        return TRUE;
      },
      reinterpret_cast<LPARAM>(&mons));
  const std::vector<detail::TargetName> targets = detail::QueryTargets();
  for (Monitor& m : mons) {
    std::wstring friendly, path;
    const std::wstring dev = Widen(m.info.device);
    for (const detail::TargetName& t : targets)
      if (_wcsicmp(t.gdiDevice.c_str(), dev.c_str()) == 0) {
        friendly = t.friendly;
        path = t.path;
        break;
      }
    m.info.id = path.empty() ? m.info.device : Narrow(path);  // (without the display path API the device name is the best identity left)
    m.info.name = friendly.empty() ? m.info.device.substr(m.info.device.rfind('\\') == std::string::npos ? 0 : m.info.device.rfind('\\') + 1) : Narrow(friendly);
  }
  return mons;
}

inline std::vector<monpick::MonInfo> Infos(const std::vector<Monitor>& mons) {
  std::vector<monpick::MonInfo> v;
  v.reserve(mons.size());
  for (const Monitor& m : mons) v.push_back(m.info);
  return v;
}

// hp2native.ini [display] (monitor, monitor_device, monitor_w, monitor_h); all empty = Auto.
inline monpick::Saved LoadSaved(const std::wstring& ini) {
  monpick::Saved s;
  wchar_t buf[600] = {};
  GetPrivateProfileStringW(L"display", L"monitor", L"", buf, 600, ini.c_str());
  s.id = Narrow(buf);
  GetPrivateProfileStringW(L"display", L"monitor_device", L"", buf, 600, ini.c_str());
  s.device = Narrow(buf);
  s.w = static_cast<int>(GetPrivateProfileIntW(L"display", L"monitor_w", 0, ini.c_str()));
  s.h = static_cast<int>(GetPrivateProfileIntW(L"display", L"monitor_h", 0, ini.c_str()));
  return s;
}
inline void SaveSaved(const std::wstring& ini, const monpick::Saved& s) {
  const auto put = [&](const wchar_t* key, const std::wstring& v) {
    wchar_t old[600] = {};
    GetPrivateProfileStringW(L"display", key, L"\x01", old, 600, ini.c_str());
    if (v != old) WritePrivateProfileStringW(L"display", key, v.c_str(), ini.c_str());
  };
  put(L"monitor", Widen(s.id));
  put(L"monitor_device", Widen(s.device));
  put(L"monitor_w", s.w > 0 ? std::to_wstring(s.w) : L"");
  put(L"monitor_h", s.h > 0 ? std::to_wstring(s.h) : L"");
}

}  // namespace monenum
