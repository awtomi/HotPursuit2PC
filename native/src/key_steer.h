// Keyboard steering in a race (audit E4). The keys used to put the left stick at full lock at once; by default it now moves there
// over a short time, measured in game seconds (the same at 30 and 60 FPS). Pad steering does not pass through here. Pure, unit-tested.
#pragma once
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <string>

namespace keysteer {

// hp2native.ini [controls] keyboard_steering
enum Mode : int {
  kInstant = 0,  // as before: the direction button and full lock at once
  kSmooth = 1,   // default: the stick moves to full lock over kRiseSeconds; the direction button is not sent
  kButtons = 2,  // the direction button only, stick centred: the game's own digital steering
};

constexpr float kRiseSeconds = 0.25f;  // centre to full lock
constexpr float kFallSeconds = 0.12f;  // full lock back to the centre
constexpr std::uint16_t kRightBit = 0x0020, kLeftBit = 0x0080;  // PS2 pad bits, libpad order

struct Ramp {
  float value = 0;  // -1 full left .. 1 full right
  float Step(int direction, float seconds) {
    if (direction == 0) {
      const float back = seconds / kFallSeconds;
      value = std::abs(value) <= back ? 0.0f : value - std::copysign(back, value);
    } else {
      const float held = value * static_cast<float>(direction) > 0 ? std::abs(value) : 0.0f;  // the other way: from the centre
      value = static_cast<float>(direction) * std::fmin(1.0f, held + seconds / kRiseSeconds);
    }
    return value;
  }
};

inline std::uint8_t Axis(float value) {  // 0 left, 0x7F centre, 0xFF right
  return static_cast<std::uint8_t>(127 + std::lround(value * (value >= 0 ? 128.0f : 127.0f)));
}

// `pressed` holds the keyboard's buttons only; `seconds` is the game time since the last call. Menus keep the old behaviour.
inline void Apply(int mode, bool racing, float seconds, Ramp& ramp, std::uint16_t& pressed, std::uint8_t& stickX) {
  const bool left = (pressed & kLeftBit) != 0, right = (pressed & kRightBit) != 0;
  const int direction = (right ? 1 : 0) - (left ? 1 : 0);
  if (!racing || mode == kInstant) {
    ramp.value = static_cast<float>(direction);  // (a key held at the start of the race stays where it was)
    if (right) stickX = 0xFF;
    if (left) stickX = 0x00;
    return;
  }
  if (mode == kButtons) {
    ramp.value = 0;
    return;
  }
  const float v = ramp.Step(direction, seconds);
  if (v != 0) stickX = Axis(v);
  pressed = static_cast<std::uint16_t>(pressed & ~(kLeftBit | kRightBit));
}

// Tests (HP2_KEY_STEER="left@10-12,right@14-15", game seconds): the direction keys held at `now`, as PS2 bits.
inline std::uint16_t ScriptedKeys(const std::string& spec, double now) {
  std::uint16_t bits = 0;
  for (std::size_t i = 0; i < spec.size();) {
    const std::size_t end = spec.find(',', i), stop = end == std::string::npos ? spec.size() : end;
    const std::string item = spec.substr(i, stop - i);
    const std::size_t at = item.find('@'), dash = item.find('-');
    if (at != std::string::npos && dash != std::string::npos && now >= std::atof(item.c_str() + at + 1) && now < std::atof(item.c_str() + dash + 1)) {
      if (item.compare(0, at, "left") == 0) bits |= kLeftBit;
      if (item.compare(0, at, "right") == 0) bits |= kRightBit;
    }
    i = stop + 1;
  }
  return bits;
}

}  // namespace keysteer
