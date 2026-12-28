// The logos' straight letters (logo_geom.h) on made-up pixels: slanted block letters whose enlargement has wavy edges.
#include "logo_geom.h"
#include "minitest.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace {

using Pixels = std::vector<std::uint32_t>;
constexpr int kW = 160, kH = 60, kBigW = 4 * kW, kBigH = 4 * kH;

// "HIL" in 4x pixels, slanted by half a pixel per row.
bool InLetter(double x, double y) {
  if (y < 50 || y >= 190) return false;
  const double u = x + 0.5 * (y - 50);
  if ((u >= 100 && u < 140) || (u >= 180 && u < 220) || (u >= 100 && u < 220 && y >= 105 && y < 135)) return true;
  if (u >= 250 && u < 290) return true;
  return (u >= 320 && u < 360) || (u >= 320 && u < 410 && y >= 160);
}
double Coverage(double x, double y, double size, bool wavy) {
  int n = 0;
  for (int j = 0; j < 8; ++j)
    for (int i = 0; i < 8; ++i) {
      const double px = x + (i + 0.5) / 8 * size, py = y + (j + 0.5) / 8 * size;
      if (wavy ? InLetter(px + 2.5 * std::sin(py / 9), py + 2 * std::sin(px / 11)) : InLetter(px, py)) ++n;
    }
  return n / 64.0;
}
Pixels Picture(int w, int h, double size, bool wavy) {
  Pixels o;
  for (int y = 0; y < h; ++y)
    for (int x = 0; x < w; ++x) {
      const std::uint32_t v = static_cast<std::uint32_t>(10 + static_cast<int>(190 * Coverage(x * size, y * size, size, wavy) + 0.5));
      o.push_back(0xFF000000u | v << 16 | v << 8 | v);
    }
  return o;
}
double MeanDifference(const Pixels& a, const Pixels& b) {
  double s = 0;
  for (std::size_t i = 0; i < a.size(); ++i) s += std::abs(static_cast<int>(a[i] & 0xFF) - static_cast<int>(b[i] & 0xFF));
  return s / static_cast<double>(a.size());
}
texup::logogeom::RowSpec Spec(const char* text) {
  texup::logogeom::RowSpec r;
  r.text = text;
  r.x0 = 20, r.y0 = 20, r.x1 = 620, r.y1 = 220;
  return r;
}

}  // namespace

TEST(wavy_letters_get_straight_edges) {
  const Pixels orig = Picture(kW, kH, 4, false), truth = Picture(kBigW, kBigH, 1, false), wavy = Picture(kBigW, kBigH, 1, true);
  Pixels big = wavy;
  texup::logogeom::Straight s;
  std::string why;
  REQUIRE(texup::logogeom::StraightenRows({Spec("HIL")}, big, orig, kW, kH, s, &why));
  CHECK(s.ok);
  CHECK_EQ(s.w, kBigW);
  CHECK_EQ(s.h, kBigH);
  CHECK(std::isnan(s.gap));                                               // (only a row with '&' and '2' has one)
  CHECK(MeanDifference(big, truth) < MeanDifference(wavy, truth) / 2);    // (measured with the prototype: 2.93 before, 0.98 after)
  REQUIRE(s.cover.size() == big.size());
  double off = 0, all = 0;
  std::size_t touched = 0;
  for (int y = 0; y < kBigH; ++y)
    for (int x = 0; x < kBigW; ++x) {
      const std::size_t i = static_cast<std::size_t>(y) * kBigW + static_cast<std::size_t>(x);
      const double want = Coverage(x, y, 1, false);
      off += std::abs(static_cast<double>(s.cover[i]) - want), all += want;
      if ((x > 400 || y < 30 || y > 210) && big[i] != wavy[i]) ++touched;
    }
  CHECK(off < 0.025 * all);                // the outline is the drawn one
  CHECK_EQ(touched, std::size_t{0});       // nothing changes away from the letters
}

