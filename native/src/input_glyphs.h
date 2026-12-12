// Which controls legend to show (the buttons of the device in use) and which glyph each action or menu role gets.
// Shared by the launcher and the in-game settings overlay. The mapping is plain data (unit-tested, no drawing); the
// pictures are drawn by hp2style::DrawGlyph with our own shapes (no image files, no platform button art).
// Device detection: XInput slots 0-3, looked up at most about once a second (a controller plugged in or pulled out
// switches the legend within that time).
#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "controls.h"

namespace glyphs {

enum class Device { Keyboard, Pad };

enum class Kind {
  Key,                           // a key cap with `label`
  FaceA, FaceB, FaceX, FaceY,    // coloured circle with the letter
  LB, RB, LT, RT,                // rounded rectangle with the name
  Start, Back,                   // small round button: menu lines / two windows
  DPad,                          // a cross; `dirs` are the arms that are lit
  StickL, StickR,                // circle with L / R; `label` may carry an arrow
};

constexpr int kUp = 1, kDown = 2, kLeft = 4, kRight = 8;  // DPad `dirs`

struct Glyph {
  Kind kind = Kind::Key;
  std::wstring label;  // Key: the key name; sticks: optional direction arrow; others empty
  int dirs = 0;        // DPad: kUp | kDown | kLeft | kRight
  bool operator==(const Glyph& o) const { return kind == o.kind && label == o.label && dirs == o.dirs; }
};

// The glyph of a controller input / a key.
Glyph FromSource(int ctlSource);
Glyph FromKey(std::uint16_t vk);

// The glyph of an action under the layouts of `cfg` for `device`: the first binding that is set (or the one in `slot`,
// 0 or 1, when slot >= 0). Empty vector when nothing is bound.
std::vector<Glyph> ForAction(Device device, const ctl::Config& cfg, int action, int slot = -1);

// What the menus of the launcher and of the in-game overlay say, by role. Their keys and buttons are fixed
// (arrows, Enter, Esc, PgUp/PgDn; D-pad, A, B, LB/RB, Start). Empty when the device has no such control.
// Tabs: the pair that switches the tab strip of the F1 overlay and the launcher's rail (pad LB/RB, keyboard Q/E).
enum class Role { Select, Change, Accept, Back, Pages, Apply, Play, Tabs };
std::vector<Glyph> ForRole(Device device, Role role);

// Detection. Pad = a controller answers on one of XInput slots 0-3.
using ProbeFn = bool (*)();
class Detector {
 public:
  explicit Detector(std::uint64_t intervalMs = 1000) : interval_(intervalMs) {}
  // The probe runs at most once per interval (and on the first call); in between the last answer stands.
  Device Get(std::uint64_t nowMs, ProbeFn probe);

 private:
  std::uint64_t interval_, last_ = 0;
  bool have_ = false, pad_ = false;
};

// XInput slot 0-3 of the first connected controller, -1 when none (loads XInput on first use).
int ProbePadSlot();
bool ProbePad();
// The device in use now, rechecked about once a second (any thread).
Device Current();

}  // namespace glyphs
