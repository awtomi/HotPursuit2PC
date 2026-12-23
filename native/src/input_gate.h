// When the game does not take the player's controller input (audit E2 / E3). Pure, tested with fake pads.
#pragma once
#include "controls.h"

#include <cstdint>

namespace padgate {

constexpr int kTriggerHeld = 40;  // as controls.cpp counts a trigger pull

// E2: while the window is not in focus the pad is neutral. Back in focus, the buttons and triggers already held stay ignored until
// they are released (what was pressed for another program does nothing here); the sticks are live at once.
class FocusGate {
 public:
  ctl::PadState Filter(const ctl::PadState& raw, bool focused) {
    if (!focused) {
      blocked_ = true;
      return ctl::PadState{};
    }
    if (blocked_) {
      blocked_ = false;
      buttons_ = raw.buttons;
      lt_ = raw.lt > kTriggerHeld;
      rt_ = raw.rt > kTriggerHeld;
    }
    buttons_ = static_cast<std::uint16_t>(buttons_ & raw.buttons);
    lt_ = lt_ && raw.lt > kTriggerHeld;
    rt_ = rt_ && raw.rt > kTriggerHeld;
    ctl::PadState p = raw;
    p.buttons = static_cast<std::uint16_t>(p.buttons & ~buttons_);
    if (lt_) p.lt = 0;
    if (rt_) p.rt = 0;
    return p;
  }

 private:
  bool blocked_ = false, lt_ = false, rt_ = false;
  std::uint16_t buttons_ = 0;
};

// E3: while the F1 menu is open the game gets centred sticks (axes: right x, right y, left x, left y), so the car does not keep turning.
inline void CentreWhileMenu(bool menuOpen, std::uint8_t (&axes)[4]) {
  if (menuOpen)
    for (std::uint8_t& a : axes) a = 0x7F;
}

}  // namespace padgate
