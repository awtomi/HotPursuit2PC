// Few-colour flat art upscaler (upscale.h): the gate (glyph yes, gradient no) and the enlargement (narrow edges, palette colours only).
#include "minitest.h"
#include "upscale.h"

#include <cstdint>
#include <algorithm>
#include <cstdlib>
#include <vector>

namespace {

constexpr std::uint32_t kA = 0xFFC82828u;  // opaque red-ish, straight BGRA
constexpr std::uint32_t kB = 0xFF2850D0u;  // opaque blue-ish

// 16 x 16: transparent, a 4-wide block of colour A (x 4..7) beside a block of colour B (x 8..11), rows 4..11.
std::vector<std::uint32_t> TwoColourGlyph() {
  std::vector<std::uint32_t> t(16 * 16, 0);
  for (int y = 4; y < 12; ++y)
    for (int x = 4; x < 12; ++x) t[static_cast<std::size_t>(y) * 16 + static_cast<std::size_t>(x)] = x < 8 ? kA : kB;
  return t;
}

int Ch(std::uint32_t v, int c) { return static_cast<int>((v >> (c * 8)) & 0xFF); }
int Dist(std::uint32_t a, std::uint32_t b) {
  int d = 0;
  for (int c = 0; c < 3; ++c) d = std::max(d, std::abs(Ch(a, c) - Ch(b, c)));
  return d;
}
}  // namespace

TEST(gate_accepts_a_glyph_and_rejects_a_gradient) {
  CHECK(texup::IsFewColourFlat(TwoColourGlyph(), 16, 16));
  std::vector<std::uint32_t> ramp(32 * 32);
  for (std::size_t i = 0; i < ramp.size(); ++i) {
    const std::uint32_t v = static_cast<std::uint32_t>((i % 32) * 8);
    ramp[i] = 0xFF000000u | (v << 16) | (v << 8) | v;
  }
  CHECK(!texup::IsFewColourFlat(ramp, 32, 32));
  std::vector<std::uint32_t> keep = {1, 2, 3};
  CHECK(!texup::UpscaleFewColour(ramp, 32, 32, 4, keep));
  CHECK_EQ(keep.size(), 3u);  // untouched when not applicable
}

TEST(gate_ignores_faint_alpha_and_merges_noise) {
  std::vector<std::uint32_t> t = TwoColourGlyph();
  t[0] = 0x0F123456u;                 // alpha 15: not art
  t[5 * 16 + 5] = kA + 0x00040302u;   // dither noise on colour A
  CHECK(texup::IsFewColourFlat(t, 16, 16));
  CHECK(!texup::IsFewColourFlat(t, 16, 16, 1));  // two colours do not fit in one
  CHECK(!texup::IsFewColourFlat(std::vector<std::uint32_t>(16 * 16, 0), 16, 16));  // nothing visible: not applicable
}

TEST(edges_are_about_one_output_pixel_wide_and_colours_stay_in_the_palette) {
  std::vector<std::uint32_t> big;
  REQUIRE(texup::UpscaleFewColour(TwoColourGlyph(), 16, 16, 4, big));
  CHECK_EQ(big.size(), static_cast<std::size_t>(64 * 64));
  const std::size_t row = 8 * 4 + 1;  // inside the glyph rows
  int soft = 0, mixed = 0, stray = 0;
  for (std::size_t x = 0; x < 64; ++x) {
    const std::uint32_t v = big[row * 64 + x];
    const int a = v >> 24;
    if (a > 8 && a < 247) ++soft;             // silhouette ramp
    if (a >= 247 && Dist(v, kA) > 3 && Dist(v, kB) > 3) ++mixed;  // colour boundary ramp
    if (a == 0 && v != 0 && Dist(v, kA) > 1 && Dist(v, kB) > 1) ++stray;  // (hidden colour under alpha 0 is a palette colour: no dark fringe)
  }
  CHECK(soft <= 4);   // (pixel-aligned edges are crisp already; sub-pixel ones are tested below) two edges, each about one output pixel
  CHECK(mixed <= 2);  // fill-to-fill boundary: about one output pixel
  CHECK_EQ(stray, 0);
  // the interior is exactly the palette colour; the glyph's two halves sit where the source puts them (texel 8 starts at output 32)
  CHECK(Dist(big[row * 64 + 20], kA) <= 1);
  CHECK(Dist(big[row * 64 + 44], kB) <= 1);
  CHECK_EQ(big[row * 64 + 4] >> 24, 0u);
  CHECK_EQ(big[row * 64 + 60] >> 24, 0u);
}

