// The player's input rules (audit wave W1b), with fake pads: which controller is used, its vibration.
#include "minitest.h"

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

MINITEST_MAIN()
