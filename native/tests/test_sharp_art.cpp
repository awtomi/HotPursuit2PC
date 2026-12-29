// Sharp HUD art (report 107). Synthetic texels only: no picture of the game in the repository.
#include "minitest.h"
#include "sharp_art.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <memory>
#include <system_error>
#include <thread>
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
  CHECK_EQ(texup::kSharpArtCount, 29);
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

// --- button icons (report 115): a synthetic atlas, no game texel ---
namespace {
constexpr std::uint32_t kGrey = 0x805A525Au, kRed = 0x805A5ABDu, kBlack = 0x80000000u, kDarkGrey = 0x80313131u;
texup::ArtImage Icons() {
  std::vector<std::uint32_t> px(128 * 256, 0);
  const auto set = [&](int x, int y, std::uint32_t t) { px[static_cast<std::size_t>(y) * 128 + static_cast<std::size_t>(x)] = t; };
  for (const texup::IconFace& f : texup::kIconFaces) {
    for (int y = f.y0; y < f.y0 + 22; ++y)
      for (int x = f.x0; x < f.x0 + 22; ++x)
        if (std::hypot(static_cast<float>(x) + 0.5f - f.cx, static_cast<float>(y) + 0.5f - f.cy) <= 11.0f) set(x, y, kGrey);
    set(f.x0 + 5, f.y0 + 10, kRed);  // the atlas.s accent texel: kept out of the body.s shade
  }
  for (int y = 60; y < 100; ++y) {
    for (int x = 80; x < 100; ++x) set(x, y, (x + y) % 2 ? kGrey : kDarkGrey);  // a dithered body
    for (int x = 104; x < 124; ++x) set(x, y, y == 80 || x == 104 ? kBlack : kGrey);  // lines of one texel
  }
  for (const texup::IconPad& p : texup::kIconPads)
    for (int y = p.y0; y < p.y1; ++y)
      for (int x = p.x0; x < p.x1; ++x)
        if (std::hypot(static_cast<float>(x) + 0.5f - p.cx, static_cast<float>(y) + 0.5f - p.cy) <= 12.5f) set(x, y, kGrey);
  const int i = Find(0x9F7EA023C25F3F04ull);
  texup::ArtImage img;
  CHECK(texup::BuildArt(i, px, img));
  return img;
}
int Red(std::uint32_t t) { return static_cast<int>(t & 0xFF); }
int Alpha(std::uint32_t t) { return static_cast<int>(t >> 24); }
}  // namespace

TEST(icon_face_disc_is_round) {
  const texup::ArtImage a = Icons();
  for (int k = 0; k < 16; ++k) {  // radius 11 about the circle button's centre, in every direction
    const float t = static_cast<float>(k) * 0.3927f;
    float r = 8.0f;
    while (r < 13 && Alpha(At(a, 39 + r * std::cos(t), 43 + r * std::sin(t))) > 63) r += 1.0f / 64;
    CHECK(std::fabs(r - 11.0f) < 0.1f);
  }
}

TEST(icon_ring_has_one_width_and_the_disc_red) {
  const texup::ArtImage a = Icons();
  for (int k = 0; k < 16; ++k) {
    const float t = static_cast<float>(k) * 0.3927f;
    float width = 0;
    for (float r = 3; r < 9.5f; r += 1.0f / 64)
      if (Red(At(a, 39.5f + r * std::cos(t), 42.5f + r * std::sin(t))) > 139) width += 1.0f / 64;  // halfway grey to red
    CHECK(std::fabs(width - 2.0f) < 0.15f);  // bilinear at 4 helper texels per texel
  }
  CHECK_EQ(At(a, 33.05f, 42.5f), kRed);
  CHECK_EQ(At(a, 39.5f, 42.5f) & 0xFFFFFFu, kGrey & 0xFFFFFFu);  // inside the ring: the body
}

TEST(icon_cross_is_blue_and_fades_only_to_the_right) {
  const texup::ArtImage a = Icons();
  CHECK_EQ(At(a, 9.0f, 235.0f) & 0xFFFFFFu, 0xFF805Au);  // left arm: (90, 128, 255)
  CHECK(std::abs(static_cast<int>((At(a, 16.4f, 235.2f) >> 16) & 0xFF) - 238) <= 3);  // right arm: 255 + (90 - 255) * 0.15 * 3.6 / 5.3
}

