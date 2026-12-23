// The controller the game uses, out of the four XInput slots (audit I1 / I14), shared by the race pad (PadPoll), the F1 menu and the
// vibration. The logic is pure (the reads are passed in, so tests use fake pads); SharedPad at the end binds it to XInput.
#pragma once
#include "controls.h"
#include "rumble.h"

#include <windows.h>

#include <cstdint>
#include <cstdlib>
#include <mutex>

namespace paddev {

constexpr int kSlots = 4;
// XInputGetState on an empty slot can stall for milliseconds: one empty slot is asked per step, so each about once a second.
constexpr std::uint64_t kProbeStepMs = 250;

// One bit per input (buttons, triggers, each stick direction) that is past the given stick and trigger levels.
inline std::uint32_t Inputs(const ctl::PadState& p, int stick, int trigger) {
  std::uint32_t bits = p.buttons;
  std::uint32_t bit = 0x10000;
  auto add = [&](bool on) {
    if (on) bits |= bit;
    bit <<= 1;
  };
  add(p.lt > trigger);
  add(p.rt > trigger);
  for (const int v : {static_cast<int>(p.lx), static_cast<int>(p.ly), static_cast<int>(p.rx), static_cast<int>(p.ry)}) {
    add(v > stick);
    add(v < -stick);
  }
  return bits;
}

// Tells a deliberate input from a stuck or drifting one: an input counts once it goes well past its rest position after
// having been seen at rest, and until it comes back there. What is already held when the pad appears never counts.
class Intent {
 public:
  // True when something was newly pressed or moved since the last call.
  bool Update(const ctl::PadState& p) {
    const std::uint32_t pressed = Inputs(p, 16000, 100), away = Inputs(p, 8000, 30);
    const std::uint32_t fresh = pressed & armed_;
    armed_ = (armed_ | ~away) & ~pressed;
    live_ = (live_ | fresh) & away;
    held_ = (live_ & pressed) != 0;
    return fresh != 0;
  }
  bool Held() const { return held_; }  // a deliberate input is being held now
  void Forget() { *this = Intent{}; }  // the pad is gone

 private:
  std::uint32_t armed_ = 0, live_ = 0;
  bool held_ = false;
};

// Keeps the pad in use while it answers. When it is gone the lowest connected slot takes over; while nothing is deliberately held
// on it, a fresh press or movement on another connected pad moves over to that one (a virtual or forgotten pad in an earlier slot
// does not leave the player's own one dead, and a stuck input takes nothing over).
class Chooser {
 public:
  // get(slot, state): false when the slot has no controller. Returns the slot in use (its state in `out`), or -1.
  template <class Get>
  int Poll(std::uint64_t nowMs, Get get, ctl::PadState& out) {
    ctl::PadState states[kSlots];
    bool probed = false;
    for (int i = 0; i < kSlots; ++i) {
      if (!first_ && !connected_[i]) continue;
      const bool ok = get(i, states[i]);
      if (first_ && ok) ++generation_;
      connected_[i] = ok;
    }
    if (first_) {
      first_ = false;
      nextProbe_ = nowMs + kProbeStepMs;
    } else if (nowMs >= nextProbe_) {
      for (int n = 0; n < kSlots && !probed; ++n) {
        const int i = cursor_;
        cursor_ = (cursor_ + 1) % kSlots;
        if (connected_[i]) continue;
        probed = true;
        if (get(i, states[i])) {
          connected_[i] = true;
          ++generation_;  // (plugged in: the vibration is sent again)
        }
      }
      nextProbe_ = nowMs + kProbeStepMs;
    }
    bool fresh[kSlots] = {};
    for (int i = 0; i < kSlots; ++i) {
      if (connected_[i]) fresh[i] = intent_[i].Update(states[i]);
      else intent_[i].Forget();
    }
    int next = active_ >= 0 && connected_[active_] ? active_ : -1;
    if (next >= 0 && !intent_[next].Held())
      for (int i = 0; i < kSlots; ++i)
        if (i != next && fresh[i]) {
          next = i;
          break;
        }
    for (int i = 0; i < kSlots && next < 0; ++i)
      if (connected_[i]) next = i;
    if (next != active_) {
      active_ = next;
      ++generation_;
    }
    out = active_ >= 0 ? states[active_] : ctl::PadState{};
    return active_;
  }
  int Slot() const { return active_; }
  // Changes when the slot in use changes or a controller is plugged in.
  unsigned Generation() const { return generation_; }

