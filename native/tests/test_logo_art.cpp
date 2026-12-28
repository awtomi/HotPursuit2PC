// The five logos (logo_art.h): names, the TM and copyright redraw on made-up pixels, and the quality record's 4x rule.
#include "hd_quality.h"
#include "logo_art.h"
#include "minitest.h"

#include <cstdint>
#include <vector>

namespace {

using Pixels = std::vector<std::uint32_t>;

constexpr std::uint32_t Px(std::uint32_t a, std::uint32_t r, std::uint32_t g, std::uint32_t b) { return a << 24 | r << 16 | g << 8 | b; }
int Red(std::uint32_t p) { return static_cast<int>((p >> 16) & 0xFF); }

const texup::LogoArt& Logo(const char* key) {
  const texup::LogoArt* l = texup::FindLogo(key);
  return l ? *l : texup::kLogoArt[0];
}

}  // namespace

TEST(the_five_logos_are_found_by_file_name) {
  for (const wchar_t* name : {L"3361A69E988F55C9-512x184.png", L"70EC7019CDD5018C-512x184.png", L"9379EBEC8F4DC01A-512x448.png",
                              L"7BB821C724420A72-296x80.png", L"3BF7AAE9E9266E00-296x80.png"})
    CHECK(texup::FindLogo(hdquality::KeyOf(name)) != nullptr);
  CHECK(texup::FindLogo("3361A69E988F55C9-512x448") == nullptr);  // (another size)
  CHECK(texup::FindLogo("0000000000000000-512x184") == nullptr);
  CHECK_EQ(Logo("3361A69E988F55C9-512x184").tmX0, 1577);
  CHECK_EQ(Logo("9379EBEC8F4DC01A-512x448").tmY1, 814);
  CHECK(Logo("9379EBEC8F4DC01A-512x448").copyright);
  CHECK_EQ(Logo("7BB821C724420A72-296x80").tmX1, 0);
}

TEST(tm_is_drawn_again_and_nothing_else_changes) {
  const std::uint32_t w = 512, h = 184, bw = w * 4;
  const Pixels orig(static_cast<std::size_t>(w) * h, Px(128, 40, 20, 10));  // (alpha 128 is opaque in these files)
  Pixels big(static_cast<std::size_t>(bw) * h * 4, Px(128, 40, 20, 10));
  const auto at = [bw](int x, int y) { return static_cast<std::size_t>(y) * bw + static_cast<std::size_t>(x); };
  for (int y = 423; y < 442; ++y)  // a slanted "old mark"
    for (int x = 0; x < 29; ++x) big[at(1577 + static_cast<int>(static_cast<float>(441 - y) * 0.36f) + x, y)] = Px(128, 200, 180, 60);
  const Pixels before = big;
  texup::RepairLogo(Logo("3361A69E988F55C9-512x184"), big, orig, w, h);
  CHECK_EQ(big[at(1588, 424)], Px(128, 200, 180, 60));  // the T's bar, in the old mark's tone
  CHECK(Red(big[at(1588, 438)]) <= 60);                 // between the letters: the stripe again
  std::size_t outside = 0, overbright = 0;
  for (std::uint32_t y = 0; y < h * 4; ++y)
    for (std::uint32_t x = 0; x < bw; ++x) {
      const std::size_t i = at(static_cast<int>(x), static_cast<int>(y));
      if ((big[i] >> 24) > 128) ++overbright;
      if (big[i] != before[i] && (x < 1565 || x > 1630 || y < 418 || y > 448)) ++outside;
    }
  CHECK_EQ(outside, std::size_t{0});
  CHECK_EQ(overbright, std::size_t{0});
}

TEST(menu_logos_and_wrong_sizes_are_left_as_they_are) {
  const Pixels orig(296u * 80u, Px(255, 9, 9, 9));
  Pixels big(296u * 80u * 16u, Px(255, 1, 2, 3));
  const Pixels before = big;
  texup::RepairLogo(Logo("7BB821C724420A72-296x80"), big, orig, 296, 80);
  CHECK(big == before);
  Pixels tiny(100, Px(255, 1, 2, 3));
  texup::RepairLogo(Logo("3361A69E988F55C9-512x184"), tiny, orig, 296, 80);
  CHECK(tiny == Pixels(100, Px(255, 1, 2, 3)));
}

TEST(title_copyright_line_is_typed_over_the_old_one) {
  const int w = 512, h = 448, bw = w * 4, bh = h * 4;
  Pixels orig(static_cast<std::size_t>(w) * h, Px(255, 0, 0, 0));
  for (int y = 270; y < 280; ++y)
    for (int x = 130; x < 390; ++x)
      if (x < 270 || x >= 290) orig[static_cast<std::size_t>(y) * w + x] = Px(255, 255, 255, 255);
  texup::logo::TitleLine line;
  REQUIRE(texup::logo::FindTitleLine(orig, w, h, line));
  CHECK_EQ(line.part[0][0], 130);
  CHECK_EQ(line.part[0][1], 270);
  CHECK_EQ(line.part[1][0], 290);
  CHECK_EQ(line.part[1][1], 390);
  CHECK_EQ(line.cap0, 270);
  CHECK_EQ(line.cap1, 279);

  Pixels big(static_cast<std::size_t>(bw) * bh, Px(255, 200, 0, 0));
  texup::RepairLogo(Logo("9379EBEC8F4DC01A-512x448"), big, orig, w, h);
  CHECK_EQ(big[0], Px(255, 200, 0, 0));
  CHECK_EQ(big[static_cast<std::size_t>((270 - 2) * 4 + 1) * bw + (130 - 3) * 4 + 1], Px(255, 0, 0, 0));
  int x0 = bw, x1 = 0, ink = 0;
  for (int y = (270 - 2) * 4; y < (279 + 3) * 4; ++y)
    for (int x = (130 - 3) * 4; x < (390 + 3) * 4; ++x) {
      const std::uint32_t p = big[static_cast<std::size_t>(y) * bw + x];
      if (Red(p) > 128 && ((p >> 8) & 0xFF) > 128) x0 = x < x0 ? x : x0, x1 = x > x1 ? x : x1, ++ink;
    }
  CHECK(ink > 500);
  CHECK(x0 >= 130 * 4 - 2 && x0 <= 130 * 4 + 8);  // fitted to the original's width
  CHECK(x1 <= 390 * 4 + 2 && x1 >= 390 * 4 - 8);
}

TEST(a_logo_record_at_4x_is_enough_for_an_8x_pack) {
  hdquality::Entry e;
  e.cls = texup::kLogoClass;
  e.result = "esrgan";
  e.scale = 4;
  CHECK(!hdquality::ShouldRetry(&e, 8, 512, 184));
  CHECK(!hdquality::ShouldRetry(&e, 4, 512, 184));
  CHECK(!hdquality::ShouldRetry(&e, 2, 512, 184));
  e.result = "lanczos-fallback";
  CHECK(hdquality::ShouldRetry(&e, 8, 512, 184));
  e.result = "esrgan";
  e.cls = "photo";
  CHECK(hdquality::ShouldRetry(&e, 8, 512, 184));
}

MINITEST_MAIN()