// CIELAB delta E (1976) of two built texels, as seen (deutan false) or with deuteranopia (Machado 2009, severity 1).
double DeltaE(std::uint32_t p, std::uint32_t q, bool deutan) {
  const auto lab = [deutan](std::uint32_t t, double* out) {
    double c[3];
    for (int k = 0; k < 3; ++k) {
      const double v = ((t >> (8 * k)) & 0xFF) / 255.0;
      c[k] = v <= 0.04045 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4);
    }
    if (deutan) {
      const double r = c[0], g = c[1], b = c[2];
      c[0] = std::clamp(0.367322 * r + 0.860646 * g - 0.227968 * b, 0.0, 1.0);
      c[1] = std::clamp(0.280085 * r + 0.672501 * g + 0.047413 * b, 0.0, 1.0);
      c[2] = std::clamp(-0.011820 * r + 0.042940 * g + 0.968881 * b, 0.0, 1.0);
    }
    const auto f = [](double x) { return x > 216.0 / 24389 ? std::cbrt(x) : (24389.0 / 27 * x + 16) / 116; };
    const double x = f((0.4124564 * c[0] + 0.3575761 * c[1] + 0.1804375 * c[2]) / 0.95047),
                 y = f(0.2126729 * c[0] + 0.7151522 * c[1] + 0.0721750 * c[2]),
                 z = f((0.0193339 * c[0] + 0.1191920 * c[1] + 0.9503041 * c[2]) / 1.08883);
    out[0] = 116 * y - 16, out[1] = 500 * (x - y), out[2] = 200 * (y - z);
  };
  double a[3], b[3];
  lab(p, a), lab(q, b);
  return std::sqrt((a[0] - b[0]) * (a[0] - b[0]) + (a[1] - b[1]) * (a[1] - b[1]) + (a[2] - b[2]) * (a[2] - b[2]));
}

TEST(icon_face_symbols_are_four_distinct_colours_of_one_width) {
  const texup::ArtImage a = Icons();
  // a point on the left part of each symbol (no fade there): triangle's base, ring, square's left side, cross's arm
  const std::uint32_t c[4] = {At(a, 36.0f, 18.0f), At(a, 33.05f, 42.5f), At(a, 8.7f, 210.0f), At(a, 9.0f, 235.0f)};
  for (const texup::IconFace& f : texup::kIconFaces) CHECK_EQ(f.width, texup::kIconStroke);
  for (int i = 0; i < 4; ++i)
    for (int j = i + 1; j < 4; ++j) {
      CHECK(DeltaE(c[i], c[j], false) > 40);
      CHECK(DeltaE(c[i], c[j], true) > 30);
    }
}

TEST(icon_dither_is_smoothed) {
  const texup::ArtImage a = Icons();
  // greys 90 and 49 texel by texel (swing 20.5 about 69.5): sigma 0.6 keeps 12 %, and half a grey level of rounding
  for (float v = 70; v < 90; v += 0.23f)
    for (float u = 82; u < 98; u += 0.19f) CHECK(std::fabs(static_cast<float>(Red(At(a, u, v))) - 69.5f) <= 3.5f);
}

TEST(icon_lines_stay_black_with_no_light_fringe) {
  const texup::ArtImage a = Icons();
  CHECK(Red(At(a, 114.0f, 80.5f)) <= 2);    // a black line of one texel inside the body
  CHECK(Red(At(a, 114.0f, 85.0f)) >= 88);   // the body beside it
  for (float u = 103.6f; u < 104.4f; u += 0.05f) CHECK(Red(At(a, u, 70.0f)) <= 6);  // across the black left edge
  CHECK_EQ(Alpha(At(a, 103.0f, 70.0f)), 0);
}

TEST(icon_pads_are_round_with_an_even_rim) {
  const texup::ArtImage a = Icons();
  for (const texup::IconPad& p : texup::kIconPads)
    for (int k = 0; k < 16; ++k) {  // radius 12.3, black for the outer 1.1 texels, in every direction
      const float t = static_cast<float>(k) * 0.3927f;
      float edge = 0, rim = 0;
      for (float r = 9; r < 14; r += 1.0f / 64) {
        const std::uint32_t s = At(a, p.cx + r * std::cos(t), p.cy + r * std::sin(t));
        if (Alpha(s) <= 63) break;
        edge = r;
        if (Red(s) < 45) rim += 1.0f / 64;  // halfway grey to black
      }
      CHECK(std::fabs(edge - texup::kIconPadRadius) < 0.1f);
      CHECK(std::fabs(rim - texup::kIconRim) < 0.2f);
    }
}