TEST(opaque_pixels_are_never_a_colour_outside_the_palette_except_on_a_boundary) {
  std::vector<std::uint32_t> big;
  REQUIRE(texup::UpscaleFewColour(TwoColourGlyph(), 16, 16, 8, big));
  int off = 0;
  for (std::uint32_t v : big)
    if ((v >> 24) == 255 && Dist(v, kA) > 3 && Dist(v, kB) > 3) ++off;
  CHECK(off <= 2 * 8 * 8 * 2);  // at most about one output pixel along the 8 source texels of the boundary, per row of 64
}

TEST(a_soft_source_edge_gives_a_one_pixel_alpha_edge_without_halo) {
  std::vector<std::uint32_t> t(8 * 8, 0);
  for (int y = 0; y < 8; ++y) {  // columns 2..5: alpha 96, 255, 255, 96 in one flat colour; the hidden colour under 0 is black
    t[static_cast<std::size_t>(y) * 8 + 2] = (96u << 24) | (kA & 0xFFFFFFu);
    t[static_cast<std::size_t>(y) * 8 + 3] = kA;
    t[static_cast<std::size_t>(y) * 8 + 4] = kA;
    t[static_cast<std::size_t>(y) * 8 + 5] = (96u << 24) | (kA & 0xFFFFFFu);
  }
  std::vector<std::uint32_t> big;
  REQUIRE(texup::UpscaleFewColour(t, 8, 8, 4, big));
  int soft = 0;
  for (std::size_t x = 0; x < 32; ++x) {
    const std::uint32_t v = big[16 * 32 + x];
    if ((v >> 24) != 0) CHECK(Dist(v, kA) <= 1);  // never darker/lighter than the fill: no halo
    if ((v >> 24) > 8 && (v >> 24) < 247) ++soft;
  }
  CHECK(soft >= 1);
  CHECK(soft <= 4);
}

TEST(a_diagonal_edge_is_antialiased_over_one_pixel) {
  std::vector<std::uint32_t> t(16 * 16, 0);
  for (int y = 0; y < 16; ++y)
    for (int x = 0; x < 16; ++x)
      if (x + y < 16) t[static_cast<std::size_t>(y) * 16 + static_cast<std::size_t>(x)] = kA;
  std::vector<std::uint32_t> big;
  REQUIRE(texup::UpscaleFewColour(t, 16, 16, 4, big));
  int soft = 0, solid = 0;
  for (std::uint32_t v : big) {
    if ((v >> 24) > 8 && (v >> 24) < 247) ++soft;
    if ((v >> 24) >= 247) ++solid;
  }
  CHECK(soft >= 32);          // an antialiased line along the diagonal
  CHECK(soft <= solid / 4);   // but a thin one
}

TEST(deterministic) {
  std::vector<std::uint32_t> a, b;
  REQUIRE(texup::UpscaleFewColour(TwoColourGlyph(), 16, 16, 4, a));
  REQUIRE(texup::UpscaleFewColour(TwoColourGlyph(), 16, 16, 4, b));
  CHECK(a == b);
}

// ---- glyph art (ADR 0027) ----
namespace {
constexpr std::uint32_t kFill = 0xFFDEDEDEu, kOutline = 0xFF000000u, kRamp = 0xFF737373u;

// 32 x 24: a white bar (x 8..23, y 8..15) with a one-texel black outline, a grey texel of antialiasing between fill and outline, and a
// partly transparent rim (alpha 64) around the outline: the shape of the game's font textures.
std::vector<std::uint32_t> FontGlyph() {
  std::vector<std::uint32_t> t(32 * 24, 0);
  const auto at = [&](int x, int y) -> std::uint32_t& { return t[static_cast<std::size_t>(y) * 32 + static_cast<std::size_t>(x)]; };
  for (int y = 5; y < 19; ++y)
    for (int x = 5; x < 27; ++x) {
      const int d = std::min(std::min(x - 5, 26 - x), std::min(y - 5, 18 - y));  // 0 rim .. 3 fill
      at(x, y) = d == 0 ? (64u << 24) | 0x000000u : d == 1 ? kOutline : d == 2 ? kRamp : kFill;
    }
  return t;
}
}  // namespace

