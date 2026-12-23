// The player's input rules (audit wave W1b), with fake pads: which controller is used, its vibration.
#include "minitest.h"

#include "../src/close_ask.h"
#include "../src/input_gate.h"
#include "../src/key_steer.h"
#include "../src/pad_device.h"

#include <vector>

namespace {
struct FakePads {
  bool connected[4] = {};
  ctl::PadState state[4] = {};
  int reads[4] = {};
  auto Get() {
    return [this](int slot, ctl::PadState& p) {
      ++reads[slot];
      if (!connected[slot]) return false;
      p = state[slot];
      return true;
    };
  }
};
}  // namespace

TEST(a_pad_in_another_slot_is_used) {
  FakePads f;
  f.connected[2] = true;
  f.state[2].buttons = 0x1000;
  paddev::Chooser c;
  ctl::PadState out;
  CHECK_EQ(c.Poll(0, f.Get(), out), 2);
  CHECK_EQ(static_cast<int>(out.buttons), 0x1000);
}

TEST(empty_slots_are_not_read_every_frame) {
  FakePads f;
  f.connected[0] = true;
  paddev::Chooser c;
  ctl::PadState out;
  for (std::uint64_t ms = 0; ms < 10000; ms += 16) c.Poll(ms, f.Get(), out);
  for (int i = 1; i < 4; ++i) CHECK(f.reads[i] >= 8 && f.reads[i] <= 16);  // about once a second each
  CHECK(f.reads[0] > 600);
}

TEST(plugging_out_and_in_moves_to_the_connected_pad) {
  FakePads f;
  f.connected[0] = true;
  paddev::Chooser c;
  ctl::PadState out;
  CHECK_EQ(c.Poll(0, f.Get(), out), 0);
  f.connected[0] = false;
  CHECK_EQ(c.Poll(16, f.Get(), out), -1);
  CHECK_EQ(static_cast<int>(out.buttons), 0);
  f.connected[3] = true;
  const unsigned before = c.Generation();
  int slot = -1;
  for (std::uint64_t ms = 32; ms < 1500 && slot < 0; ms += 16) slot = c.Poll(ms, f.Get(), out);
  CHECK_EQ(slot, 3);
  CHECK(c.Generation() != before);
}

TEST(a_used_pad_takes_over_from_an_idle_one_only) {
  FakePads f;
  f.connected[0] = f.connected[1] = true;
  paddev::Chooser c;
  ctl::PadState out;
  CHECK_EQ(c.Poll(0, f.Get(), out), 0);
  f.state[1].lx = 8000;  // drift
  CHECK_EQ(c.Poll(16, f.Get(), out), 0);
  f.state[1].rt = 255;
  CHECK_EQ(c.Poll(32, f.Get(), out), 1);
  f.state[0].buttons = 0x1000;  // both held: the one in use stays
  CHECK_EQ(c.Poll(48, f.Get(), out), 1);
}

TEST(a_stuck_or_drifting_input_never_takes_over) {
  FakePads f;
  f.connected[0] = f.connected[1] = true;
  f.state[1].rt = 255;  // stuck from the start
  paddev::Chooser c;
  ctl::PadState out;
  std::uint64_t ms = 0;
  auto poll = [&] { return c.Poll(ms += 16, f.Get(), out); };
  for (int i = 0; i < 10; ++i) CHECK_EQ(poll(), 0);
  for (int i = 0; i < 10; ++i) {  // a worn stick wandering about the threshold: one movement from rest, then never again
    f.state[1].lx = i & 1 ? 12000 : 17000;
    f.state[0].buttons = i == 0 ? 0x1000 : 0;
    CHECK_EQ(poll(), 0);
  }
  f.state[0].buttons = 0;
  CHECK_EQ(poll(), 0);
  f.state[1].buttons = 0x1000;  // a press on the same pad counts, whatever else is stuck on it
  CHECK_EQ(poll(), 1);
  f.state[1].buttons = 0;
  CHECK_EQ(poll(), 1);
  f.state[0].lx = -20000;  // a clear movement from rest moves back, although pad 1 still has its stuck inputs
  CHECK_EQ(poll(), 0);
}

TEST(a_stuck_input_on_the_first_pad_does_not_keep_the_players_pad_out) {
  FakePads f;
  f.connected[0] = f.connected[1] = true;
  f.state[0].lt = 255;
  paddev::Chooser c;
  ctl::PadState out;
  CHECK_EQ(c.Poll(0, f.Get(), out), 0);
  f.state[1].buttons = 0x1000;
  CHECK_EQ(c.Poll(16, f.Get(), out), 1);
}

TEST(a_replugged_pad_takes_over_with_a_new_press_only) {
  FakePads f;
  f.connected[0] = f.connected[1] = true;
  paddev::Chooser c;
  ctl::PadState out;
  std::uint64_t ms = 0;
  auto run = [&] {
    int slot = -1;
    for (int i = 0; i < 100; ++i) slot = c.Poll(ms += 16, f.Get(), out);
    return slot;
  };
  CHECK_EQ(run(), 0);
  f.connected[1] = false;
  CHECK_EQ(run(), 0);
  f.connected[1] = true;
  f.state[1].buttons = 0x1000;  // held while it is plugged in
  CHECK_EQ(run(), 0);
  f.state[1].buttons = 0;
  CHECK_EQ(run(), 0);
  f.state[1].buttons = 0x1000;
  CHECK_EQ(run(), 1);
}

