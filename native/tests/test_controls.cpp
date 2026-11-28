// Controls: which Modern-layout bindings are dropped while a race is running.
#include "minitest.h"

#include "../src/controls.h"

TEST(modern_a_does_not_accelerate_in_a_race) {
  CHECK(ctl::DropWhileRacing(ctl::kModern, ctl::kAccelerate, ctl::kA, true));
}

TEST(modern_a_still_accepts_outside_a_race) {
  CHECK(!ctl::DropWhileRacing(ctl::kModern, ctl::kAccelerate, ctl::kA, false));
}

TEST(modern_triggers_and_other_actions_are_kept_in_a_race) {
  CHECK(!ctl::DropWhileRacing(ctl::kModern, ctl::kAccelerate, ctl::kRT, true));
  CHECK(!ctl::DropWhileRacing(ctl::kModern, ctl::kBrake, ctl::kLT, true));
  CHECK(!ctl::DropWhileRacing(ctl::kModern, ctl::kHandbrake, ctl::kB, true));
}

TEST(classic_and_custom_are_unchanged) {
  CHECK(!ctl::DropWhileRacing(ctl::kClassic, ctl::kAccelerate, ctl::kA, true));
  CHECK(!ctl::DropWhileRacing(ctl::kPadCustom, ctl::kAccelerate, ctl::kA, true));
}

TEST(modern_preset_has_a_on_accelerate_and_rt) {
  const auto& pad = ctl::ModernPad().pad;
  CHECK_EQ(static_cast<int>(pad[ctl::kAccelerate][0]), static_cast<int>(ctl::kRT));
  CHECK_EQ(static_cast<int>(pad[ctl::kAccelerate][1]), static_cast<int>(ctl::kA));
}

MINITEST_MAIN()
