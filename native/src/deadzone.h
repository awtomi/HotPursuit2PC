// Stick dead zone (pad sticks -> PS2 analog axes): pure helpers shared by the game (controls.cpp), the launcher's Settings and the
// tests. Header only; the ini part is deadzone_ini.h. The stored key is hp2native.ini [controls] deadzone, percent of the stick's travel.
#pragma once
#include <algorithm>
#include <cstdint>
#include <cstdlib>

namespace deadzone {

constexpr int kMin = 0, kMax = 40, kStep = 5;
constexpr int kDefault = 21;  // about the 7000 of 32767 the game used before the setting existed
constexpr int kStickMax = 32767;
constexpr const wchar_t* kSection = L"controls";
constexpr const wchar_t* kKey = L"deadzone";
constexpr const char* kEnv = "HP2_DEADZONE";  // tests: wins over the file

inline int Clamp(int percent) { return std::clamp(percent, kMin, kMax); }

// "0".."40" (anything else: false); the value is clamped.
inline bool ParseEnv(const char* text, int& out) {
  if (!text || !*text) return false;
  char* end = nullptr;
  const long v = std::strtol(text, &end, 10);
  if (end == text || *end != '\0') return false;
  out = Clamp(static_cast<int>(std::clamp<long>(v, -1000, 1000)));
  return true;
}

// The dead zone in raw stick units.
inline int Threshold(int percent) { return Clamp(percent) * kStickMax / 100; }

// Rescales a raw stick value (-32768..32767) past the dead zone: 0 inside it, then linear up to the full travel, so there is no jump
// at the edge: out = (|v| - dz) / (max - dz) * max, with the sign of v. Monotonic and symmetric (-32768 counts as -32767).
inline int Rescale(int v, int percent) {
  const int dz = Threshold(percent);
  const int a = std::min(std::abs(v), kStickMax);
  if (a <= dz) return 0;
  const int out = static_cast<int>(static_cast<std::int64_t>(a - dz) * kStickMax / (kStickMax - dz));
  return v < 0 ? -out : out;
}

// The same as a 0..255 magnitude (one direction of a stick as a button's pressure).
inline int Amount255(int v, int percent) { return std::clamp(Rescale(v, percent) * 255 / kStickMax, 0, 255); }

}  // namespace deadzone