TEST(rumble_stops_the_pad_being_left_and_reaches_a_replugged_one) {
  struct Sent { int slot; int left; };
  std::vector<Sent> log;
  bool ok = true;
  auto send = [&](int slot, rumble::XInputSpeeds s) {
    log.push_back({slot, s.left});
    return ok;
  };
  paddev::Rumbler r;
  const rumble::XInputSpeeds on{100, 0};
  r.Update(0, 1, on, send);
  r.Update(0, 1, on, send);
  CHECK_EQ(static_cast<int>(log.size()), 1);  // only on change
  r.Update(1, 2, on, send);
  CHECK_EQ(static_cast<int>(log.size()), 3);
  CHECK_EQ(log[1].slot, 0);
  CHECK_EQ(log[1].left, 0);
  CHECK_EQ(log[2].slot, 1);
  r.Update(1, 3, on, send);  // replugged in the same slot: sent again
  CHECK_EQ(static_cast<int>(log.size()), 4);
  ok = false;
  r.Update(1, 3, {50, 0}, send);
  ok = true;
  r.Update(1, 3, {50, 0}, send);  // a failed send is tried again
  CHECK_EQ(static_cast<int>(log.size()), 6);
}

TEST(no_pad_input_without_focus_and_held_buttons_wait_for_release) {
  padgate::FocusGate g;
  ctl::PadState p;
  p.buttons = 0x1000;
  p.rt = 255;
  p.lx = 20000;
  CHECK_EQ(static_cast<int>(g.Filter(p, true).buttons), 0x1000);
  const ctl::PadState off = g.Filter(p, false);
  CHECK(off.buttons == 0 && off.rt == 0 && off.lx == 0);
  p.buttons = 0x3000;  // pressed while away
  ctl::PadState back = g.Filter(p, true);
  CHECK(back.buttons == 0 && back.rt == 0 && back.lx == 20000);
  p.buttons = 0x1000;
  p.rt = 0;
  CHECK_EQ(static_cast<int>(g.Filter(p, true).buttons), 0);
  p.buttons = 0x3000;  // B pressed again after its release, A still held from before
  p.rt = 255;
  back = g.Filter(p, true);
  CHECK(back.buttons == 0x2000 && back.rt == 255);
}

TEST(the_sticks_are_centred_while_the_menu_is_open) {
  std::uint8_t axes[4] = {0x00, 0xFF, 0x12, 0x34};
  padgate::CentreWhileMenu(false, axes);
  CHECK_EQ(static_cast<int>(axes[2]), 0x12);
  padgate::CentreWhileMenu(true, axes);
  for (std::uint8_t a : axes) CHECK_EQ(static_cast<int>(a), 0x7F);
}

TEST(keyboard_steering_takes_the_same_game_time_at_any_step) {
  keysteer::Ramp a, b;
  for (int i = 0; i < 6; ++i) a.Step(1, 1.0f / 60);
  for (int i = 0; i < 3; ++i) b.Step(1, 1.0f / 30);
  CHECK(std::abs(a.value - b.value) < 0.001f);
  CHECK(a.value > 0.39f && a.value < 0.41f);
  for (int i = 0; i < 20; ++i) a.Step(1, 1.0f / 60);
  CHECK_EQ(static_cast<int>(keysteer::Axis(a.value)), 0xFF);
  CHECK(a.Step(-1, 1.0f / 60) < 0);  // the other way starts from the centre
  for (int i = 0; i < 10; ++i) a.Step(0, 1.0f / 60);
  CHECK_EQ(static_cast<int>(keysteer::Axis(a.value)), 0x7F);
  CHECK_EQ(static_cast<int>(keysteer::Axis(-1.0f)), 0);
}

TEST(keyboard_steering_modes) {
  auto run = [](int mode, bool racing, std::uint16_t keys, int& bits, int& x) {
    keysteer::Ramp r;
    std::uint16_t pressed = keys;
    std::uint8_t stick = 0x7F;
    keysteer::Apply(mode, racing, 1.0f / 60, r, pressed, stick);
    bits = pressed;
    x = stick;
  };
  int bits = 0, x = 0;
  run(keysteer::kSmooth, true, keysteer::kRightBit | 0x4000, bits, x);
  CHECK(bits == 0x4000 && x > 0x7F && x < 0xA0);
  run(keysteer::kSmooth, false, keysteer::kRightBit, bits, x);  // menus as before
  CHECK(bits == keysteer::kRightBit && x == 0xFF);
  run(keysteer::kInstant, true, keysteer::kLeftBit, bits, x);
  CHECK(bits == keysteer::kLeftBit && x == 0x00);
  run(keysteer::kButtons, true, keysteer::kLeftBit, bits, x);
  CHECK(bits == keysteer::kLeftBit && x == 0x7F);
  CHECK_EQ(static_cast<int>(keysteer::ScriptedKeys("left@1-2,right@3-4", 1.5)), static_cast<int>(keysteer::kLeftBit));
  CHECK_EQ(static_cast<int>(keysteer::ScriptedKeys("left@1-2,right@3-4", 2.5)), 0);
}

TEST(closing_asks_only_while_a_driven_race_is_unsaved) {
  closeask::Progress p;
  p.Tick(false, 0);
  CHECK(!p.AtRisk());
  p.Tick(true, 0);
  p.Tick(false, 0);
  CHECK(p.AtRisk());
  p.Tick(false, 1);  // the game saved
  CHECK(!p.AtRisk());
  p.Tick(false, 1);
  CHECK(!p.AtRisk());
  CHECK(closeask::Ask(true, true, false));
  CHECK(!closeask::Ask(true, true, true));    // a second request closes
  CHECK(!closeask::Ask(true, false, false));  // nothing to lose
  CHECK(!closeask::Ask(false, true, false));  // no menu to ask with
}

MINITEST_MAIN()
