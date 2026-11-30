// Side bars (ADR 0019): which columns are the content, with hysteresis, and the centring of off-centre content.
#include "minitest.h"
#include "side_bars.h"

namespace {
constexpr int kCols = 640, kArea0 = 80, kArea1 = 560;  // the front end's 4:3 area in its 16:9 frame
void Feed(sidebars::State& s, int m0, int m1, int frames, bool full = false) {
  for (int i = 0; i < frames; ++i) sidebars::Update(s, m0, m1, full, kCols, kArea0, kArea1);
}
}  // namespace

TEST(bars_appear_after_two_frames_and_start_fresh) {
  sidebars::State s;
  Feed(s, 80, 560, 1);
  CHECK(!s.on);
  Feed(s, 80, 560, 1);
  CHECK(s.on);
  CHECK(s.fresh);
  CHECK_EQ(s.x0, 80);
  CHECK_EQ(s.x1, 560);
  CHECK_EQ(s.shift, 0);
  Feed(s, 80, 560, 1);
  CHECK(!s.fresh);
}

TEST(elements_past_the_4_3_area_do_not_move_the_bars) {
  sidebars::State s;
  Feed(s, 80, 572, 5);  // a menu bar that sticks out to the right
  CHECK(s.on);
  CHECK_EQ(s.x1, 560);
}

TEST(narrower_content_waits_before_the_bars_move_in) {
  sidebars::State s;
  Feed(s, 80, 560, 3);
  Feed(s, 96, 560, sidebars::kNarrow - 1);  // a highlight gone from the edge for less than the wait
  CHECK_EQ(s.x0, 80);
  Feed(s, 80, 560, 1);
  Feed(s, 96, 560, sidebars::kNarrow);  // (counted again from the start)
  CHECK_EQ(s.x0, 96);
}

TEST(dark_frames_keep_the_bars_and_a_race_removes_them) {
  sidebars::State s;
  Feed(s, 80, 560, 3);
  Feed(s, 640, 0, 30);  // a fade to black
  CHECK(s.on);
  Feed(s, 300, 340, 30);  // only a small logo
  CHECK(s.on);
  CHECK_EQ(s.x0, 80);
  Feed(s, 0, 640, 5);  // a menu element sliding out to the side: the bars stay
  CHECK(s.on);
  CHECK_EQ(s.x1, 560);
  Feed(s, 0, 640, 2, true);  // a race picture: content to the sides on every row
  CHECK(!s.on);
  Feed(s, 4, 636, 30);  // a race picture with dark sides never turns them on
  CHECK(!s.on);
}

TEST(content_short_of_one_side_is_centred) {
  sidebars::State s;
  Feed(s, 80, 552, 3);  // the EA logo: drawn 8 columns to the left, its first columns cut off
  CHECK(s.on);
  CHECK_EQ(s.shift, 8);
  sidebars::State t;
  Feed(t, 84, 560, 3);
  CHECK_EQ(t.shift, -4);
  sidebars::State u;
  Feed(u, 80, 400, 3);  // much narrower: a layout of its own, left where it is
  CHECK_EQ(u.shift, 0);
  sidebars::State movie;  // a movie's content is not clamped to the area, but centred the same way
  for (int i = 0; i < 3; ++i) sidebars::Update(movie, 80, 552, false, kCols, kArea0, kArea1, false);
  CHECK_EQ(movie.shift, 8);
  sidebars::State wide;
  for (int i = 0; i < 3; ++i) sidebars::Update(wide, 60, 580, false, kCols, kArea0, kArea1, false);
  CHECK_EQ(wide.x0, 60);
  CHECK_EQ(wide.shift, 0);
}

// The EA logo's tail: its fading picture (still the logo's columns, or the whole area) holds the bars; black or a sliver ends it.
TEST(movie_tail_ends_only_when_the_picture_is_gone) {
  CHECK(!sidebars::TailGone(80, 552, kCols));  // the logo, fading
  CHECK(!sidebars::TailGone(80, 560, kCols));  // re-measured as the whole area: still up
  CHECK(sidebars::TailGone(0, 0, kCols));      // black
  CHECK(sidebars::TailGone(300, 340, kCols));  // a sliver
}

MINITEST_MAIN()
