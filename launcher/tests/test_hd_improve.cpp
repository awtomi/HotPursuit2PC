// hd_improve.h: when "Improve textures" is offered and the room it asks for.
#include "hd_improve.h"
#include "minitest.h"

using namespace hdimprove;

TEST(offered_until_the_pack_is_made_with_the_tool) {
  State s;
  CHECK(Offer(s));  // nothing installed
  s.haveTool = true;
  CHECK(Offer(s));  // installed, but no pack yet (a cancelled generation: the next press goes on)
  s.generated = true;
  CHECK(!Offer(s));  // made, nothing weak
  s.scaleChanged = true;
  CHECK(Offer(s));
  s.scaleChanged = false;
  s.methodChanged = true;
  CHECK(Offer(s));
  s.methodChanged = false;
  s.lowQuality = 3;
  CHECK(Offer(s));
  s.haveTool = false;
  s.lowQuality = 0;
  CHECK(Offer(s));  // a pack made with the built-in filter
}

TEST(old_logos_are_offered_until_they_are_made) {
  State s;
  s.haveTool = s.generated = true;
  s.oldLogos = LogosDue(true, false, 5);  // a pack from before the logo method
  CHECK_EQ(s.oldLogos, 5u);
  CHECK(Offer(s));
  s.oldLogos = LogosDue(true, false, 0);  // made again, a fresh or 0.6.0 pack, a disc without the logos
  CHECK(!Offer(s));
  CHECK_EQ(LogosDue(true, true, 5), 0u);   // UI slot built-in (world on the tool or not): the run would not remake them
  CHECK_EQ(LogosDue(false, false, 5), 0u);  // no pack yet: the ordinary offer, without the note
}

TEST(nothing_is_offered_in_real_time_or_at_1x) {
  State s;
  s.haveTool = s.generated = true;
  s.oldLogos = 5;
  s.realTime = true;
  CHECK(!Offer(s));
  s.realTime = false;
  s.original = true;
  CHECK(!Offer(s));
  s.original = s.haveTool = false;  // without Real-ESRGAN the press leads to the download question
  CHECK(Offer(s));
}

TEST(disk_room_for_the_tool_and_the_pack) {
  const std::uint64_t hd = 4 * diskneed::kGB;
  CHECK(Fits(kToolBytes, hd, false, hd));
  CHECK(!Fits(kToolBytes - 1, hd, false, hd));
  CHECK(!Fits(kToolBytes, hd - 1, false, hd));
  CHECK(!Fits(hd, hd, true, hd));  // one drive holds both
  CHECK(Fits(hd + kToolBytes, hd + kToolBytes, true, hd));
  CHECK(Fits(diskneed::kUnknownFree, diskneed::kUnknownFree, true, hd));  // Windows cannot tell: try
}

MINITEST_MAIN()
