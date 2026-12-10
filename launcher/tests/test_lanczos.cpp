// The branding upscaler (lanczos.h): size, alpha, clamp (no ringing beyond 0..255 / alpha), constant images, alpha bleed. Synthetic only.
#include <cstdint>
#include <vector>

#include "lanczos.h"
#include "minitest.h"

namespace {
std::vector<std::uint8_t> Solid(int w, int h, std::uint8_t r, std::uint8_t g, std::uint8_t b, std::uint8_t a) {
  std::vector<std::uint8_t> v(static_cast<std::size_t>(w) * h * 4);
  for (std::size_t i = 0; i < v.size(); i += 4) v[i] = r, v[i + 1] = g, v[i + 2] = b, v[i + 3] = a;
  return v;
}
}  // namespace

TEST(lanczos_output_size_and_bad_input) {
  const auto out = hp2lanczos::Upscale(Solid(5, 3, 1, 2, 3, 255), 5, 3, 4);
  CHECK_EQ(out.size(), static_cast<std::size_t>(20 * 12 * 4));
  CHECK(hp2lanczos::Upscale({}, 0, 0, 4).empty());
  CHECK(hp2lanczos::Upscale(Solid(2, 2, 0, 0, 0, 255), 2, 2, 0).empty());
  CHECK(hp2lanczos::Upscale(std::vector<std::uint8_t>(8), 4, 4, 2).empty());  // too few bytes
}

TEST(lanczos_constant_images_stay_identical) {
  for (const int a : {255, 128, 1}) {
    const auto src = Solid(6, 4, 200, 100, 50, static_cast<std::uint8_t>(a));
    const auto out = hp2lanczos::Upscale(src, 6, 4, 4);
    bool same = out.size() == 24u * 16u * 4u;
    for (std::size_t i = 0; same && i < out.size(); i += 4)
      same = out[i] == 200 && out[i + 1] == 100 && out[i + 2] == 50 && out[i + 3] == a;
    CHECK(same);
  }
}

TEST(lanczos_hard_edge_does_not_overshoot) {
  // Black / white vertical edge: the negative lobes would ring below 0 and above 255; the result stays in 0..255 and white never
  // exceeds alpha (opaque here), and the far sides stay exactly at their values.
  const int w = 8, h = 2;
  std::vector<std::uint8_t> src(static_cast<std::size_t>(w) * h * 4, 255);
  for (int y = 0; y < h; ++y)
    for (int x = 0; x < 4; ++x) {
      std::uint8_t* p = &src[(static_cast<std::size_t>(y) * w + x) * 4];
      p[0] = p[1] = p[2] = 0;
    }
  const auto out = hp2lanczos::Upscale(src, w, h, 4);
  CHECK_EQ(out.size(), static_cast<std::size_t>(32 * 8 * 4));
  CHECK_EQ(out[0], 0);              // far left stays black
  CHECK_EQ(out[(31) * 4], 255);     // far right stays white
  CHECK_EQ(out[3], 255);            // alpha stays opaque
  CHECK(out[15 * 4] < out[16 * 4]);  // the edge itself rises from black to white (the lobes beyond it are clamped, never wrapped)
}

TEST(lanczos_alpha_is_preserved_and_colour_does_not_leak) {
  // Left half opaque red, right half fully transparent with a hidden bright green colour: premultiplied filtering keeps the green
  // out of the visible side. Alpha runs from 255 to 0 across the edge, never outside 0..255.
  const int w = 8, h = 4;
  std::vector<std::uint8_t> src(static_cast<std::size_t>(w) * h * 4);
  for (int y = 0; y < h; ++y)
    for (int x = 0; x < w; ++x) {
      std::uint8_t* p = &src[(static_cast<std::size_t>(y) * w + x) * 4];
      if (x < 4) p[0] = 255, p[1] = 0, p[2] = 0, p[3] = 255;
      else p[0] = 0, p[1] = 255, p[2] = 0, p[3] = 0;
    }
  const auto out = hp2lanczos::Upscale(src, w, h, 4);
  const int ow = w * 4;
  for (int y = 0; y < h * 4; ++y) {
    const std::uint8_t* left = &out[(static_cast<std::size_t>(y) * ow) * 4];
    CHECK_EQ(left[3], 255);
    CHECK_EQ(left[1], 0);  // no green in the opaque side
    const std::uint8_t* right = &out[(static_cast<std::size_t>(y) * ow + ow - 1) * 4];
    CHECK_EQ(right[3], 0);
  }
  // Fully transparent texels got a visible neighbour's colour (red), not their hidden green: the bleed.
  int x = 0;
  while (x < ow && out[(static_cast<std::size_t>(1) * ow + x) * 4 + 3] != 0) ++x;
  REQUIRE(x < ow);
  const std::uint8_t* edge = &out[(static_cast<std::size_t>(1) * ow + x) * 4];
  CHECK(edge[0] > 0);
  CHECK_EQ(edge[1], 0);
}

MINITEST_MAIN()
