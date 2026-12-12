// Controller vibration: PS2 actuator data -> XInput motor speeds. Pure helpers shared by the game (main.cpp), the launcher's Settings and
// the tests. Header only; the ini part is rumble_ini.h. Stored key: hp2native.ini [controls] rumble, strength in percent (0 = off).
#pragma once
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdlib>

namespace rumble {

constexpr int kMin = 0, kMax = 100, kStep = 25, kDefault = 100;
constexpr const wchar_t* kSection = L"controls";
constexpr const wchar_t* kKey = L"rumble";
constexpr const char* kEnv = "HP2_RUMBLE";  // tests: wins over the file

inline int Clamp(int percent) { return std::clamp(percent, kMin, kMax); }

// The strength changed live from the F1 menu (-1: not changed, the game uses the file's value).
inline std::atomic<int>& Live() {
  static std::atomic<int> v{-1};
  return v;
}

// "0".."100" (anything else: false); the value is clamped.
inline bool ParseEnv(const char* text, int& out) {
  if (!text || !*text) return false;
  char* end = nullptr;
  const long v = std::strtol(text, &end, 10);
  if (end == text || *end != '\0') return false;
  out = Clamp(static_cast<int>(std::clamp<long>(v, -1000, 1000)));
  return true;
}

// The two DualShock actuators as the game drives them: motor 0 is the light one (on/off), motor 1 the heavy one (0..255).
struct Motors { std::uint8_t light = 0, heavy = 0; };

// libpad's actuator data: data[i] drives the actuator align[i] (0xFF = none; set with scePadSetActAlign), six bytes each.
inline Motors Pick(const std::uint8_t* data, const std::uint8_t* align) {
  Motors m;
  for (int i = 0; i < 6; ++i) {
    if (align[i] == 0) m.light = std::max(m.light, data[i]);
    else if (align[i] == 1) m.heavy = std::max(m.heavy, data[i]);
  }
  return m;
}

// XInput speeds (0..65535). The light motor is on when its byte is not 0 (ASSUMPTION: the game sends 0/1 or 0/FF) and runs the right,
// high-frequency motor at full speed; the heavy motor's byte scales 8 -> 16 bit (v * 257) on the left, low-frequency one. `percent` is
// the strength setting; `enabled` false (menus, pause, focus lost, setting off) gives zero.
struct XInputSpeeds { std::uint16_t left = 0, right = 0; };
inline XInputSpeeds ToXInput(Motors m, int percent, bool enabled) {
  XInputSpeeds s;
  const int p = Clamp(percent);
  if (!enabled || p == 0) return s;
  s.right = static_cast<std::uint16_t>(m.light ? 65535 * p / 100 : 0);
  s.left = static_cast<std::uint16_t>(m.heavy * 257 * p / 100);
  return s;
}

}  // namespace rumble
