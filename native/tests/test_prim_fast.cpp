// The rules of the per-primitive shortcuts (prim_fast.h, report 97): when the open batch's key may be kept, the switches, and what
// a check logs.
#include <cstdint>

#include "minitest.h"
#include "prim_fast.h"

using primfast::SameBatch;

TEST(batch_key_is_kept_only_when_everything_holds) {
  CHECK(SameBatch(true, true, 7, 7, 2.f, 2.f));
  CHECK(!SameBatch(false, true, 7, 7, 2.f, 2.f));  // the state, texture, scale or an epoch changed
  CHECK(!SameBatch(true, false, 7, 7, 2.f, 2.f));  // the batch was drawn: the key is stored again
  CHECK(!SameBatch(true, true, 8, 7, 2.f, 2.f));   // the memo was filled anew
  CHECK(!SameBatch(true, true, 7, 0, 2.f, 2.f));   // the batch's key came from a primitive that was not memoised
  CHECK(!SameBatch(true, true, 7, 7, 1.f, 2.f));   // the vertices' depth picked other taps
}

TEST(taps_are_compared_bit_for_bit) {
  CHECK(!SameBatch(true, true, 1, 1, 0.f, -0.f));  // (memcmp of the constants tells them apart)
  CHECK(SameBatch(true, true, 1, 1, -1.f, -1.f));
}

TEST(switches_read_as_numbers) {
  CHECK(primfast::SwitchedOn(nullptr, true));
  CHECK(!primfast::SwitchedOn(nullptr, false));
  CHECK(!primfast::SwitchedOn("0", true));
  CHECK(primfast::SwitchedOn("1", false));
}

TEST(a_check_logs_the_first_one_and_the_first_mismatches) {
  primfast::Check c;
  CHECK(c.Count(true));
  CHECK(!c.Count(true));
  int logged = 0;
  for (int i = 0; i < 30; ++i) logged += c.Count(false) ? 1 : 0;
  CHECK(logged == 20);
  CHECK(c.checked == 32);
  CHECK(c.mismatches == 30);
}

MINITEST_MAIN()