TEST(icon_stick_ball_is_round_and_its_arrow_white) {
  const texup::ArtImage a = Icons();
  for (const float t : {3.1416f, 3.9270f, 4.1888f}) {  // left and up left of the right stick's ball (63.5, 15.5)
    float r = 6;
    while (r < 11 && Alpha(At(a, 63.5f + r * std::cos(t), 15.5f + r * std::sin(t))) > 63) r += 1.0f / 64;
    CHECK(std::fabs(r - texup::kIconBallRadius) < 0.1f);
  }
  CHECK_EQ(At(a, 63.5f, 23.0f) & 0xFFFFFFu, 0xFFFFFFu);  // inside the down arrow
  CHECK_EQ(At(a, 71.5f, 6.0f) & 0xFFFFFFu, 0xFFFFFFu);   // the letter's stem
}

TEST(icon_menu_arrow_edges_are_straight) {
  const texup::ArtImage a = Icons();
  for (float u = 6; u < 22; u += 0.37f) {  // the upper edge runs from (4.5, 6) to (24, 12.8)
    float v = 4;
    while (v < 20 && Alpha(At(a, u, v)) <= 63) v += 1.0f / 64;
    CHECK(std::fabs(v - (6 + (u - 4.5f) * 6.8f / 19.5f)) < 0.12f);
  }
}

