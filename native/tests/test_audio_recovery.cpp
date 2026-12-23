// The audio output's recovery decisions (audio_recovery.h), with made-up times: no device is needed.
#include "audio_recovery.h"
#include "minitest.h"

using namespace audiorec;

TEST(opening_is_tried_at_once_and_then_at_a_bounded_rate) {
  Output o;
  CHECK(o.TryNow(5));
  o.Attempted(false, 1000);
  CHECK(!o.Open());
  int tries = 0;
  for (std::uint64_t ms = 1000; ms <= 11000; ms += 10)
    if (o.TryNow(ms)) {
      o.Attempted(false, ms);
      ++tries;
    }
  CHECK_EQ(tries, 5);
  o.Attempted(true, 20000);
  CHECK(o.Open() && !o.TryNow(100000));
  o.Closed();
  CHECK(o.TryNow(100000));  // open for long: again at once
  o.Attempted(true, 200000);
  o.Closed();
  CHECK(!o.TryNow(200100));  // lost right after opening: not before the pause is over
  CHECK(o.TryNow(202000));
}

TEST(a_full_queue_that_stops_moving_is_a_dead_device) {
  Stall s;
  s.Reset(0);
  std::uint64_t done = 0;
  for (std::uint64_t ms = 0; ms < 10000; ms += 5) CHECK(!s.Dead(true, ++done, ms));
  for (std::uint64_t ms = 10000; ms < 11000; ms += 5) CHECK(!s.Dead(true, done, ms));
  CHECK(s.Dead(true, done, 11500));
  CHECK(!s.Dead(false, done, 20000));  // a queue with room is being filled, not stuck
  CHECK(!s.Dead(true, done, 21000));
  CHECK(s.Dead(true, done, 21500));
}

TEST(the_silent_mix_runs_at_the_real_rate_and_drops_a_backlog) {
  SilentClock c;
  c.Start(1000000);
  std::uint64_t buffers = 0;
  for (std::uint64_t us = 1000000; us <= 11000000; us += 10000) buffers += c.Due(us, 48000, 256);
  CHECK_EQ(buffers, 1875ull);  // 10 s of 256-frame buffers at 48 kHz
  CHECK_EQ(c.Due(71000000, 48000, 256), kMostSilent);  // held up for a minute: about a second, the rest is gone
  CHECK_EQ(c.Due(71000000, 48000, 256), 0u);
  CHECK(c.Due(71010000, 48000, 256) <= 2u);
}

TEST(only_a_known_change_of_default_device_counts) {
  CHECK(DefaultMoved(L"speakers", L"headset"));
  CHECK(!DefaultMoved(L"speakers", L"speakers"));
  CHECK(!DefaultMoved(L"speakers", L""));  // none: the device's own error says so
  CHECK(!DefaultMoved(L"", L"headset"));
}

TEST(the_loss_switch) {
  Simulated off = Simulated::Parse(nullptr);
  CHECK(!off.LosesNow(1000) && !off.Refuses(1000));
  CHECK(!Simulated::Parse("x").LosesNow(1000));
  Simulated once = Simulated::Parse("12");
  CHECK(!once.LosesNow(11.9));
  CHECK(once.LosesNow(12.1));
  CHECK(!once.LosesNow(13));
  CHECK(!once.Refuses(12.1));
  Simulated away = Simulated::Parse("0:8");
  CHECK(away.Refuses(0) && away.Refuses(7.9) && !away.Refuses(8));
}

MINITEST_MAIN()