TEST(glyph_gate_accepts_font_art_and_rejects_gradients_foliage_and_smoke) {
  CHECK(texup::IsGlyph(FontGlyph(), 32, 24));
  std::vector<std::uint32_t> ramp(32 * 32);  // an opaque gradient: no cut-out
  for (std::size_t i = 0; i < ramp.size(); ++i) {
    const std::uint32_t v = static_cast<std::uint32_t>((i % 32) * 8);
    ramp[i] = 0xFF000000u | (v << 16) | (v << 8) | v;
  }
  CHECK(!texup::IsGlyph(ramp, 32, 32));
  std::vector<std::uint32_t> leaves(32 * 32, 0);  // dark noisy greens on transparent
  std::uint32_t r = 12345;
  for (std::size_t i = 0; i < leaves.size(); ++i) {
    r = r * 1664525u + 1013904223u;
    if ((r >> 28) < 9) leaves[i] = 0xFF000000u | (((r >> 8) & 0x30u) << 16) | ((40u + ((r >> 12) & 0x3Fu)) << 8) | ((r >> 20) & 0x1Fu);
  }
  CHECK(!texup::IsGlyph(leaves, 32, 32));
  std::vector<std::uint32_t> smoke(32 * 32, 0);  // soft white haze: mostly partly transparent
  for (std::size_t i = 0; i < smoke.size(); ++i) smoke[i] = ((40u + static_cast<std::uint32_t>(i % 90)) << 24) | 0xE0E0E0u;
  CHECK(!texup::IsGlyph(smoke, 32, 32));
  CHECK(!texup::IsGlyph(std::vector<std::uint32_t>(32 * 24, 0), 32, 24));       // empty
  CHECK(!texup::IsGlyph(std::vector<std::uint32_t>(4 * 4, kFill), 4, 4));        // too small
}

TEST(glyph_upscale_has_one_pixel_edges_and_no_halo) {
  std::vector<std::uint32_t> big;
  REQUIRE(texup::UpscaleGlyph(FontGlyph(), 32, 24, 8, big));
  CHECK_EQ(big.size(), static_cast<std::size_t>(256 * 192));
  // a row through the middle of the bar: the silhouette alpha ramps, the colours stay inks (fill, outline, merged ramp), nothing brighter
  // than the fill and nothing outside them at alpha > 0 (no halo of a hidden colour)
  const std::size_t row = 12 * 8 + 3;
  int soft = 0, transitions = 0;
  std::uint32_t prev = big[row * 256];
  for (std::size_t x = 0; x < 256; ++x) {
    const std::uint32_t v = big[row * 256 + x];
    const int a = static_cast<int>(v >> 24);
    if (a > 8 && a < 247) ++soft;
    if (a > 8) CHECK(Ch(v, 0) <= 0xDE + 2 && Ch(v, 1) <= 0xDE + 2 && Ch(v, 2) <= 0xDE + 2);
    if ((v >> 24) != (prev >> 24) || Dist(v, prev) > 24) ++transitions;
    prev = v;
  }
  CHECK(soft <= 2 * 10);        // two silhouette edges, each a few output pixels at most (the rim texel is 8 wide)
  CHECK(transitions >= 4);      // silhouette in, outline, fill, ... they are there
  // the fill is the fill colour in the middle of the bar
  CHECK(Dist(big[row * 256 + 128], kFill) <= 40);
  CHECK_EQ(big[row * 256 + 2] >> 24, 0u);
}

TEST(glyph_upscale_is_deterministic_and_refuses_what_is_not_a_glyph) {
  std::vector<std::uint32_t> a, b;
  REQUIRE(texup::UpscaleGlyph(FontGlyph(), 32, 24, 4, a));
  REQUIRE(texup::UpscaleGlyph(FontGlyph(), 32, 24, 4, b));
  CHECK(a == b);
  std::vector<std::uint32_t> keep = {1, 2, 3};
  CHECK(!texup::UpscaleGlyph(FontGlyph(), 32, 24, 1, keep));  // scale out of range
  CHECK_EQ(keep.size(), 3u);
}

MINITEST_MAIN()