TEST(icon_wheel_and_pedals_stay_as_today) {
  const texup::ArtImage a = Icons();
  CHECK_EQ(At(a, 65.0f, 180.0f), kToday);
  CHECK_EQ(At(a, 65.0f, 220.0f), kToday);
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

TEST(art_weight_is_the_same_however_the_quad_is_turned) {
  for (const float s : {0.7f, 0.9f, 1.2f, 2.0f, 4.0f}) {  // internal pixels per texel
    float u0 = 0, v0 = 0;
    texup::ArtFootprint(1 / s, 0, 0, 1 / s, u0, v0);
    for (int deg = 0; deg <= 180; deg += 5) {
      const float t = static_cast<float>(deg) * 3.14159265f / 180, c = std::cos(t) / s, n = std::sin(t) / s;
      float fwu = 0, fwv = 0;
      texup::ArtFootprint(c, n, -n, c, fwu, fwv);
      CHECK(std::fabs(fwu - u0) < 1e-5f);
      CHECK(std::fabs(fwv - v0) < 1e-5f);
      for (const texup::ArtKind k : {texup::ArtKind::Line, texup::ArtKind::Frame})
        CHECK(std::fabs(texup::ArtWeight(k, fwu, fwv) - texup::ArtWeight(k, u0, v0)) < 1e-3f);
    }
  }
  CHECK_EQ(texup::ArtWeight(texup::ArtKind::Line, 1 / 1.2f, 1 / 1.2f), 1.0f);  // a map at little more than a pixel per texel
  CHECK_EQ(texup::ArtWeight(texup::ArtKind::Line, 1 / 0.7f, 1 / 0.7f), 0.0f);
  CHECK_EQ(texup::ArtWeight(texup::ArtKind::Frame, 1 / 1.2f, 1 / 1.2f), 0.0f);
  CHECK_EQ(texup::ArtWeight(texup::ArtKind::Frame, 0.25f, 0.25f), 1.0f);
}

TEST(art_is_looked_for_only_in_textures_of_its_sizes) {
  CHECK(texup::IsSharpArtSize(256, 256));  // maps
  CHECK(texup::IsSharpArtSize(128, 64));   // mirror frame
  CHECK(texup::IsSharpArtSize(128, 16));   // a 96 x 16 strip in its GS texture
  CHECK(!texup::IsSharpArtSize(8, 8));
}

TEST(art_helper_keeps_only_the_bytes_the_shader_reads) {
  const auto make = [](std::uint64_t hash, texup::Helper& out) {
    const int i = Find(hash);
    const std::vector<std::uint32_t> px(static_cast<std::size_t>(texup::kSharpArt[i].w) * texup::kSharpArt[i].h, 0x7F000000u);
    return texup::MakeArtHelper(i, px, out);
  };
  texup::Helper star, dial;
  CHECK(make(0xEBC1E80E4A87D609ull, star));
  CHECK(make(0x4C2EEF81A31D38F0ull, dial));
  CHECK_EQ(star.bpp, 1u);
  CHECK_EQ(dial.bpp, 2u);
  CHECK_EQ(star.bytes.size(), static_cast<std::size_t>(star.w) * star.h);
  CHECK_EQ(dial.bytes.size(), static_cast<std::size_t>(dial.w) * dial.h * 2);
  const texup::ArtImage whole = Flat(0xEBC1E80E4A87D609ull, 0x7F000000u);
  for (std::size_t i = 0; i < whole.px.size(); ++i) CHECK_EQ(static_cast<std::uint32_t>(star.bytes[i]), whole.px[i] & 0xFFu);
}

TEST(art_helper_is_not_ready_until_built_and_is_taken_once) {
  std::atomic<bool> go{false};
  texup::HelperBuilder builder(2);
  builder.Request(1, [&](texup::Helper& out) {
    while (!go) std::this_thread::yield();
    out.w = 7;
    return true;
  });
  texup::Helper got;
  CHECK(builder.Get(1) == texup::HelperBuilder::State::Building);
  CHECK(!builder.Take(1, got, false));  // the draw stays as before
  CHECK(builder.Get(0) == texup::HelperBuilder::State::None);
  go = true;
  CHECK(builder.Take(1, got, true));  // a replay waits
  CHECK_EQ(got.w, 7u);
  CHECK(!builder.Take(1, got, true));
  builder.Request(1, [](texup::Helper&) { return true; });  // asked once only
  CHECK(builder.Get(1) == texup::HelperBuilder::State::Taken);
}

TEST(art_helper_released_is_built_again_and_an_old_build_is_dropped) {
  std::atomic<bool> go{false};
  texup::HelperBuilder builder(1);
  const auto width = [&](std::uint32_t w) {
    return [&go, w](texup::Helper& out) {
      while (!go) std::this_thread::yield();
      out.w = w;
      return true;
    };
  };
  builder.Request(0, width(1));
  builder.Release(0);  // while it is being built
  CHECK(builder.Get(0) == texup::HelperBuilder::State::None);
  builder.Request(0, width(2));
  go = true;
  texup::Helper got;
  CHECK(builder.Take(0, got, true));
  CHECK_EQ(got.w, 2u);
  builder.Release(0);  // the uploaded copy is gone
  builder.Request(0, width(3));
  CHECK(builder.Take(0, got, true));
  CHECK_EQ(got.w, 3u);
}

TEST(art_helper_that_cannot_be_built_is_not_tried_again) {
  texup::HelperBuilder builder(1);
  builder.Request(0, [](texup::Helper&) { return false; });
  texup::Helper got;
  CHECK(!builder.Take(0, got, true));
  CHECK(builder.Get(0) == texup::HelperBuilder::State::Failed);
  builder.Request(0, [](texup::Helper&) { return true; });
  CHECK(!builder.Take(0, got, true));
}

TEST(art_helper_thread_that_cannot_start_fails_the_slot_and_drops_the_job) {
  bool refuse = true;
  texup::HelperBuilder builder(2, {}, [&](std::function<void()> run) {
    if (refuse) throw std::system_error(std::make_error_code(std::errc::resource_unavailable_try_again));
    return std::thread(std::move(run));
  });
  const auto held = std::make_shared<int>(0);
  builder.Request(0, [held](texup::Helper&) { return true; });
  CHECK(builder.Get(0) == texup::HelperBuilder::State::Failed);
  CHECK_EQ(held.use_count(), 1L);  // the job is not kept
  texup::Helper got;
  CHECK(!builder.Take(0, got, true));  // does not wait for a build that will not come
  refuse = false;
  builder.Request(1, [](texup::Helper&) { return true; });  // another picture, later: built as usual
  CHECK(builder.Take(1, got, true));
}

MINITEST_MAIN()

// A letter is drawn as two triangles; its texture may arrive before either, or between them.
TEST(what_arrives_while_a_frame_is_drawn_is_used_from_the_next_frame_on) {
  for (int arrival = 0; arrival < 6; ++arrival) {
    texup::FromNextFrame gate;
    for (int frame = 0; frame < 3; ++frame) {
      for (int triangle = 0; triangle < 6; ++triangle) {
        if (frame == 1 && triangle == arrival) gate.Loaded(5);
        CHECK(gate.On(5) == (frame == 2));  // (the whole frame gets one answer)
        CHECK(gate.Has(5) == (frame == 2 || (frame == 1 && triangle >= arrival)));
        CHECK(!gate.On(4) && !gate.Has(4));
      }
      gate.FrameEnd();
    }
  }
  texup::FromNextFrame gate;  // (the last slot there can be)
  gate.Loaded(63);
  gate.FrameEnd();
  CHECK(gate.On(63) && !gate.On(0) && !gate.On(31));
}
