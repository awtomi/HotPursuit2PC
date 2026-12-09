// Volume sliders (Master / Music / Effects / Radio): pure helpers shared by the mixer, the F1 menu, the launcher and the tests.
// Header only. Percent 0..100 (no boost above unity); the stored keys live in hp2native.ini [audio].
#pragma once
#include <algorithm>
#include <cstdint>
#include <cstdlib>

namespace audiogain {

constexpr int kMin = 0, kMax = 100, kDefault = 100, kStep = 5;
// hp2native.ini section [audio]; the environment variables win (tests): HP2_VOL_MASTER / MUSIC / FX / RADIO (0-100).
constexpr const wchar_t* kSection = L"audio";
constexpr const wchar_t* kKeys[4] = {L"master", L"music", L"effects", L"radio"};
constexpr const char* kEnv[4] = {"HP2_VOL_MASTER", "HP2_VOL_MUSIC", "HP2_VOL_FX", "HP2_VOL_RADIO"};

struct Volumes {  // percent 0..100 each
  int master = kDefault, music = kDefault, effects = kDefault, radio = kDefault;
  int* Field(int i) { return i == 0 ? &master : i == 1 ? &music : i == 2 ? &effects : &radio; }  // kKeys order
};

inline int Clamp(int percent) { return std::clamp(percent, kMin, kMax); }

// Perceptual curve: 0 % = silence, 100 % = unity, x^2 in between (monotonic).
inline float GainFromPercent(int percent) {
  const float x = static_cast<float>(Clamp(percent)) / 100.0f;
  return x * x;
}

// The gain at sample `f` of a buffer of `frames` samples that moves linearly from `from` (the previous buffer's end) to `to`:
// f = 0 is `from`, f = frames is `to`, so consecutive buffers join without a step (no zipper noise).
inline float RampAt(float from, float to, std::uint32_t f, std::uint32_t frames) {
  return frames == 0 ? to : from + (to - from) * (static_cast<float>(f) / static_cast<float>(frames));
}

// An environment value: false when unset or empty; otherwise `percent` is the clamped number.
inline bool ParseEnv(const char* text, int& percent) {
  if (!text || !*text) return false;
  percent = Clamp(std::atoi(text));
  return true;
}

}  // namespace audiogain
