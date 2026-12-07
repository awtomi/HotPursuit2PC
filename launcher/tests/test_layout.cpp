// Layout helpers (layout.h): equal division, exact edges, no overlap, no negative sizes, n <= 0 safe.
#include <cmath>

#include "layout.h"
#include "minitest.h"

using namespace hp2layout;

namespace {
bool Near(float a, float b) { return std::fabs(a - b) < 1e-3f; }
}  // namespace

TEST(tokens_have_the_agreed_values) {
  CHECK_EQ(kGapXS, 8);
  CHECK_EQ(kGapS, 12);
  CHECK_EQ(kGapM, 20);
  CHECK_EQ(kGapL, 32);
  CHECK_EQ(kRowH, 34);
  CHECK_EQ(kHeadGap, 40);
  CHECK_EQ(kBtnH, 44);
  CHECK_EQ(kPanelPad, 32);
}

TEST(vstack_divides_equally_and_ends_on_the_edge) {
  const auto v = VStack({10.f, 20.f, 200.f, 100.f}, 4, 8.f);
  CHECK_EQ(v.size(), 4u);
  for (size_t i = 0; i < v.size(); ++i) {
    CHECK(Near(v[i].h, 19.f));  // (100 - 24) / 4
    CHECK(Near(v[i].x, 10.f) && Near(v[i].w, 200.f));
    if (i) CHECK(Near(v[i].y - (v[i - 1].y + v[i - 1].h), 8.f));
  }
  CHECK(Near(v[3].y + v[3].h, 120.f));
}

TEST(hstack_divides_equally_and_ends_on_the_edge) {
  const auto v = HStack({0.f, 5.f, 100.f, 30.f}, 3, 5.f);
  CHECK_EQ(v.size(), 3u);
  for (size_t i = 0; i < v.size(); ++i) {
    CHECK(Near(v[i].w, 30.f));
    CHECK(Near(v[i].y, 5.f) && Near(v[i].h, 30.f));
    if (i) CHECK(Near(v[i].x - (v[i - 1].x + v[i - 1].w), 5.f));
  }
  CHECK(Near(v[2].x + v[2].w, 100.f));
}

TEST(grid_is_row_major_without_overlap) {
  const Rect r{0.f, 0.f, 320.f, 200.f};
  const auto g = Grid(r, 3, 2, 10.f, 12.f);
  CHECK_EQ(g.size(), 6u);
  for (const Rect& c : g) CHECK(c.w >= 0.f && c.h >= 0.f);
  CHECK(Near(g[0].w, 100.f) && Near(g[0].h, 94.f));
  CHECK(Near(g[1].x, 110.f) && Near(g[3].y, 106.f) && Near(g[3].x, 0.f));
  CHECK(Near(g[5].x + g[5].w, 320.f) && Near(g[5].y + g[5].h, 200.f));
  for (size_t a = 0; a < g.size(); ++a)
    for (size_t b = a + 1; b < g.size(); ++b) {
      const bool apart = g[a].x + g[a].w <= g[b].x + 1e-3f || g[b].x + g[b].w <= g[a].x + 1e-3f ||
                         g[a].y + g[a].h <= g[b].y + 1e-3f || g[b].y + g[b].h <= g[a].y + 1e-3f;
      CHECK(apart);
    }
}

TEST(zero_or_negative_counts_give_nothing) {
  const Rect r{0.f, 0.f, 100.f, 100.f};
  CHECK(VStack(r, 0, 4.f).empty());
  CHECK(VStack(r, -3, 4.f).empty());
  CHECK(HStack(r, 0, 4.f).empty());
  CHECK(Grid(r, 0, 2, 1.f, 1.f).empty());
  CHECK(Grid(r, 2, -1, 1.f, 1.f).empty());
}

TEST(gaps_larger_than_the_rect_never_make_negative_sizes) {
  const Rect r{0.f, 0.f, 20.f, 20.f};
  for (const Rect& c : VStack(r, 5, 50.f)) CHECK(c.w >= 0.f && c.h >= 0.f);
  for (const Rect& c : HStack(r, 5, 50.f)) CHECK(c.w >= 0.f && c.h >= 0.f);
  for (const Rect& c : Grid(r, 4, 4, 30.f, 30.f)) CHECK(c.w >= 0.f && c.h >= 0.f);
  CHECK_EQ(VStack(r, 1, 50.f).size(), 1u);
  CHECK(Near(VStack(r, 1, 50.f)[0].h, 20.f));
}

MINITEST_MAIN()
