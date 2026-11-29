// Full-screen movies (ADR 0022): the two known movies and the viewport that fits a picture's part into the window.
#include <cmath>

#include "minitest.h"
#include "movie_fit.h"

TEST(the_two_movies_are_known_by_their_sector) {
  const moviefit::Movie* logo = moviefit::Find(1208333);
  const moviefit::Movie* intro = moviefit::Find(1389270);
  REQUIRE(logo != nullptr);
  REQUIRE(intro != nullptr);
  CHECK(logo->kind == moviefit::Kind::Fullscreen);
  CHECK(intro->kind == moviefit::Kind::Letterbox);
  CHECK(moviefit::Find(0) == nullptr);
  CHECK(moviefit::Find(12345) == nullptr);
}

TEST(areas_stay_inside_the_4_3_area_of_the_frame) {
  for (const moviefit::Movie& m : moviefit::kMovies) {
    CHECK(m.area.x0 >= moviefit::kFrameW / 8);  // never the junk left of the area (columns 0..63)
    CHECK(m.area.x1 <= moviefit::kFrameW - moviefit::kFrameW / 8);  // nor right of it (448..511)
    CHECK(m.area.y0 >= 0 && m.area.y1 <= moviefit::kFrameH);
    CHECK(m.area.x1 > m.area.x0 && m.area.y1 > m.area.y0);
  }
}

TEST(a_wide_box_fills_the_windows_width_and_is_centred) {
  float box[4];
  moviefit::Fractions(moviefit::Find(1389270)->area, box);
  const moviefit::Viewport v = moviefit::FitBox(box, 16.0f / 9.0f, 1920, 1080);
  // the box's edges land on the window's edges, its centre on the window's centre
  CHECK(std::fabs(v.x + box[0] * v.w) < 0.01f);
  CHECK(std::fabs(v.x + box[2] * v.w - 1920) < 0.01f);
  CHECK(std::fabs(v.y + (box[1] + box[3]) / 2 * v.h - 540) < 0.01f);
}

TEST(a_four_three_box_keeps_its_height_and_is_centred) {
  const float box[4] = {0.125f, 0.0f, 0.875f, 1.0f};  // the 4:3 area of the 16:9 frame
  const moviefit::Viewport v = moviefit::FitBox(box, 16.0f / 9.0f, 1920, 1080);
  CHECK(std::fabs(v.h - 1080) < 0.01f);
  CHECK(std::fabs(v.w - 1920) < 0.01f);
  CHECK(std::fabs(v.x) < 0.01f);
}

MINITEST_MAIN()
