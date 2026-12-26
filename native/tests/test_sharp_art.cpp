// Sharp HUD art (report 107). Synthetic texels only: no picture of the game in the repository.
#include "minitest.h"
#include "sharp_art.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <vector>

namespace {

int Find(std::uint64_t hash) {
  for (int i = 0; i < texup::kSharpArtCount; ++i)
    if (texup::kSharpArt[i].hash == hash) return i;
  return -1;
}

texup::ArtImage Flat(std::uint64_t hash, std::uint32_t texel) {
  const int i = Find(hash);
  texup::ArtImage img;
  const std::vector<std::uint32_t> px(static_cast<std::size_t>(texup::kSharpArt[i].w) * texup::kSharpArt[i].h, texel);
  CHECK(texup::BuildArt(i, px, img));
  return img;
}

constexpr std::uint32_t kToday = 0x40102030u;  // a value no sharp sample can give
std::uint32_t At(const texup::ArtImage& a, float u, float v) { return texup::ArtSample(a, u, v, kToday, 0.02f); }

// Length (texels) of the run through `from` for which `inside` holds, along (du, dv), to 1/64 texel.
template <class F>
float Run(float u, float v, float du, float dv, F inside) {
  float len = 0;
  for (const float sign : {1.0f, -1.0f})
    for (float s = sign > 0 ? 0.0f : 1.0f / 64; s < 8 && inside(u + sign * s * du, v + sign * s * dv); s += 1.0f / 64) len += 1.0f / 64;
  return len;
}

}  // namespace

TEST(art_is_found_by_exact_hash_and_size) {
  CHECK_EQ(texup::kSharpArtCount, 28);
  CHECK_EQ(texup::SharpArtIndex(0x02EE007E692E298Eull, 256, 256), 0);
  CHECK_EQ(texup::SharpArtIndex(0x02EE007E692E298Full, 256, 256), -1);
  CHECK_EQ(texup::SharpArtIndex(0x02EE007E692E298Eull, 128, 256), -1);
  CHECK(texup::SharpArtIndex(0x1C7EDDB5473499E0ull, 96, 16) >= 0);
  for (int i = 0; i < texup::kSharpArtCount; ++i)
    for (const texup::SharpFont& f : texup::kSharpFonts) CHECK(texup::kSharpArt[i].hash != f.hash);
}

TEST(art_is_off_up_to_1x) {
  const texup::ArtImage a = Flat(0xEBC1E80E4A87D609ull, 0x7F1CBBEAu);
  CHECK_EQ(texup::ArtPixel(a, 12, 8, kToday, 1.0f, 1.0f), kToday);
  CHECK(texup::ArtPixel(a, 12, 8, kToday, 0.25f, 0.25f) != kToday);
}

TEST(art_star_has_one_flat_colour_and_the_body_alpha) {
  const texup::ArtImage a = Flat(0xEBC1E80E4A87D609ull, 0x7F1CBBEAu);
  CHECK_EQ(At(a, 11.8f, 7.9f), 0x7F1CBBEAu);
  CHECK_EQ(At(a, 2.0f, 2.0f) >> 24, 0u);
  CHECK_EQ(At(a, 2.0f, 2.0f) & 0xFFFFFFu, 0x1CBBEAu);  // no dark fringe: the colour does not fade with the alpha
}

TEST(art_strip_is_cut_with_no_seam_at_the_border) {
  const texup::ArtImage a = Flat(0x1C7EDDB5473499E0ull, 0x7F000000u);
  CHECK_EQ(At(a, 12.0f, 8.0f) >> 24, 127u);   // between the slanted edge (x 9.45 at row 8) and the first star
  CHECK_EQ(At(a, 6.0f, 8.0f) >> 24, 0u);      // left of the slanted edge
  CHECK_EQ(At(a, 25.7f, 7.8f) >> 24, 0u);     // the first star's hole
  CHECK_EQ(At(a, 81.7f, 7.8f) >> 24, 0u);     // the fourth's
  for (float u = 17.5f; u < 90.0f; u += 0.13f) CHECK_EQ(At(a, u, 0.1f) >> 24, 127u);  // no star's tip cuts the strip's top edge
  CHECK_EQ(At(a, 95.99f, 0.01f) >> 24, 127u);  // corners on the picture's border stay solid: two pieces side by side show no seam
  CHECK_EQ(At(a, 95.99f, 15.99f) >> 24, 127u);
}

TEST(art_yellow_star_covers_the_strips_hole) {
  const texup::ArtImage strip = Flat(0x1C7EDDB5473499E0ull, 0x7F000000u), star = Flat(0xEBC1E80E4A87D609ull, 0x7F1CBBEAu);
  for (float v = 0.5f; v < 15.5f; v += 0.31f)
    for (float u = 4.0f; u < 20.5f; u += 0.31f)
      if ((At(strip, u + 25.7f - 11.8f, v) >> 24) == 0) CHECK_EQ(At(star, u, v) >> 24, 127u);  // every clear pixel of the hole is star
}

TEST(art_dial_repaints_only_inside_the_number_boxes_and_keeps_the_alpha) {
  const texup::ArtImage a = Flat(0x4C2EEF81A31D38F0ull, 0x7F000000u);
  CHECK_EQ(At(a, 64, 64), kToday);
  CHECK_EQ(At(a, 100, 60), kToday);
  CHECK_EQ(At(a, 23.0f, 95.0f), 0x40FFFFFFu);  // the stem of the "1" at 20,90: white, today's alpha
  CHECK_EQ(At(a, 19.0f, 95.0f), 0x40000000u);  // beside it, inside the box: the ring's black
}