TEST(a_picture_with_other_letters_is_left_as_it_is) {
  const Pixels orig = Picture(kW, kH, 4, false), wavy = Picture(kBigW, kBigH, 1, true);
  for (const char* text : {"HI", "HIE"}) {  // one letter too few; an E that is an L
    Pixels big = wavy;
    texup::logogeom::Straight s;
    std::string why;
    CHECK(!texup::logogeom::StraightenRows({Spec(text)}, big, orig, kW, kH, s, &why));
    CHECK(!s.ok);
    CHECK(!why.empty());
    CHECK(big == wavy);
  }
}

TEST(blank_pictures_wrong_sizes_and_other_names_are_left_as_they_are) {
  texup::logogeom::Straight s;
  const Pixels orig(512u * 184u, 0xFF0A0A0Au), before(512u * 184u * 16u, 0xFF0A0A0Au);
  Pixels big = before;
  CHECK(!texup::logogeom::StraightenLogo("3361A69E988F55C9-512x184", big, orig, 512, 184, s));
  CHECK(!texup::logogeom::StraightenLogo("3361A69E988F55C9-512x184", big, orig, 512, 92, s));
  CHECK(!texup::logogeom::StraightenLogo("0000000000000000-512x184", big, orig, 512, 184, s));
  CHECK(!texup::logogeom::StraightenLogo("7BB821C724420A72-296x80", big, orig, 512, 184, s));  // (a menu logo)
  CHECK(big == before);
  const Pixels menuOrig(296u * 80u, 0xFF0A0A0Au), menuBefore(296u * 80u * 16u, 0xFF0A0A0Au);
  Pixels menu = menuBefore;
  CHECK(!texup::logogeom::StraightenMenu("7BB821C724420A72-296x80", menu, menuOrig, 296, 80, s));  // (no loading logo)
  CHECK(menu == menuBefore);
}

TEST(the_large_artwork_is_found_in_the_small_picture) {
  constexpr int W = 400, H = 160, w = 80, h = 30;
  const std::array<double, 4> place{20, 0.7, 12, 0.6};
  std::vector<float> big, sm;
  for (int y = 0; y < H; ++y)
    for (int x = 0; x < W; ++x) big.push_back(static_cast<float>(200 * Coverage(x + 60, y + 40, 1, false)));
  for (int y = 0; y < h; ++y)
    for (int x = 0; x < w; ++x) {
      double s = 0;
      for (int j = 0; j < 8; ++j)
        for (int i = 0; i < 8; ++i) {
          const double X = (4 * (x + (i + 0.5) / 8) - place[0]) / place[1], Y = (4 * (y + (j + 0.5) / 8) - place[2]) / place[3];
          if (X >= 0 && Y >= 0 && X < W && Y < H) s += big[static_cast<std::size_t>(static_cast<int>(Y) * W + static_cast<int>(X))];
        }
      sm.push_back(static_cast<float>(s / 64));
    }
  const std::array<double, 5> p = texup::logogeom::Register(big, W, H, sm, w, h, {22, 0.69, 11, 0.61}, 4, 3, 76, 27);
  CHECK(std::abs(p[0] - place[0]) < 0.1);
  CHECK(std::abs(p[1] - place[1]) < 0.001);
  CHECK(std::abs(p[2] - place[2]) < 0.1);
  CHECK(std::abs(p[3] - place[3]) < 0.002);
  CHECK(p[4] < 2);
}

TEST(menu_and_loading_logos_belong_together) {
  for (const char* menu : {"7BB821C724420A72-296x80", "3BF7AAE9E9266E00-296x80"}) {
    const std::string loading = texup::logogeom::LoadingKeyOf(menu);
    CHECK(!loading.empty());
    CHECK(texup::logogeom::MenuKeyOf(loading) == menu);
    CHECK(texup::logogeom::LoadingKeyOf(loading).empty());
  }
  CHECK(texup::logogeom::MenuKeyOf("9379EBEC8F4DC01A-512x448").empty());  // (the title has none)
}

MINITEST_MAIN()
