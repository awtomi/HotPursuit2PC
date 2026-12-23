// Closing the window with progress that may not be saved (audit E6): when to show the F1 menu's "Quit to Windows?" first. Pure.
#pragma once

namespace closeask {

// Progress is at risk once a race was driven, until the game writes its memory card again.
class Progress {
 public:
  // cardWrites: files the card server has put in place so far (mc::CommittedWrites).
  void Tick(bool racing, unsigned cardWrites) {
    if (cardWrites != writes_) atRisk_ = false;
    writes_ = cardWrites;
    if (racing) atRisk_ = true;
  }
  bool AtRisk() const { return atRisk_; }

 private:
  bool atRisk_ = false;
  unsigned writes_ = 0;
};

// Only for the player's own close (title bar, Alt+F4, taskbar: SC_CLOSE). A second one while the question is up closes. Without a
// menu to ask with (software renderer, lost graphics device) the window closes at once.
inline bool Ask(bool menuAvailable, bool progressAtRisk, bool questionShowing) { return menuAvailable && progressAtRisk && !questionShowing; }

}  // namespace closeask