TEST(art_dial_strokes_have_one_width) {
  const texup::ArtImage a = Flat(0x4C2EEF81A31D38F0ull, 0x7F000000u);
  const auto white = [&](float u, float v) { return (At(a, u, v) & 0xFF) > 127; };
  const float want = 2 * texup::kArtStrokeHalf, tol = 0.07f;  // the field is bilinear at 8 per texel; scan step 1/64
  for (float v = 94.0f; v < 99.0f; v += 0.37f) CHECK(std::fabs(Run(23.0f, v, 1, 0, white) - want) < tol);      // "1" stem (20,90)
  for (float u = 55.0f; u < 56.6f; u += 0.37f) CHECK(std::fabs(Run(u, 8.0f, 0, 1, white) - want) < tol);       // "7" top bar (54,7)
  for (float v = 107.0f; v < 111.0f; v += 0.37f) CHECK(std::fabs(Run(30.0f, v, 1, 0, white) - want) < 0.15f);  // "0" left side (29,104)
}

TEST(art_line_keeps_an_even_width_along_a_slanted_road) {
  // a straight road at slope 0.37: white to 1.5 texels of the centre line, black outline to 3, anti-aliased per texel
  const float k = 0.37f, norm = std::sqrt(1 + k * k);
  std::vector<std::uint32_t> px(256 * 256, 0);
  for (int y = 0; y < 256; ++y)
    for (int x = 0; x < 256; ++x) {
      int body = 0, lum = 0;
      for (int j = 0; j < 4; ++j)
        for (int i = 0; i < 4; ++i) {
          const float u = static_cast<float>(x) + (static_cast<float>(i) + 0.5f) / 4, v = static_cast<float>(y) + (static_cast<float>(j) + 0.5f) / 4;
          const float d = std::fabs(v - (k * u + 40)) / norm;
          body += d < 3.0f;
          lum += d < 1.5f;
        }
      if (body == 0) continue;
      const std::uint32_t g = static_cast<std::uint32_t>(lum * 255 / body);
      px[static_cast<std::size_t>(y) * 256 + static_cast<std::size_t>(x)] = (static_cast<std::uint32_t>(body * 127 / 16) << 24) | (g << 16) | (g << 8) | g;
    }
  texup::ArtImage a;
  CHECK(texup::BuildArt(0, px, a));
  float lo[2] = {99, 99}, hi[2] = {0, 0};
  for (float u = 40; u < 200; u += 1.37f) {
    const float v = k * u + 40;
    const float fill = Run(u, v, -k / norm, 1 / norm, [&](float x, float y) { return (At(a, x, y) & 0xFF) > 127; });
    const float all = Run(u, v, -k / norm, 1 / norm, [&](float x, float y) { return (At(a, x, y) >> 24) > 63; });
    lo[0] = std::min(lo[0], fill), hi[0] = std::max(hi[0], fill);
    lo[1] = std::min(lo[1], all), hi[1] = std::max(hi[1], all);
  }
  CHECK(lo[0] > 2.6f && hi[0] < 3.4f && hi[0] - lo[0] < 0.4f);  // 3 texels of road
  CHECK(lo[1] > 5.6f && hi[1] < 6.4f && hi[1] - lo[1] < 0.4f);  // 6 texels with the outline
}

TEST(art_mirror_frame_keeps_the_line_width_is_symmetric_and_keeps_the_glass) {
  const int i = Find(0x7C224C38B7E05DE4ull);
  // A made-up frame: a line 3 texels wide under the outline, grey 200 in its middle, glass inside.
  const texup::art::Poly outline = texup::art::MirrorOutline();
  std::vector<std::uint32_t> texels(128 * 64);
  for (int y = 0; y < 64; ++y)
    for (int x = 0; x < 128; ++x) {
      int line = 0, glass = 0, lit = 0;
      for (int k = 0; k < 16; ++k) {
        const float d = texup::art::SdPoly(outline, static_cast<float>(x) + (static_cast<float>(k % 4) + 0.5f) / 4,
                                           static_cast<float>(y) + (static_cast<float>(k / 4) + 0.5f) / 4);
        line += d > 0 && d <= 3, glass += d > 3, lit += d > 1 && d <= 2;
      }
      const auto alpha = static_cast<std::uint32_t>((line * 127 + glass * 32 + 8) / 16);
      texels[static_cast<std::size_t>(y * 128 + x)] = (alpha << 24) | (lit > 8 ? 0x00C8C8C8u : 0u);
    }
  texup::ArtImage a;
  CHECK(texup::BuildArt(i, texels, a));
  const auto line = [&](float u, float v) { return (At(a, u, v) >> 24) > 79; };  // halfway between the glass (32) and the line (127)
  CHECK_EQ(At(a, 64, 32) >> 24, 32u);
  CHECK_EQ(At(a, 64, 5) >> 24, 0u);
  CHECK(std::fabs(Run(64, 11.5f, 0, 1, line) - 3.0f) < 0.25f);    // top
  CHECK(std::fabs(Run(64, 52.5f, 0, 1, line) - 3.0f) < 0.25f);    // bottom
  CHECK(std::fabs(Run(2.5f, 24.5f, 1, 0, line) - 3.0f) < 0.25f);  // left (the side leans 5 degrees)
  CHECK(std::fabs(Run(125.5f, 24.5f, 1, 0, line) - 3.0f) < 0.25f);
  CHECK((At(a, 64, 11.5f) & 0xFF) > 100u);  // the shine is there
  for (float v = 9.3f; v < 55; v += 0.71f)
    for (float u = 0.2f; u < 20; u += 0.63f) CHECK(std::abs(static_cast<int>(At(a, u, v) >> 24) - static_cast<int>(At(a, 128 - u, v) >> 24)) <= 1);
}

MINITEST_MAIN()
