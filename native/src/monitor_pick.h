// Monitor selection (ADR 0040): pure logic, no Windows types. The game and the launcher list the monitors (monitor_enum.h), the player
// picks one, and hp2native.ini [display] remembers it by a stable identity, never by an index or an HMONITOR:
//   monitor=<id>  monitor_device=<GDI device name>  monitor_w / monitor_h = the size it had (a hint for the device-name match).
// Empty = Auto (the primary monitor). A saved monitor that is not connected falls back to the primary one without touching the ini.
#pragma once
#include <cmath>
#include <cstdlib>
#include <string>
#include <vector>

namespace monpick {

struct MonInfo {
  std::string id;      // stable identity: the display target's device path (survives re-ordering), else the GDI device name
  std::string device;  // GDI device name, e.g. \\.\DISPLAY2 (can change when monitors are plugged in a different order)
  std::string name;    // friendly name, e.g. "ROG PG27" (may repeat between two identical monitors)
  int w = 0, h = 0;    // current mode in pixels
  double hz = 0;       // current refresh rate
  bool primary = false;
};

// What hp2native.ini [display] holds.
struct Saved {
  std::string id, device;
  int w = 0, h = 0;
  bool Empty() const { return id.empty() && device.empty(); }
  bool operator==(const Saved& o) const { return id == o.id && device == o.device && w == o.w && h == o.h; }
};

inline Saved SavedOf(const MonInfo& m) { return Saved{m.id, m.device, m.w, m.h}; }

// The monitor a saved identity names, or -1 when it is not connected: 1 same id; 2 same device name and (when the hint is known) the
// same size. The list position is never part of the identity.
inline int FindSaved(const std::vector<MonInfo>& mons, const std::string& savedId, const std::string& savedDevice, int hintW, int hintH) {
  if (!savedId.empty())
    for (std::size_t i = 0; i < mons.size(); ++i)
      if (mons[i].id == savedId) return static_cast<int>(i);
  if (!savedDevice.empty())
    for (std::size_t i = 0; i < mons.size(); ++i)
      if (mons[i].device == savedDevice && (hintW <= 0 || hintH <= 0 || (mons[i].w == hintW && mons[i].h == hintH))) return static_cast<int>(i);
  return -1;
}

// The monitor to use. Never fails: id, then device + size, then the primary monitor (else the first). -1: the list is empty (OS default).
inline int ChooseMonitor(const std::vector<MonInfo>& mons, const std::string& savedId, const std::string& savedDevice, int hintW, int hintH) {
  if (mons.empty()) return -1;
  const int found = FindSaved(mons, savedId, savedDevice, hintW, hintH);
  if (found >= 0) return found;
  for (std::size_t i = 0; i < mons.size(); ++i)
    if (mons[i].primary) return static_cast<int>(i);
  return 0;
}

// "Monitor 2: ROG PG27 2560x1440 @240Hz" (index is zero-based; the number shown starts at 1). Refresh unknown: no "@".
inline std::string FormatLabel(int index, const MonInfo& m) {
  std::string s = "Monitor " + std::to_string(index + 1) + ": " + (m.name.empty() ? m.device : m.name);
  if (m.w > 0 && m.h > 0) s += " " + std::to_string(m.w) + "x" + std::to_string(m.h);
  if (m.hz >= 1.0) s += " @" + std::to_string(static_cast<int>(std::floor(m.hz + 0.5))) + "Hz";
  return s;
}

// ini text <-> Saved ([display] section; keys are case-insensitive, other sections and unknown keys are ignored).
inline std::string SerializeIni(const Saved& s) {
  std::string t = "[display]\nmonitor=" + s.id + "\nmonitor_device=" + s.device + "\n";
  if (s.w > 0 && s.h > 0) t += "monitor_w=" + std::to_string(s.w) + "\nmonitor_h=" + std::to_string(s.h) + "\n";
  return t;
}
inline Saved ParseIni(const std::string& text) {
  Saved out;
  bool inDisplay = false;
  std::size_t pos = 0;
  auto lower = [](std::string v) {
    for (char& c : v) c = static_cast<char>(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c);
    return v;
  };
  auto trim = [](std::string v) {
    const char* ws = " \t\r";
    const std::size_t a = v.find_first_not_of(ws);
    if (a == std::string::npos) return std::string();
    return v.substr(a, v.find_last_not_of(ws) - a + 1);
  };
  while (pos <= text.size()) {
    std::size_t end = text.find('\n', pos);
    if (end == std::string::npos) end = text.size();
    const std::string line = trim(text.substr(pos, end - pos));
    pos = end + 1;
    if (line.empty() || line[0] == ';') continue;
    if (line[0] == '[') {
      inDisplay = lower(line) == "[display]";
      continue;
    }
    const std::size_t eq = line.find('=');
    if (!inDisplay || eq == std::string::npos) continue;
    const std::string key = lower(trim(line.substr(0, eq))), val = trim(line.substr(eq + 1));
    if (key == "monitor") out.id = val;
    else if (key == "monitor_device") out.device = val;
    else if (key == "monitor_w") out.w = std::atoi(val.c_str());
    else if (key == "monitor_h") out.h = std::atoi(val.c_str());
  }
  return out;
}

}  // namespace monpick
