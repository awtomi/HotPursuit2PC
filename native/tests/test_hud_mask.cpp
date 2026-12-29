// The sharpening pass (ADR 0053): the HUD / text mask and the CPU copy of the filter.
#include <cmath>

#include "hud_mask.h"
#include "minitest.h"

namespace {
int Count(const hudmask::Grid& g) {
  int n = 0;
  for (const auto& row : g.cell)
    for (const std::uint8_t v : row) n += v != 0;
  return n;
}
}  // namespace

TEST(mask_marks_a_box_with_one_cell_of_margin) {
  hudmask::Grid g = {};
  CHECK(hudmask::Mark(g, 40, 80, 56, 88));  // cells 10..13 x 20..21
  CHECK_EQ(Count(g), 6 * 4);
  CHECK_EQ(g.cell[19][9], 255);
  CHECK_EQ(g.cell[22][14], 255);
  CHECK_EQ(g.cell[18][9], 0);
  CHECK_EQ(g.cell[19][15], 0);
}

TEST(mask_ignores_large_boxes) {
  hudmask::Grid g = {};
  CHECK(!hudmask::Mark(g, 0, 0, 512, 448));    // a fade
  CHECK(!hudmask::Mark(g, 0, 0, 512, 113));    // just over a quarter
  CHECK_EQ(Count(g), 0);
  CHECK(hudmask::Mark(g, 0, 0, 512, 112));     // a quarter still counts
}

TEST(mask_ignores_empty_and_outside_boxes_and_clips) {
  hudmask::Grid g = {};
  CHECK(!hudmask::Mark(g, 10, 10, 10, 20));
  CHECK(!hudmask::Mark(g, 20, 10, 10, 20));
  CHECK(!hudmask::Mark(g, -100, 10, -50, 20));
  CHECK(!hudmask::Mark(g, 600, 10, 700, 20));
  CHECK(!hudmask::Mark(g, 10, 500, 20, 600));
  CHECK(!hudmask::Mark(g, std::nanf(""), 10, std::nanf(""), 20));
  CHECK_EQ(Count(g), 0);
  CHECK(hudmask::Mark(g, -20, -20, 4, 4));      // cells 0..1 both ways after the margin
  CHECK_EQ(Count(g), 4);
  CHECK(hudmask::Mark(g, 508, 444, 900, 900));  // the far corner, held inside the grid
  CHECK_EQ(g.cell[hudmask::kH - 1][hudmask::kW - 1], 255);
  CHECK_EQ(Count(g), 8);
}

TEST(mask_of_a_buffer_lives_until_its_next_frame_starts) {
  static hudmask::Collector c;
  int a = 0, b = 0;
  CHECK(c.Show(&a) == nullptr);
  c.Drawn(&a);
  CHECK(hudmask::Mark(c.For(&a), 40, 40, 48, 48));
  c.Drawn(&b);  // another buffer: a's boxes stay
  c.Drawn(&a);  // before the picture is taken: they stay too
  const hudmask::Grid* g = c.Show(&a);
  CHECK(g != nullptr);
  CHECK(Count(*g) > 0);
  c.Drawn(&b);
  CHECK(Count(*c.Show(&a)) > 0);
  c.Drawn(&a);  // the next frame's first draw
  CHECK_EQ(Count(*c.Show(&a)), 0);
  c.Reset();
  CHECK(c.Show(&a) == nullptr);
}

TEST(sharpen_leaves_flat_areas_full_edges_and_the_mask_alone) {
  for (const float v : {0.0f, 0.2f, 0.5f, 1.0f}) CHECK(std::fabs(hudmask::SharpenValue(v, v, v, v, v, 0.18f, 0) - v) < 1e-5f);
  CHECK(hudmask::SharpenValue(0, 0, 0, 0, 1, 0.18f, 0) == 0.0f);  // a black-to-white edge: no overshoot, unchanged
  CHECK(hudmask::SharpenValue(1, 1, 1, 0, 1, 0.18f, 0) == 1.0f);
  CHECK(hudmask::SharpenValue(0.6f, 0.4f, 0.4f, 0.4f, 0.4f, 0.18f, 1) == 0.6f);  // masked
  CHECK(hudmask::SharpenValue(0.6f, 0.4f, 0.4f, 0.4f, 0.4f, 0.08f, 0) > 0.6f);   // contrast raised
  CHECK(hudmask::SharpenValue(0.6f, 0.4f, 0.4f, 0.4f, 0.4f, 0.18f, 0) > hudmask::SharpenValue(0.6f, 0.4f, 0.4f, 0.4f, 0.4f, 0.08f, 0));
}

TEST(no_sharpening_during_a_film_and_just_after_it) {
  int left = 0;
  CHECK(!hudmask::FilmHold(left, false));  // no film yet
  for (int i = 0; i < 3; ++i) CHECK(hudmask::FilmHold(left, true));
  for (int i = 0; i < hudmask::kFilmHold; ++i) CHECK(hudmask::FilmHold(left, false));  // its last picture
  CHECK(!hudmask::FilmHold(left, false));
  CHECK(!hudmask::FilmHold(left, false));
  CHECK(hudmask::FilmHold(left, true));  // a second film, cut short after one present: the full count again
  for (int i = 0; i < 5; ++i) CHECK(hudmask::FilmHold(left, false));
  CHECK(hudmask::FilmHold(left, true));
  CHECK_EQ(left, hudmask::kFilmHold);
}

MINITEST_MAIN()