 private:
  bool first_ = true, connected_[kSlots] = {};
  int active_ = -1, cursor_ = 0;
  unsigned generation_ = 0;
  std::uint64_t nextProbe_ = 0;
  Intent intent_[kSlots];
};

// Vibration on the slot in use: sent on change, to a new or replugged pad again, and again after a failed send; the slot being left
// is stopped.
class Rumbler {
 public:
  // send(slot, speeds): false when the controller did not take it.
  template <class Send>
  void Update(int slot, unsigned generation, rumble::XInputSpeeds speeds, Send send) {
    if (sentSlot_ >= 0 && sentSlot_ != slot) {
      send(sentSlot_, rumble::XInputSpeeds{});
      sentSlot_ = -1;
    }
    if (slot < 0) return;
    if (slot == sentSlot_ && generation == sentGeneration_ && speeds.left == last_.left && speeds.right == last_.right) return;
    if (!send(slot, speeds)) return;
    sentSlot_ = slot;
    sentGeneration_ = generation;
    last_ = speeds;
  }
  int SentSlot() const { return sentSlot_; }

 private:
  int sentSlot_ = -1;
  unsigned sentGeneration_ = 0;
  rumble::XInputSpeeds last_;
};

// The process's controller. Thread-safe: the game thread and the window thread (F1 menu) both read it.
class SharedPad {
 public:
  // The controller in use now; false when there is none.
  bool Read(ctl::PadState& out) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!get_) return false;
    return chooser_.Poll(GetTickCount64(), [this](int slot, ctl::PadState& p) {
      struct { DWORD packet; WORD buttons; BYTE lt, rt; SHORT lx, ly, rx, ry; } st = {};
      if (get_(static_cast<DWORD>(slot), &st) != 0) return false;
      p = {st.buttons, st.lt, st.rt, st.lx, st.ly, st.rx, st.ry};
      return true;
    }, out) >= 0;
  }
  void Rumble(rumble::XInputSpeeds speeds) {
    std::lock_guard<std::mutex> lock(mutex_);
    rumbler_.Update(chooser_.Slot(), chooser_.Generation(), speeds, [this](int slot, rumble::XInputSpeeds s) { return Send(slot, s); });
  }
  void StopRumble() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (rumbler_.SentSlot() >= 0) Send(rumbler_.SentSlot(), {});
  }

 private:
  using GetFn = DWORD(WINAPI*)(DWORD, void*);
  using SetFn = DWORD(WINAPI*)(DWORD, void*);
  bool Send(int slot, rumble::XInputSpeeds s) {
    struct { WORD left, right; } v = {s.left, s.right};
    return set_ && set_(static_cast<DWORD>(slot), &v) == 0;
  }
  GetFn get_ = nullptr;
  SetFn set_ = nullptr;
  std::mutex mutex_;
  Chooser chooser_;
  Rumbler rumbler_;

 public:
  SharedPad() {
    if (std::getenv("HP2_NO_INPUT")) return;  // test runs: the real controller is never touched
    HMODULE m = LoadLibraryW(L"xinput1_4.dll");
    if (!m) m = LoadLibraryW(L"xinput9_1_0.dll");
    if (!m) return;
    get_ = reinterpret_cast<GetFn>(GetProcAddress(m, "XInputGetState"));
    set_ = reinterpret_cast<SetFn>(GetProcAddress(m, "XInputSetState"));
  }
};

inline SharedPad& Pad() {
  static SharedPad* pad = new SharedPad;  // (never destroyed: the exit handler stops the vibration through it)
  return *pad;
}

}  // namespace paddev
