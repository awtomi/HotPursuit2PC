// Few-colour flat art upscaler (upscale.h): the gate (glyph yes, gradient no) and the enlargement (narrow edges, palette colours only).
#include "minitest.h"
#include "upscale.h"

#include <cstdint>
#include <algorithm>
#include <cmath>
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

// The empty Select Car platform: an opaque dark ramp. Its 48 greys are within reach of four seeds, which gave four flat bands.
TEST(gate_rejects_an_opaque_dark_ramp) {
  std::vector<std::uint32_t> ramp(48 * 16);
  for (std::size_t i = 0; i < ramp.size(); ++i) ramp[i] = 0xFF000000u | static_cast<std::uint32_t>(i % 48) * 0x010101u;  // 0..47
  CHECK(!texup::IsFewColourFlat(ramp, 48, 16));
  std::vector<std::uint32_t> keep = {1};
  CHECK(!texup::UpscaleFewColour(ramp, 48, 16, 4, keep));
  CHECK_EQ(keep.size(), 1u);
  const std::vector<std::uint32_t> big = texup::Upscale(ramp, 48, 16, 4, texup::Filter::Lanczos);  // what the tool does instead
  int step = 0;
  for (std::size_t x = 8; x < 184; ++x) step = std::max(step, Dist(big[8 * 192 + x], big[8 * 192 + x - 1]));
  CHECK(step <= 2);  // no step of a band
  for (std::uint32_t& v : ramp) v = 0xFF000000u | (v & 0xFFu) / 2 * 0x010101u;  // 24 colours: still flat art
  CHECK(texup::IsFewColourFlat(ramp, 48, 16));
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
constexpr std::uint32_t kFill = 0xFFDEDEDEu, kOutline = 0xFF000000u, kRamp = 0xFF555555u;

// 32 x 24: a white bar (x 8..23, y 8..15) with a one-texel black outline, a grey texel of antialiasing between fill and outline, and a
// partly transparent rim (alpha 64) around the outline (the ramp texel on every fourth texel of its ring): the shape of the game's font textures.
std::vector<std::uint32_t> FontGlyph() {
  std::vector<std::uint32_t> t(32 * 24, 0);
  const auto at = [&](int x, int y) -> std::uint32_t& { return t[static_cast<std::size_t>(y) * 32 + static_cast<std::size_t>(x)]; };
  for (int y = 5; y < 19; ++y)
    for (int x = 5; x < 27; ++x) {
      const int d = std::min(std::min(x - 5, 26 - x), std::min(y - 5, 18 - y));  // 0 rim .. 3 fill
      at(x, y) = d == 0 ? (64u << 24) | 0x000000u : d == 1 ? kOutline : d == 2 ? (((x + y) % 4 == 0) ? kRamp : kFill) : kFill;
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

// ---- glyph sampler (text sharpness v3): the kernel the GPU's GlyphSample mirrors ----
namespace {
constexpr std::uint32_t kWhite = 0x00FFFFFFu;

// 32 x 32 white coverage art: alpha = the share of the texel inside `inside(x, y)` (16 x 16 sub-samples) times 255.
template <typename F>
std::vector<std::uint32_t> Coverage(F inside) {
  std::vector<std::uint32_t> t(32 * 32, 0);
  for (int y = 0; y < 32; ++y)
    for (int x = 0; x < 32; ++x) {
      int n = 0;
      for (int sy = 0; sy < 16; ++sy)
        for (int sx = 0; sx < 16; ++sx) n += inside(static_cast<double>(x) + (sx + 0.5) / 16.0, static_cast<double>(y) + (sy + 0.5) / 16.0) ? 1 : 0;
      t[static_cast<std::size_t>(y) * 32 + static_cast<std::size_t>(x)] = (static_cast<std::uint32_t>(n * 255 / 256) << 24) | kWhite;
    }
  return t;
}

texup::GlyphInks WhiteInk() {
  texup::GlyphInks ink;
  ink.mode = 2;
  for (int k = 0; k < 3; ++k) ink.hi[k] = 255;
  return ink;
}

std::vector<std::uint32_t> Render(const std::vector<std::uint32_t>& px, std::uint32_t w, std::uint32_t h, std::uint32_t scale, const texup::GlyphInks& ink,
                                  float opaque, const int* rect = nullptr) {
  std::vector<std::uint32_t> out(static_cast<std::size_t>(w) * scale * h * scale);
  for (std::uint32_t oy = 0; oy < h * scale; ++oy)
    for (std::uint32_t ox = 0; ox < w * scale; ++ox)
      out[static_cast<std::size_t>(oy) * w * scale + ox] = texup::GlyphSampleCpu(px, w, h, (static_cast<float>(ox) + 0.5f) / static_cast<float>(scale),
                                                                              (static_cast<float>(oy) + 0.5f) / static_cast<float>(scale), ink, opaque,
                                                                              0.375f / static_cast<float>(scale), rect);
  return out;
}

// The x (output pixels) where the row's alpha first falls below half of `opaque`, linear between the two pixel centres around it; -1: none.
double Crossing(const std::vector<std::uint32_t>& img, std::size_t width, std::size_t row, double opaque, std::size_t from) {
  for (std::size_t x = from + 1; x < width; ++x) {
    const double a0 = static_cast<double>(img[row * width + x - 1] >> 24), a1 = static_cast<double>(img[row * width + x] >> 24);
    if (a0 >= 0.5 * opaque && a1 < 0.5 * opaque) return static_cast<double>(x - 1) + 0.5 + (a0 - 0.5 * opaque) / (a0 - a1);
  }
  return -1;
}

// Rows yLo..yHi (texels): the half-alpha crossing against ideal(y in texels) * 8 output pixels, and the row-to-row step against the ideal's.
template <typename F>
void CheckEdge(const std::vector<std::uint32_t>& img, double yLo, double yHi, F ideal) {
  double prev = -1, prevIdeal = 0;
  for (std::size_t oy = static_cast<std::size_t>(yLo * 8); oy < static_cast<std::size_t>(yHi * 8); ++oy) {
    const double yTex = (static_cast<double>(oy) + 0.5) / 8.0;
    const double want = ideal(yTex) * 8.0;
    const double got = Crossing(img, 256, oy, 255.0, 0);
    REQUIRE(got >= 0);
    CHECK(std::abs(got - want) <= 0.8);
    if (prev >= 0) CHECK(std::abs((got - prev) - (want - prevIdeal)) <= 0.8);
    prev = got;
    prevIdeal = want;
  }
}
}  // namespace

TEST(glyph_sampler_diagonal_and_disc_edges_are_smooth_at_8x) {
  // 45 degree antialiased edge: inside where x + y < 24.3
  const std::vector<std::uint32_t> diag = Coverage([](double x, double y) { return x + y < 24.3; });
  const std::vector<std::uint32_t> img = Render(diag, 32, 32, 8, WhiteInk(), 255.0f);
  CheckEdge(img, 8.0, 16.0, [](double y) { return 24.3 - y; });
  // a disc of radius 10 texels at (16, 16): the left edge, away from the top and bottom where the edge turns horizontal
  const std::vector<std::uint32_t> disc = Coverage([](double x, double y) { return (x - 16) * (x - 16) + (y - 16) * (y - 16) < 100.0; });
  const std::vector<std::uint32_t> big = Render(disc, 32, 32, 8, WhiteInk(), 255.0f);
  CheckEdge(big, 10.0, 22.0, [](double y) { return 16.0 + std::sqrt(100.0 - (y - 16) * (y - 16)); });
}

TEST(glyph_sampler_fill_is_solid_thin_strokes_survive_and_square_corners_stay_filled) {
  const std::vector<std::uint32_t> sq = Coverage([](double x, double y) { return x >= 8 && x < 24 && y >= 8 && y < 24; });
  const texup::GlyphInks ink = WhiteInk();
  const auto at = [&](const std::vector<std::uint32_t>& t, float u, float v) { return static_cast<int>(texup::GlyphSampleCpu(t, 32, 32, u, v, ink, 255.0f, 0.375f / 4.0f) >> 24); };
  CHECK_EQ(at(sq, 16.0f, 16.0f), 255);  // the interior is fully solid
  CHECK(at(sq, 12.0f, 8.6f) >= 250);    // 0.6 texel inside an edge: solid
  CHECK(at(sq, 7.4f, 16.0f) <= 5);      // 0.6 texel outside: clear (the cut did not grow the shape)
  CHECK(at(sq, 8.3f, 8.3f) >= 200);     // 0.3 texel inside a convex corner: filled (a cut at 0.5 of the pure B-spline gave ~40 % there)
  const std::vector<std::uint32_t> line = Coverage([](double x, double) { return x >= 15 && x < 16; });  // a 1 texel stroke
  CHECK(at(line, 15.5f, 16.0f) >= 230);
}

TEST(glyph_sampler_font_has_no_dots_between_the_inks_and_keeps_the_ink_colours) {
  std::vector<std::uint32_t> big;
  REQUIRE(texup::UpscaleGlyph(FontGlyph(), 32, 24, 8, big));
  texup::GlyphInks ink;
  REQUIRE(texup::ClassifyGlyph(FontGlyph(), 32, 24, ink));
  const std::uint32_t lo = 0xFF000000u | (static_cast<std::uint32_t>(ink.lo[2]) << 16) | (static_cast<std::uint32_t>(ink.lo[1]) << 8) | ink.lo[0];
  const std::uint32_t hi = 0xFF000000u | (static_cast<std::uint32_t>(ink.hi[2]) << 16) | (static_cast<std::uint32_t>(ink.hi[1]) << 8) | ink.hi[0];
  const auto stray = [&](std::uint32_t v) { return (v >> 24) >= 247 && Dist(v, lo) > 24 && Dist(v, hi) > 24; };
  const auto nearLo = [&](std::uint32_t v) { return Dist(v, lo) <= 24; };
  const auto nearHi = [&](std::uint32_t v) { return Dist(v, hi) <= 24; };
  int runs = 0;
  for (int axis = 0; axis < 2; ++axis) {
    const std::size_t lines = axis == 0 ? 192 : 256, len = axis == 0 ? 256 : 192;
    for (std::size_t l = 0; l < lines; ++l) {
      const auto at = [&](std::size_t k) { return axis == 0 ? big[l * 256 + k] : big[k * 256 + l]; };
      for (std::size_t i = 0; i < len;) {
        if (!stray(at(i))) { ++i; continue; }
        std::size_t j = i;
        while (j < len && stray(at(j))) ++j;
        ++runs;
        // a transition run (a few pixels, longer where the boundary runs along the line): between the outline ink and the fill ink, or a
        // faint wobble (within a third of the inks' contrast) of one ink - never a grey dot
        CHECK(j - i <= 6);
        REQUIRE(i > 0 && j < len);
        const bool across = (nearLo(at(i - 1)) && nearHi(at(j))) || (nearHi(at(i - 1)) && nearLo(at(j)));
        int wobble = 0;
        for (std::size_t k = i; k < j; ++k) wobble = std::max(wobble, std::min(Dist(at(k), lo), Dist(at(k), hi)));
        CHECK(across || wobble <= Dist(lo, hi) / 3);
        i = j;
      }
    }
  }
  CHECK(runs > 0);  // there is a fill/outline boundary to check
}

TEST(glyph_sampler_never_reads_beyond_the_clamp_rect) {
  std::vector<std::uint32_t> t(32 * 32, 0);  // white art in x 4..11, red art in x 12..15 (another quad's texels)
  for (int y = 4; y < 20; ++y)
    for (int x = 4; x < 16; ++x) t[static_cast<std::size_t>(y) * 32 + static_cast<std::size_t>(x)] = x < 12 ? 0xF0FFFFFFu : 0xF00000FFu;
  const int rect[4] = {0, 0, 11, 31};
  const texup::GlyphInks ink = WhiteInk();
  int redWithout = 0;
  for (float u = 9.0f; u < 15.0f; u += 0.05f)
    for (float v = 8.0f; v < 16.0f; v += 0.5f) {
      const std::uint32_t with = texup::GlyphSampleCpu(t, 32, 32, u, v, ink, 240.0f, 0.05f, rect);
      CHECK((with >> 24) == 0 || (Ch(with, 1) >= 250 && Ch(with, 2) >= 250));  // (white only: no red)
      const std::uint32_t without = texup::GlyphSampleCpu(t, 32, 32, u, v, ink, 240.0f, 0.05f);
      if ((without >> 24) != 0 && Ch(without, 1) < 128) ++redWithout;
    }
  CHECK(redWithout > 0);  // the control: without the rect the red texels do show
}

TEST(glyph_classification_finds_the_two_inks_and_survives_gs_alpha) {
  texup::GlyphInks ink;
  REQUIRE(texup::ClassifyGlyph(FontGlyph(), 32, 24, ink));
  CHECK_EQ(ink.mode, 1);
  for (int k = 0; k < 3; ++k) {
    CHECK(std::abs(static_cast<int>(ink.lo[k]) - 0) <= 8);
    CHECK(std::abs(static_cast<int>(ink.hi[k]) - 0xDE) <= 8);
  }
  std::vector<std::uint32_t> gs = FontGlyph();  // the GPU's textures hold alpha as GS units (128 opaque): halved, then expanded back
  for (std::uint32_t& v : gs) v = (v & 0x00FFFFFFu) | (std::min<std::uint32_t>(255, (v >> 25) * 2) << 24);
  texup::GlyphInks again;
  CHECK(texup::ClassifyGlyph(gs, 32, 24, again));
  CHECK_EQ(again.mode, 1);
  texup::GlyphInks many;
  std::vector<std::uint32_t> ramp(32 * 32, 0xFF808080u);  // no cut-out: not a glyph
  CHECK(!texup::ClassifyGlyph(ramp, 32, 32, many));
  CHECK_EQ(many.mode, 0);
}

// A gradient-filled outlined glyph (an orange HUD label): alpha-defined silhouette (a disc of radius 10), a dark outline ring, a fill that
// shades from light orange at the top to dark orange at the bottom. The few-ink test fails on the gradient: mode 2 (alpha cut, colour follows).
namespace {
std::vector<std::uint32_t> OrangeGradientDisc() {
  std::vector<std::uint32_t> t = Coverage([](double x, double y) { return (x - 16) * (x - 16) + (y - 16) * (y - 16) < 100.0; });
  for (int y = 0; y < 32; ++y)
    for (int x = 0; x < 32; ++x) {
      std::uint32_t& v = t[static_cast<std::size_t>(y) * 32 + static_cast<std::size_t>(x)];
      const double d = std::sqrt((x + 0.5 - 16) * (x + 0.5 - 16) + (y + 0.5 - 16) * (y + 0.5 - 16));
      std::uint32_t r = 20, g = 20, b = 20;  // outline
      if (d < 8.0) {
        const double k = (y - 6) / 20.0;  // 0 at the top .. 1 at the bottom of the disc
        r = 255;
        g = static_cast<std::uint32_t>(230.0 - 170.0 * std::clamp(k, 0.0, 1.0));
        b = static_cast<std::uint32_t>(90.0 - 70.0 * std::clamp(k, 0.0, 1.0));
      }
      v = (v & 0xFF000000u) | (r << 16) | (g << 8) | b;
    }
  return t;
}
}  // namespace

TEST(glyph_gradient_fill_outlined_art_is_mode_2_with_smooth_silhouette_and_no_dots) {
  const std::vector<std::uint32_t> src = OrangeGradientDisc();
  texup::GlyphInks ink;
  REQUIRE(texup::ClassifyGlyph(src, 32, 32, ink));
  CHECK_EQ(ink.mode, 2);
  const std::vector<std::uint32_t> big = Render(src, 32, 32, 8, ink, 255.0f);
  CheckEdge(big, 10.0, 22.0, [](double y) { return 16.0 + std::sqrt(100.0 - (y - 16) * (y - 16)); });
  // no dots: where output pixel and neighbours are opaque, the colour never jumps (a gradient and a blurred outline step, nothing else)
  int jumps = 0, opaque = 0;
  for (std::size_t y = 1; y < 255; ++y)
    for (std::size_t x = 1; x < 255; ++x) {
      const std::uint32_t v = big[y * 256 + x];
      if ((v >> 24) < 247) continue;
      ++opaque;
      for (const std::size_t n : {(y - 1) * 256 + x, (y + 1) * 256 + x, y * 256 + x - 1, y * 256 + x + 1})
        if ((big[n] >> 24) >= 247 && Dist(v, big[n]) > 40) ++jumps;
    }
  CHECK(opaque > 1000);
  CHECK_EQ(jumps, 0);
  // the gradient survives: the top of the fill is lighter (more green) than its bottom
  CHECK(Ch(big[(12 * 8) * 256 + 16 * 8], 1) > Ch(big[(20 * 8) * 256 + 16 * 8], 1) + 40);
}

TEST(glyph_classification_text_like_colours_only_for_the_silhouette_route) {
  std::vector<std::uint32_t> green(32 * 32, 0);  // a cut-out disc of mid greens: no dark outline, no bright fill
  for (int y = 0; y < 32; ++y)
    for (int x = 0; x < 32; ++x)
      if ((x - 16) * (x - 16) + (y - 16) * (y - 16) < 100) green[static_cast<std::size_t>(y) * 32 + static_cast<std::size_t>(x)] = 0xFF000000u | (static_cast<std::uint32_t>(70 + (x * 7 + y * 13) % 50) << 8);
  texup::GlyphInks gi;
  CHECK(!texup::ClassifyGlyph(green, 32, 32, gi));
}

TEST(screen_space_ui_prim_is_decided_by_its_geometry) {
  const float flatLo[3] = {0.004f, 0.004f, 0.004f}, flatHi[3] = {1.f, 1.f, 1.f}, q1[3] = {1.f, 1.f, 1.f};
  CHECK(texup::IsScreenSpaceUi(flatLo, q1, 3, true));   // menu text
  CHECK(texup::IsScreenSpaceUi(flatHi, q1, 3, true));   // HUD
  const float slope[3] = {0.004f, 0.006f, 0.004f}, mid[3] = {0.5f, 0.5f, 0.5f}, persp[3] = {1.f, 0.7f, 0.9f};
  CHECK(!texup::IsScreenSpaceUi(slope, q1, 3, true));   // a surface sloping in depth
  CHECK(!texup::IsScreenSpaceUi(mid, q1, 3, true));     // the frozen world: flat but mid-depth
  CHECK(!texup::IsScreenSpaceUi(flatLo, persp, 3, true));  // perspective Q: a 3D surface
  CHECK(texup::IsScreenSpaceUi(flatLo, persp, 3, false));  // (UV primitives carry no Q)
}

TEST(glyph_sampler_is_deterministic) {
  const std::vector<std::uint32_t> a = Render(FontGlyph(), 32, 24, 4, WhiteInk(), 255.0f);
  const std::vector<std::uint32_t> b = Render(FontGlyph(), 32, 24, 4, WhiteInk(), 255.0f);
  CHECK(a == b);
}

// ---- UI art (mode 3): logos and button legends ----
namespace {
constexpr int kLw = 64, kLh = 48, kUiScale = 8;
double GlowAlpha(double x, double y) {  // the analytic soft glow (centre 50,24 radius 12; peak 200)
  const double r = std::sqrt((x - 50.0) * (x - 50.0) + (y - 24.0) * (y - 24.0));
  return r >= 12.0 ? 0.0 : 100.0 * (1.0 + std::cos(3.14159265358979 * r / 12.0));
}
std::uint32_t Pack(int a, int r, int g, int b) {
  return (static_cast<std::uint32_t>(a) << 24) | (static_cast<std::uint32_t>(b) << 16) | (static_cast<std::uint32_t>(g) << 8) | static_cast<std::uint32_t>(r);
}
// A logo: blue band (x 4..35, y 12..35) with a chrome gradient letter (x 12..27, y 16..31; 255 down to 190) and a red soft glow beside it.
std::vector<std::uint32_t> Logo() {
  std::vector<std::uint32_t> t(static_cast<std::size_t>(kLw) * kLh, 0);
  for (int y = 0; y < kLh; ++y)
    for (int x = 0; x < kLw; ++x) {
      std::uint32_t& px = t[static_cast<std::size_t>(y) * kLw + static_cast<std::size_t>(x)];
      if (x >= 4 && x < 36 && y >= 12 && y < 36) px = Pack(255, 30, 60, 200);
      if (x >= 12 && x < 28 && y >= 16 && y < 32) {
        const int g = 255 - (y - 16) * 65 / 15;
        px = Pack(255, g, g, g);
      }
      const int ga = static_cast<int>(std::floor(GlowAlpha(x + 0.5, y + 0.5) + 0.5));
      if (x >= 38 && ga > 0) px = Pack(ga, 220, 40, 40);
    }
  return t;
}
std::uint32_t UiAt(const std::vector<std::uint32_t>& px, double u, double v) {
  return texup::UiArtSampleCpu(px, kLw, kLh, static_cast<float>(u), static_cast<float>(v), 255.0f, 0.375f / kUiScale);
}
std::vector<std::uint32_t> UiRender(const std::vector<std::uint32_t>& px) {
  std::vector<std::uint32_t> out(static_cast<std::size_t>(kLw) * kUiScale * kLh * kUiScale);
  for (int oy = 0; oy < kLh * kUiScale; ++oy)
    for (int ox = 0; ox < kLw * kUiScale; ++ox)
      out[static_cast<std::size_t>(oy) * kLw * kUiScale + static_cast<std::size_t>(ox)] = UiAt(px, (ox + 0.5) / kUiScale, (oy + 0.5) / kUiScale);
  return out;
}
// Output-pixel position where channel `ch` (0 red, 3 alpha) along row y crosses `level`, linear between pixel centres; -1 none.
double ChanCross(const std::vector<std::uint32_t>& img, int y, int from, int to, int ch, double level) {
  const auto val = [&](int x) { return static_cast<double>((img[static_cast<std::size_t>(y) * kLw * kUiScale + static_cast<std::size_t>(x)] >> (8 * ch)) & 0xFF); };
  const bool up = val(to) > val(from);
  for (int x = from; x != to; x += up ? 1 : -1) {
    const double a = val(x), b = val(x + (up ? 1 : -1));
    if ((a - level) * (b - level) <= 0 && a != b) return x + 0.5 + (up ? 1 : -1) * (level - a) / (b - a);
  }
  return -1;
}
}  // namespace

TEST(ui_art_classified_as_mode_3) {
  std::vector<std::uint32_t> rich = Logo();  // shaded art (many colours): not a few-ink glyph
  for (int y = 0; y < kLh; ++y)
    for (int x = 0; x < kLw; ++x) {
      std::uint32_t& p = rich[static_cast<std::size_t>(y) * kLw + static_cast<std::size_t>(x)];
      if ((p >> 24) == 255) p = Pack(255, (x * 37 + y * 11) % 256, (x * 5 + y * 29) % 256, (x * 17 + y * 3) % 256);
    }
  texup::GlyphInks ink;
  CHECK(!texup::ClassifyGlyph(rich, kLw, kLh, ink));  // (not without the UI gate's say-so)
  CHECK(texup::ClassifyGlyph(rich, kLw, kLh, ink, true));
  CHECK(ink.mode == 3);
  std::vector<std::uint32_t> opaqueOnly(static_cast<std::size_t>(kLw) * kLh, Pack(255, 90, 120, 60));
  texup::GlyphInks none;
  CHECK(!texup::ClassifyGlyph(opaqueOnly, kLw, kLh, none, true));  // a full picture (no cut-out) is not UI art
}

TEST(ui_art_silhouette_and_internal_edge_are_crisp) {
  const std::vector<std::uint32_t> img = UiRender(Logo());
  // silhouette: the band's left edge is at texel x = 4 (output 32); the 50 % crossing sits within 0.8 output px of it, in about one pixel
  const double s50 = ChanCross(img, 24 * kUiScale + 4, 16, 64, 3, 127.5);
  CHECK(s50 > 0 && std::abs(s50 - 32.0) <= 0.8);
  const double s10 = ChanCross(img, 24 * kUiScale + 4, 16, 64, 3, 25.5), s90 = ChanCross(img, 24 * kUiScale + 4, 16, 64, 3, 229.5);
  CHECK(s10 > 0 && s90 > 0 && s90 - s10 <= 1.5);
  // internal letter / band edge (texel x = 12, output 96), red channel: 30 on the band, the letter's grey (>= 190) beside it
  const int row = 24 * kUiScale + 4;
  const double lo = 30.0, hi = static_cast<double>(img[static_cast<std::size_t>(row) * kLw * kUiScale + 120] & 0xFF);
  const double e10 = ChanCross(img, row, 64, 120, 0, lo + 0.1 * (hi - lo)), e90 = ChanCross(img, row, 64, 120, 0, lo + 0.9 * (hi - lo));
  CHECK(e10 > 0 && e90 > 0 && e90 - e10 <= 1.5);
  CHECK(std::abs((e10 + e90) / 2 - 96.0) <= 1.0);
}

TEST(ui_art_chrome_gradient_is_monotonic_and_not_banded) {
  const std::vector<std::uint32_t> img = UiRender(Logo());
  int prev = 256;
  for (int y = 18 * kUiScale; y < 30 * kUiScale; ++y) {  // two texels in from the letter's edges
    const int g = static_cast<int>(img[static_cast<std::size_t>(y) * kLw * kUiScale + 20 * kUiScale + 4] & 0xFF);
    CHECK(g <= prev);
    CHECK(prev - g <= 2 || prev == 256);  // no steps: it falls by at most 2 per output pixel
    prev = g;
  }
}

TEST(ui_art_glow_stays_smooth_and_keeps_its_colour) {
  const std::vector<std::uint32_t> img = UiRender(Logo());
  for (int oy = 14 * kUiScale; oy < 34 * kUiScale; ++oy)
    for (int ox = 40 * kUiScale; ox < 62 * kUiScale; ++ox) {
      const std::uint32_t p = img[static_cast<std::size_t>(oy) * kLw * kUiScale + static_cast<std::size_t>(ox)];
      const double ref = GlowAlpha((ox + 0.5) / kUiScale, (oy + 0.5) / kUiScale);
      CHECK(std::abs(static_cast<double>(p >> 24) - ref) <= 0.10 * 255.0);
      if ((p >> 24) > 20) CHECK((p & 0xFF) >= 200 && ((p >> 8) & 0xFF) <= 60);  // red stays red: no darkening toward the hidden black
    }
}

TEST(ui_art_has_no_dots_and_is_deterministic) {
  const std::vector<std::uint32_t> a = UiRender(Logo()), b = UiRender(Logo());
  CHECK(a == b);
  const int W = kLw * kUiScale, H = kLh * kUiScale;
  int dots = 0;
  for (int y = 1; y < H - 1; ++y)
    for (int x = 1; x < W - 1; ++x) {
      if ((a[static_cast<std::size_t>(y) * W + static_cast<std::size_t>(x)] >> 24) < 60) continue;
      bool lone = true;
      for (int dy = -1; dy <= 1; ++dy)
        for (int dx = -1; dx <= 1; ++dx)
          if ((dx || dy) && (a[static_cast<std::size_t>(y + dy) * W + static_cast<std::size_t>(x + dx)] >> 24) >= 60) lone = false;
      dots += lone ? 1 : 0;
    }
  CHECK(dots == 0);
}

// Coverage (v0.5.4): every texture class takes part in the chosen scale; none stays at 1x. Glyph, few-colour flat and the Lanczos
// fallback (photo / big or soft flat art / tiny) all give exactly w*s x h*s at 2x, 4x and 8x.
TEST(every_texture_class_reaches_the_chosen_scale_at_2x_4x_and_8x) {
  std::vector<std::uint32_t> ramp(32 * 32);
  for (std::size_t i = 0; i < ramp.size(); ++i) ramp[i] = 0xFF000000u | static_cast<std::uint32_t>((i * 7) & 0xFF) << 16 | static_cast<std::uint32_t>((i * 13) & 0xFF) << 8 | static_cast<std::uint32_t>((i * 29) & 0xFF);
  for (const std::uint32_t s : {2u, 4u, 8u}) {
    std::vector<std::uint32_t> big;
    REQUIRE(texup::UpscaleGlyph(FontGlyph(), 32, 24, s, big));  // glyph class (HUD/menu text)
    CHECK_EQ(big.size(), static_cast<std::size_t>(32 * s) * (24 * s));
    big.clear();
    REQUIRE(texup::UpscaleFewColour(TwoColourGlyph(), 16, 16, s, big));  // few-colour flat class (icons)
    CHECK_EQ(big.size(), static_cast<std::size_t>(16 * s) * (16 * s));
    // the fallback every other class (photo through Lanczos, flat/tiny) uses
    const auto lan = texup::Upscale(ramp, 32, 32, s, texup::Filter::Lanczos);
    const auto alpha = texup::Upscale(ramp, 32, 32, s, texup::Filter::Bilinear);
    CHECK_EQ(lan.size(), static_cast<std::size_t>(32 * s) * (32 * s));
    CHECK_EQ(texup::WithAlpha(lan, alpha).size(), lan.size());
  }
}

// ---- Sharp font (report 93). A synthetic atlas in GS units (alpha 127 opaque): in the first line of glyphs, three letters-like
// stems that touch, each 1 texel outline + 2 texels fill + 1 texel outline: A in columns 10..13, B in 14..17, C in 18..21.
namespace {
constexpr std::uint32_t kFs = 256;
constexpr std::uint32_t kFontDark = 0x7F000000u, kFontFill = 0x7FDEDEDEu;

void Stem(std::vector<std::uint32_t>& t, int x0, int y0, int y1) {
  for (int y = y0; y <= y1; ++y)
    for (int x = x0; x < x0 + 4; ++x) {
      const bool inside = x > x0 && x < x0 + 3 && y > y0 && y < y1;
      t[static_cast<std::size_t>(y) * kFs + static_cast<std::size_t>(x)] = inside ? kFontFill : kFontDark;
    }
}
std::vector<std::uint32_t> StemAtlas() {
  std::vector<std::uint32_t> t(kFs * kFs, 0);
  for (int x0 = 10; x0 <= 18; x0 += 4) Stem(t, x0, 4, 18);
  return t;
}
int CellOf(const std::vector<std::uint32_t>& cells, int x, int y) { return static_cast<int>((cells[static_cast<std::size_t>(y) * kFs + static_cast<std::size_t>(x)] >> 8) & 0xFF); }

// A scan along row 11 through stem B at m output pixels per texel, composited over a mid grey (90).
std::vector<float> ScanSharp(const std::vector<std::uint32_t>& cells, float opaque, float m) {
  std::vector<float> line;
  const int cell = CellOf(cells, 15, 11);
  for (float x = 12.0f * m; x < 20.0f * m; x += 1.0f) {
    const std::uint32_t s = texup::FontSharpSample(cells, kFs, kFs, (x + 0.5f) / m, 11.3f, cell, opaque, 0.6f / m);
    const float a = static_cast<float>(s >> 24) / opaque;
    line.push_back(90.0f * (1.0f - a) + static_cast<float>(s & 0xFF) * a);
  }
  return line;
}
// The widest of the line's high-contrast transitions, as contrast / steepest step (pixels).
float WorstEdge(const std::vector<float>& line) {
  float worst = 0.0f;
  std::size_t i = 0;
  while (i + 1 < line.size()) {
    const float dir = line[i + 1] > line[i] ? 1.0f : -1.0f;
    std::size_t j = i;
    float step = 0.0f;
    while (j + 1 < line.size() && (line[j + 1] - line[j]) * dir > 3.0f) {
      step = std::max(step, (line[j + 1] - line[j]) * dir);
      ++j;
    }
    const float contrast = std::fabs(line[j] - line[i]);
    if (j > i && contrast > 50.0f) worst = std::max(worst, contrast / step);
    i = j > i ? j : i + 1;
  }
  return worst;
}
}  // namespace

TEST(sharp_font_atlases_are_known_by_exact_hash_and_size) {
  CHECK_EQ(texup::SharpFontIndex(0xC45B333E1F415668ull, 256, 256), 0);
  CHECK_EQ(texup::SharpFontIndex(0xA483995FEB1A5199ull, 128, 256), 1);
  CHECK_EQ(texup::SharpFontIndex(0x1B3F064459C26901ull, 512, 512), 2);
  CHECK_EQ(texup::kSharpFonts[0].row, 24u);
  CHECK_EQ(texup::kSharpFonts[1].row, 20u);
  CHECK_EQ(texup::SharpFontIndex(0xC45B333E1F415669ull, 256, 256), -1);
  CHECK_EQ(texup::SharpFontIndex(0x2483995FEB1A5199ull, 128, 256), -1);
  CHECK_EQ(texup::SharpFontIndex(0, 256, 256), -1);
  CHECK_EQ(texup::SharpFontIndex(0xC45B333E1F415668ull, 128, 256), -1);
  CHECK_EQ(texup::SharpFontIndex(0xA483995FEB1A5199ull, 256, 256), -1);
}

// The race HUD atlas is 128 wide with 20 rows a line, and its closest glyphs have two columns between their fills: each side keeps one
// column of outline.
TEST(sharp_font_cells_follow_the_row_pitch_of_a_narrow_atlas) {
  constexpr std::uint32_t w = 128, h = 256;
  std::vector<std::uint32_t> atlas(w * h, 0);
  const auto glyph = [&](int x0, int y0) {  // 4 x 12: one texel of outline round a 2-texel fill
    for (int y = y0; y < y0 + 12; ++y)
      for (int x = x0; x < x0 + 4; ++x)
        atlas[static_cast<std::size_t>(y) * w + static_cast<std::size_t>(x)] = x > x0 && x < x0 + 3 && y > y0 && y < y0 + 11 ? kFontFill : kFontDark;
  };
  glyph(10, 4);
  glyph(14, 4);
  glyph(10, 24);  // the second line of glyphs starts at row 20
  std::uint32_t opaque = 0;
  const auto cells = texup::BuildFontCells(atlas, w, h, 20, opaque);
  CHECK_EQ(cells.size(), static_cast<std::size_t>(w) * h);
  const auto cell = [&](int x, int y) { return static_cast<int>((cells[static_cast<std::size_t>(y) * w + static_cast<std::size_t>(x)] >> 8) & 0xFF); };
  CHECK(cell(11, 19) != 0 && cell(11, 20) != 0 && cell(11, 19) != cell(11, 20));
  CHECK_EQ(cell(13, 8), cell(11, 8));  // the left glyph keeps its right outline
  CHECK_EQ(cell(14, 8), cell(15, 8));  // the right glyph keeps its left one
  CHECK(cell(13, 8) != cell(14, 8));
  CHECK_EQ(cell(11, 250), 0);  // rows 240..255: no line of glyphs
}

TEST(sharp_font_cells_split_touching_glyphs_between_their_outlines) {
  std::uint32_t opaque = 0;
  const auto cells = texup::BuildFontCells(StemAtlas(), kFs, kFs, 24, opaque);
  CHECK_EQ(opaque, 127u);
  CHECK_EQ(cells.size(), static_cast<std::size_t>(kFs) * kFs);
  const int a = CellOf(cells, 11, 11), b = CellOf(cells, 15, 11), c = CellOf(cells, 19, 11);
  CHECK(a != 0 && b != 0 && c != 0 && a != b && b != c && a != c);
  CHECK_EQ(CellOf(cells, 13, 11), a);  // A's right outline stays A's
  CHECK_EQ(CellOf(cells, 14, 11), b);  // B's left outline is B's
  CHECK_EQ(CellOf(cells, 17, 11), b);
  CHECK_EQ(CellOf(cells, 18, 11), c);
  CHECK_EQ(CellOf(cells, 15, 30), 0);  // a line with no glyphs has no cell
}

TEST(sharp_font_takes_nothing_from_a_neighbouring_glyph_and_keeps_its_own_outline) {
  auto atlas = StemAtlas();
  for (int y = 4; y <= 18; ++y)  // A alone, then its neighbour B
    for (int x = 18; x < 22; ++x) atlas[static_cast<std::size_t>(y) * kFs + static_cast<std::size_t>(x)] = 0;
  std::uint32_t opaque = 0;
  const auto cells = texup::BuildFontCells(atlas, kFs, kFs, 24, opaque);
  const int a = CellOf(cells, 11, 11);
  for (float u = 14.0f; u < 18.0f; u += 0.05f)  // the whole of B, sampled as part of A's quad
    CHECK_EQ(texup::FontSharpSample(cells, kFs, kFs, u, 11.5f, a, 127.0f, 0.05f) >> 24, 0u);
  CHECK(texup::FontSharpSample(cells, kFs, kFs, 13.3f, 11.5f, a, 127.0f, 0.05f) >> 24 == 127u);  // A's own right outline is there
  CHECK(texup::FontSharpSample(cells, kFs, kFs, 10.7f, 11.5f, a, 127.0f, 0.05f) >> 24 == 127u);  // and its left one
}

TEST(sharp_font_edges_are_under_two_pixels_at_1_7_2_3_and_3_4) {
  std::uint32_t opaque = 0;
  const auto cells = texup::BuildFontCells(StemAtlas(), kFs, kFs, 24, opaque);
  for (const float m : {1.7f, 2.3f, 3.4f}) {
    const float edge = WorstEdge(ScanSharp(cells, static_cast<float>(opaque), m));
    CHECK(edge > 0.0f);
    CHECK(edge < 2.0f);  // computed: 1.76 at 1.7x, 1.90 at 2.3x, 1.22 at 3.4x (C# mirror that gives the first build's 1.91 / 1.90 / 1.14)
  }
}

TEST(sharp_font_outline_is_no_thicker_than_the_originals) {
  std::uint32_t opaque = 0;
  const auto cells = texup::BuildFontCells(StemAtlas(), kFs, kFs, 24, opaque);
  const int cell = CellOf(cells, 15, 11);
  float outline = 0.0f, fill = 0.0f;  // texels along row 11 through stem B; the original 2 and 2; computed: 1.81 and 1.95
  for (int i = 0; i < 800; ++i) {
    const float u = 12.0f + static_cast<float>(i) * 0.01f;
    const std::uint32_t s = texup::FontSharpSample(cells, kFs, kFs, u, 11.5f, cell, 127.0f, 0.006f);
    const float a = static_cast<float>(s >> 24) / 127.0f;
    const float f = (static_cast<float>(s & 0xFF) - texup::kFontDarkLum) / (texup::kFontFillLum - texup::kFontDarkLum);
    if (a <= 0.0f) continue;
    fill += a * std::clamp(f, 0.0f, 1.0f) * 0.01f;
    outline += a * (1.0f - std::clamp(f, 0.0f, 1.0f)) * 0.01f;
  }
  CHECK(outline <= 2.0f);
  CHECK(outline >= 1.5f);
  CHECK(fill >= 1.9f);
  CHECK(fill <= 2.3f);
}

TEST(sharp_font_leaves_today_at_small_sizes_and_for_large_quads) {
  // internal pixels per texel of the race HUD's letters in 16:9: about 0.75 x 0.95 per step of the render scale
  CHECK_EQ(texup::FontSharpWeight(1.0f / 0.75f, 1.0f / 0.95f, 8.0f, 20.0f), 0.0f);  // 1x
  const float two = texup::FontSharpWeight(1.0f / 1.5f, 1.0f / 1.9f, 8.0f, 20.0f);  // 2x: t = 0.25, smoothstep 0.156
  CHECK(two > 0.15f && two < 0.17f);
  CHECK(texup::FontSharpWeight(1.0f / 2.25f, 1.0f / 2.85f, 8.0f, 20.0f) >= 0.99f);  // 3x
  CHECK(texup::FontSharpWeight(1.0f / 6.0f, 1.0f / 7.6f, 8.0f, 20.0f) >= 0.99f);    // 8x
  CHECK_EQ(texup::FontSharpWeight(0.25f, 0.25f, 256.0f, 22.0f), 0.0f);
  CHECK_EQ(texup::FontSharpWeight(0.25f, 0.25f, 2e9f, 2e9f), 0.0f);  // no sample limits on the quad
  const std::uint32_t today = 0x40123456u, sharp = 0x7FDEDEDEu;
  CHECK_EQ(texup::FontSharpBlend(today, sharp, 0.0f), today);
  CHECK_EQ(texup::FontSharpBlend(today, sharp, 1.0f), sharp);
  CHECK_EQ(texup::FontSharpBlend(0x00000000u, sharp, 0.5f) & 0x00FFFFFFu, 0x00DEDEDEu);  // no dark fringe from a transparent sample
}

// The five glyphs that failed in the game (report 100): the columns of their fill and the sample limits the game's quads had on atlas
// A483995F (logged in a race), around stems of the atlas's shape (one column of black outline, fill, one column of black outline;
// neighbours two columns of gap away). The quads reach about a texel and a half past the upper limit.
TEST(sharp_font_reads_the_glyphs_own_outline_past_the_quads_sample_limits) {
  struct Case {
    int first, last;  // fill columns
    float lo, hi;     // the quad's u limits
  };
  const Case cases[] = {{70, 76, 68.67f, 77.00f},   // "0"
                        {70, 76, 68.67f, 77.00f},   // "a"
                        {60, 66, 58.67f, 67.00f},   // "p"
                        {27, 34, 25.64f, 35.93f},   // "T"
                        {90, 93, 90.30f, 95.10f}};  // "r"
  constexpr std::uint32_t w = 128, h = 256;
  constexpr std::uint32_t kGrey = 0x7F6F6F6Fu;  // what the clamp gave: half fill, half outline
  for (const Case& c : cases) {
    std::vector<std::uint32_t> atlas(w * h, 0);
    const auto glyph = [&](int first, int last) {  // rows 143..155 of line 7, outline rows 143 and 155
      for (int y = 143; y <= 155; ++y)
        for (int x = first - 1; x <= last + 1; ++x)
          atlas[static_cast<std::size_t>(y) * w + static_cast<std::size_t>(x)] = x >= first && x <= last && y > 143 && y < 155 ? kFontFill : kFontDark;
    };
    glyph(c.first - 8, c.first - 4);
    glyph(c.first, c.last);
    glyph(c.last + 4, c.last + 8);
    std::uint32_t opaque = 0;
    const auto cells = texup::BuildFontCells(atlas, w, h, 20, opaque);
    const float lim[4] = {c.lo, 141.06f, c.hi, 159.94f};
    const auto at = [&](float u) { return texup::FontSharpPixel(cells, w, h, kGrey, u, 149.5f, lim, 1.0f / 6.0f, 1.0f / 7.6f, static_cast<float>(opaque)); };
    const float out = static_cast<float>(c.last) + 1.5f;  // the right outline column's centre
    CHECK_EQ(at(static_cast<float>(c.last) + 0.5f), 0x7FDEDEDEu);  // the fill's last column
    CHECK_EQ(at(out), 0x7F000000u);                                // black outline, not the repeated grey
    // Past it, Catmull-Rom coverage is t^3 - 1.5 t^2 - 0.5 t + 1: 0.848 at t = 0.2 (opaque), 0.376 at t = 0.6 (nothing), with
    // the cut 0.65 +- 0.1 of 6 internal pixels per texel.
    CHECK_EQ(at(out + 0.2f) >> 24, 127u);
    CHECK_EQ(at(out + 0.6f) >> 24, 0u);
    CHECK_EQ(at(static_cast<float>(c.first) - 0.5f), 0x7F000000u);  // the left outline
    for (float u = static_cast<float>(c.last) + 2.5f; u < static_cast<float>(c.last) + 5.0f; u += 0.1f) CHECK_EQ(at(u) >> 24, 0u);  // no neighbour
    // 1x (0.75 internal pixels per texel): today's sample, untouched
    CHECK_EQ(texup::FontSharpPixel(cells, w, h, kGrey, out, 149.5f, lim, 1.0f / 0.75f, 1.0f / 0.95f, static_cast<float>(opaque)), kGrey);
  }
}


// A large italic atlas (report 106): lines of unequal pitch split by empty rows, outlines two texels wide, and four columns between
// two glyphs' fills. The neighbour's outline stands left of the letter's own, above it: the dark line seen beside BUSTED's letters.
TEST(cell_exact_sampling_keeps_a_neighbours_outline_out_of_a_quad_that_starts_early) {
  constexpr std::uint32_t side = 128;
  std::vector<std::uint32_t> atlas(side * side, 0);
  const auto box = [&](int x0, int x1, int y0, int y1, std::uint32_t texel) {
    for (int y = y0; y <= y1; ++y)
      for (int x = x0; x <= x1; ++x) atlas[static_cast<std::size_t>(y) * side + static_cast<std::size_t>(x)] = texel;
  };
  box(20, 34, 11, 38, kFontFill);  // the left glyph
  box(35, 36, 9, 14, kFontDark);   // its outline at the top right
  box(38, 39, 9, 34, kFontDark);   // the letter's left outline
  box(40, 62, 11, 38, kFontFill);
  box(1, 1, 2, 41, kFontDark);    // the first line spans rows 2..41
  box(40, 62, 44, 83, kFontFill);  // the second, rows 44..83
  std::uint32_t opaque = 0;
  const auto cells = texup::BuildFontCells(atlas, side, side, 0, opaque);
  const auto cell = [&](int x, int y) { return static_cast<int>((cells[static_cast<std::size_t>(y) * side + static_cast<std::size_t>(x)] >> 8) & 0xFF); };
  const int own = cell(50, 20);
  CHECK(own != 0 && cell(30, 20) != 0 && own != cell(30, 20));
  CHECK_EQ(cell(36, 10), cell(30, 20));  // columns 35 and 36 are the neighbour's
  CHECK_EQ(cell(37, 10), own);
  CHECK_EQ(cell(50, 42), own);  // the lines meet halfway through the empty rows
  CHECK(cell(50, 43) != own && cell(50, 43) != 0);
  CHECK(!texup::FontCellOwns(cells, side, side, 37.2f, 10.5f, own));  // a quarter texel from the boundary
  CHECK(texup::FontCellOwns(cells, side, side, 37.3f, 10.5f, own));

  const float lim[4] = {35.2f, 9.0f, 60.0f, 40.0f};
  constexpr std::uint32_t kToday = 0x7F000000u;  // what the plain sampler reads there: the neighbour's black
  const auto at = [&](float u, bool cut, bool cellExact) {
    return texup::FontSharpPixel(cells, side, side, kToday, u, 10.5f, lim, 1.0f / 6.0f, 1.0f / 6.0f, static_cast<float>(opaque), 40.0f, cut, cellExact);
  };
  CHECK_EQ(at(35.5f, false, false), kToday);
  CHECK_EQ(at(35.5f, false, true), 0u);
  CHECK_EQ(at(36.5f, false, true), 0u);
  CHECK_EQ(at(38.5f, false, true), kToday);  // the letter's own outline
  CHECK_EQ(at(36.5f, true, true) >> 24, 0u);
  CHECK_EQ(at(38.5f, true, true), 0x7F000000u);
  CHECK_EQ(texup::FontSharpPixel(cells, side, side, kToday, 45.5f, 20.5f, lim, 1.0f / 6.0f, 1.0f / 6.0f, static_cast<float>(opaque), 40.0f, true, true), 0x7FDEDEDEu);  // inside the fill (row 10 is above it)
  // a quad wider than the atlas's limit is left alone
  const float wide[4] = {20.0f, 9.0f, 70.0f, 40.0f};
  CHECK_EQ(texup::FontSharpPixel(cells, side, side, kToday, 35.5f, 10.5f, wide, 0.2f, 0.2f, 127.0f, 40.0f, true, true), kToday);
  CHECK(texup::FontSharpPixel(cells, side, side, kToday, 45.5f, 10.5f, wide, 0.2f, 0.2f, 127.0f, 64.0f, true, true) != kToday);
}


// The menu fonts (report 119). Both have the outline drawn in and lines split by empty rows, so row is 0.
TEST(sharp_font_menu_atlases_are_cell_exact_everywhere) {
  const int menu = texup::SharpFontIndex(0x51EA93415B866E0Dull, 256, 256), tall = texup::SharpFontIndex(0x16BD31EBF8755231ull, 256, 512);
  CHECK(menu >= 0 && tall >= 0 && menu != tall);
  if (menu < 0 || tall < 0) return;
  for (const int i : {menu, tall}) {
    CHECK_EQ(texup::kSharpFonts[i].row, 0u);
    CHECK(texup::kSharpFonts[i].cellExact && !texup::kSharpFonts[i].keepMenus);
  }
  CHECK(texup::kSharpFonts[tall].maxQuad >= 44.0f);
  const int title = texup::SharpFontIndex(0x9D21E8CF7A0C144Eull, 512, 1024);  // the screen titles: quads up to 61 texel rows
  CHECK(title >= 0 && texup::kSharpFonts[title].row == 0u && texup::kSharpFonts[title].maxQuad >= 61.0f);
  if (title >= 0) CHECK(texup::kSharpFonts[title].cellExact && !texup::kSharpFonts[title].keepMenus && texup::kSharpFonts[title].trim);
  for (int i = 0; i < texup::kSharpFontCount; ++i) CHECK(i == title || !texup::kSharpFonts[i].trim);
  CHECK_EQ(texup::SharpFontIndex(0x51EA93415B866E0Dull, 256, 512), -1);
  CHECK_EQ(texup::SharpFontIndex(0x888272A778F402A9ull, 512, 512), -1);  // title font: not proven by a log, fill 255
}

namespace {
// `box` paints x0..x1, y0..y1 of a w x h atlas; `cellAt` reads the cell number.
struct FontAtlas {
  std::uint32_t w, h, opaque = 0;
  std::vector<std::uint32_t> texels, cells;
  FontAtlas(std::uint32_t w_, std::uint32_t h_) : w(w_), h(h_), texels(static_cast<std::size_t>(w_) * h_, 0) {}
  void box(int x0, int x1, int y0, int y1) {
    for (int y = y0; y <= y1; ++y)
      for (int x = x0; x <= x1; ++x) texels[static_cast<std::size_t>(y) * w + static_cast<std::size_t>(x)] = kFontFill;
  }
  void build() { cells = texup::BuildFontCells(texels, w, h, 0, opaque); }
  int cellAt(int x, int y) const { return static_cast<int>((cells[static_cast<std::size_t>(y) * w + static_cast<std::size_t>(x)] >> 8) & 0xFF); }
};
}  // namespace

// 16BD31EB: the two marks of the double quote are five columns each, one apart, in a 42-row line. They are one glyph: split, one
// mark would be blanked by cell-exact sampling.
TEST(sharp_font_double_quote_of_a_tall_line_is_one_cell) {
  FontAtlas a(64, 64);
  a.box(2, 16, 4, 38);   // a letter, the line's full height
  a.box(24, 28, 4, 20);  // the quote's marks
  a.box(30, 34, 4, 20);
  a.box(42, 56, 4, 38);
  a.build();
  CHECK_EQ(a.cellAt(26, 10), a.cellAt(32, 10));
  CHECK(a.cellAt(26, 10) != a.cellAt(10, 10) && a.cellAt(26, 10) != a.cellAt(50, 10));
}

// 51EA9341: two columns between fills, and accents above their letters within the line.
TEST(sharp_font_menu_text_cells_keep_accents_with_their_letter) {
  FontAtlas a(64, 64);
  a.box(2, 12, 3, 24);
  a.box(15, 25, 8, 24);
  a.box(17, 19, 3, 5);  // the two dots over the second letter, a gap of two rows under them
  a.box(22, 23, 3, 5);
  a.box(2, 12, 30, 48);  // the next line, after empty rows
  a.build();
  CHECK_EQ(a.cellAt(18, 4), a.cellAt(20, 15));
  CHECK_EQ(a.cellAt(22, 4), a.cellAt(20, 15));
  CHECK(a.cellAt(12, 15) != a.cellAt(15, 15));
  CHECK(a.cellAt(5, 40) != a.cellAt(5, 15));
}

// The smooth cut (report 119): a slanted edge in antialiased 1x texels follows its line with about half the dents, and the corner of a
// block stays where Catmull-Rom has it.
TEST(sharp_font_smooth_kernel_straightens_slanted_edges_and_keeps_corners) {
  FontAtlas slant(32, 32), block(32, 32);
  for (int y = 4; y < 28; ++y)
    for (int x = 4; x < 32; ++x) {
      const float c = std::clamp(10.0f + 0.3f * (static_cast<float>(y) + 0.5f) - static_cast<float>(x), 0.0f, 1.0f);
      const auto a = static_cast<std::uint32_t>(std::floor(c * 127.0f + 0.5f));
      if (a != 0) slant.texels[static_cast<std::size_t>(y) * 32 + static_cast<std::size_t>(x)] = (a << 24) | 0x00DEDEDEu;
    }
  block.box(8, 21, 8, 21);
  slant.build();
  block.build();
  // where coverage crosses a half, going left along u from `hi`
  const auto edge = [](const FontAtlas& a, float v, int cell, float lo, float hi, bool smooth) {
    for (int n = 0; n < 16; ++n) {
      const float mid = (lo + hi) / 2;
      const std::uint32_t s = texup::FontSharpSample(a.cells, a.w, a.h, mid, v, cell, static_cast<float>(a.opaque), 0.135f, smooth);
      ((s >> 24) * 2 >= a.opaque ? lo : hi) = mid;
    }
    return lo;
  };
  const auto dents = [&](bool smooth) {
    float sum = 0, sum2 = 0;
    int n = 0;
    for (float v = 10.0f; v < 22.0f; v += 0.25f, ++n) {
      const float off = edge(slant, v, slant.cellAt(8, 16), 8.0f, 24.0f, smooth) - (10.0f + 0.3f * v);
      sum += off;
      sum2 += off * off;
    }
    return std::sqrt(std::max(0.0f, sum2 / static_cast<float>(n) - (sum / static_cast<float>(n)) * (sum / static_cast<float>(n))));
  };
  CHECK(dents(true) < dents(false) * 0.7f);
  // the top right corner, along its diagonal
  const auto corner = [&](bool smooth) {
    float d = -0.5f;
    while (d < 3.0f && (texup::FontSharpSample(block.cells, block.w, block.h, 22.0f - d, 8.0f + d, block.cellAt(12, 12), static_cast<float>(block.opaque), 0.135f, smooth) >> 24) * 2 <
                           block.opaque)
      d += 0.02f;
    return d;
  };
  CHECK(std::abs(corner(true) - corner(false)) < 0.1f);
}

// Glyphs whose holes the smooth kernel would close or split keep Catmull-Rom: the mark sits in the cells' byte 2.
TEST(sharp_font_plain_cells_are_drawn_without_the_smooth_kernel) {
  FontAtlas a(32, 32);
  a.box(4, 13, 6, 25);
  a.box(18, 27, 6, 25);
  a.build();
  const int left = a.cellAt(8, 12), right = a.cellAt(22, 12);
  const std::uint8_t plain[12] = {static_cast<std::uint8_t>(right)};
  auto marked = a.cells;
  texup::MarkPlainCells(marked, plain);
  CHECK_EQ((marked[12 * 32 + 8] >> 16) & 0xFF, 0u);
  CHECK_EQ((marked[12 * 32 + 22] >> 16) & 0xFF, 0xFFu);
  CHECK_EQ(marked[12 * 32 + 22] & 0xFF00FFFFu, a.cells[12 * 32 + 22]);
  CHECK(left != right);
  // a corner sample: the marked glyph is drawn as without `smooth`, the other is not changed by the mark
  const auto at = [&](const std::vector<std::uint32_t>& cells, float u, float x0, bool smooth) {
    const float lim[4] = {x0, 6.0f, x0 + 9.0f, 25.0f};
    return texup::FontSharpPixel(cells, 32, 32, 0u, u, 6.4f, lim, 0.2f, 0.2f, static_cast<float>(a.opaque), 40.0f, true, true, smooth);
  };
  for (float d = 0.1f; d < 1.0f; d += 0.1f) {
    CHECK_EQ(at(marked, 18.0f + d, 18.0f, true), at(a.cells, 18.0f + d, 18.0f, false));
    CHECK_EQ(at(marked, 4.0f + d, 4.0f, true), at(a.cells, 4.0f + d, 4.0f, true));
  }
}


// The screen-title font (9D21E8CF): a thin slit that fades over two texels a row broke, after the cut, into separate dark dots at its
// end. TrimFontSpecks leaves the slit and takes the dots; a letter's real hole stays.
namespace {
// Dark parts of the filtered glyph (6 samples a texel, 4-connected) that do not reach its edge: their areas in samples.
std::vector<int> FreeDarkParts(const std::vector<std::uint32_t>& cells, std::uint32_t w, std::uint32_t h, int cell) {
  constexpr int kS = 6;
  const int sw = static_cast<int>(w) * kS, sh = static_cast<int>(h) * kS;
  std::vector<int> m(static_cast<std::size_t>(sw) * static_cast<std::size_t>(sh), 0), sizes;  // 0 clear, 1 dark, 2 fill
  for (int j = 0; j < sh; ++j)
    for (int i = 0; i < sw; ++i) {
      const std::uint32_t s = texup::FontSharpSample(cells, w, h, (static_cast<float>(i) + 0.5f) / kS, (static_cast<float>(j) + 0.5f) / kS, cell, 255.0f, 0.075f, true);
      m[static_cast<std::size_t>(j * sw + i)] = (s >> 24) < 128 ? 0 : ((s & 0xFF) < 111 ? 1 : 2);
    }
  for (int start = 0; start < sw * sh; ++start) {
    if (m[static_cast<std::size_t>(start)] != 1) continue;
    std::vector<int> stack{start};
    m[static_cast<std::size_t>(start)] = 3;
    int size = 0;
    bool edge = false;
    while (!stack.empty()) {
      const int p = stack.back();
      stack.pop_back();
      ++size;
      for (const int q : {p - 1, p + 1, p - sw, p + sw}) {
        if (q < 0 || q >= sw * sh || m[static_cast<std::size_t>(q)] == 0) edge = true;
        else if (m[static_cast<std::size_t>(q)] == 1) m[static_cast<std::size_t>(q)] = 3, stack.push_back(q);
      }
    }
    if (!edge) sizes.push_back(size);
  }
  return sizes;
}
}  // namespace

TEST(sharp_font_title_slit_ends_in_one_tip_without_loose_dots) {
  FontAtlas a(32, 32);
  const auto set = [&](int x, int y, std::uint32_t lum) { a.texels[static_cast<std::size_t>(y) * 32 + static_cast<std::size_t>(x)] = 0x7F000000u | (lum << 16) | (lum << 8) | lum; };
  for (int y = 3; y <= 28; ++y)  // one letter: a block of fill in a ring of outline
    for (int x = 3; x <= 28; ++x) set(x, y, x == 3 || x == 28 || y == 3 || y == 28 ? 0 : 222);
  // the slit, from the top outline down and to the left: a texel a row, its darkness then split between two, fading out
  const int rows[][3] = {{20, 0, 0}, {19, 49, 0}, {19, 0, 123}, {18, 49, 82}, {18, 0, 164}, {17, 123, 49}, {17, 82, 197}, {16, 123, 123}, {15, 197, 82}, {14, 164, 123}, {14, 82, 222}, {13, 123, 164}};
  int y = 4;
  for (const auto& r : rows) {
    set(r[0], y, static_cast<std::uint32_t>(r[1]));
    set(r[0] + 1, y, static_cast<std::uint32_t>(r[2]));
    ++y;
  }
  for (int hy = 20; hy <= 23; ++hy)  // a real hole: a 4 x 4 counter drawn in outline
    for (int hx = 20; hx <= 23; ++hx) set(hx, hy, 0);
  a.build();
  const int cell = a.cellAt(10, 10);
  const auto holes = [](const std::vector<int>& s) { return std::count_if(s.begin(), s.end(), [](int n) { return n > 2 * 36; }); };
  const auto dots = [](const std::vector<int>& s) { return std::count_if(s.begin(), s.end(), [](int n) { return n <= 2 * 36; }); };
  const auto before = FreeDarkParts(a.cells, a.w, a.h, cell);
  CHECK(dots(before) > 0);  // the fault is there
  CHECK_EQ(holes(before), 1);
  auto trimmed = a.cells;
  texup::TrimFontSpecks(trimmed, a.w, a.h);
  const auto after = FreeDarkParts(trimmed, a.w, a.h, cell);
  CHECK_EQ(dots(after), 0);
  CHECK_EQ(holes(after), 1);
  CHECK_EQ(trimmed[5 * 32 + 19], a.cells[5 * 32 + 19]);  // the slit itself stays
  CHECK_EQ(trimmed[6 * 32 + 19], a.cells[6 * 32 + 19]);
  CHECK_EQ(trimmed[4 * 32 + 20], a.cells[4 * 32 + 20]);
  for (std::size_t i = 0; i < trimmed.size(); ++i) CHECK_EQ(trimmed[i] & 0xFFFFFF00u, a.cells[i] & 0xFFFFFF00u);  // only greys move
  for (int hy = 20; hy <= 23; ++hy)
    for (int hx = 20; hx <= 23; ++hx) CHECK_EQ(trimmed[static_cast<std::size_t>(hy * 32 + hx)], a.cells[static_cast<std::size_t>(hy * 32 + hx)]);
}
// TrimFontSpecks samples only what can hold a dark dot, and after a pass only what reads a changed texel (report 132: the button icons
// wait behind it on the helper thread). The plain way, every sample in every pass, must give the same texels.
namespace {
constexpr float kFillLum = 222.0f;
void ReferenceTrim(std::vector<std::uint32_t>& cells, std::uint32_t w, std::uint32_t h) {
  const std::size_t n = static_cast<std::size_t>(w) * h;
  if (n == 0 || cells.size() < n) return;
  constexpr int kS = 6;                             // samples per texel and axis
  constexpr std::size_t kSpeck = 2 * kS * kS;       // 2 texels of area (the dots are under 1, a letter's smallest hole over 5)
  enum : std::uint8_t { kClear, kDark, kOpen };     // kOpen: by the glyph's edge, where its outline is
  const int sw = static_cast<int>(w) * kS, sh = static_cast<int>(h) * kS;
  const auto texel = [&](int x, int y) { return cells[static_cast<std::size_t>(y) * w + static_cast<std::size_t>(x)]; };
  std::vector<std::uint8_t> mask(static_cast<std::size_t>(sw) * static_cast<std::size_t>(sh));
  std::vector<int> stack, part;
  std::vector<std::uint8_t> flat(n, 1);  // texels with nothing but fill within two texels: no sample of theirs is dark or by an edge
  for (int y = 0; y < static_cast<int>(h); ++y)
    for (int x = 0; x < static_cast<int>(w); ++x) {
      const std::uint32_t c = texel(x, y);
      for (int b = y - 2; b <= y + 2 && flat[static_cast<std::size_t>(y) * w + x]; ++b)
        for (int a = x - 2; a <= x + 2; ++a) {
          const std::uint32_t t = a >= 0 && b >= 0 && a < static_cast<int>(w) && b < static_cast<int>(h) ? texel(a, b) : 0;
          if ((t >> 24) < 128 || static_cast<float>(t & 0xFF) < kFillLum || ((t ^ c) & 0xFF00) != 0) flat[static_cast<std::size_t>(y) * w + x] = 0;
        }
    }
  for (int pass = 0; pass < 8; ++pass) {  // (lifting one texel can leave a smaller dot behind)
    for (int j = 0; j < sh; ++j)
      for (int i = 0; i < sw; ++i) {
        const float u = (static_cast<float>(i) + 0.5f) / kS, v = (static_cast<float>(j) + 0.5f) / kS;
        const std::uint32_t here = texel(i / kS, j / kS);
        const int cell = static_cast<int>((here >> 8) & 0xFF);
        const int bx = static_cast<int>(std::floor(u - 0.5f)) - 1, by = static_cast<int>(std::floor(v - 0.5f)) - 1;
        std::uint8_t m = kClear;
        if (flat[static_cast<std::size_t>(j / kS) * w + i / kS]) {
          mask[static_cast<std::size_t>(j) * sw + i] = m;
          continue;
        }
        bool edge = false, shade = false;
        for (int y = by; y < by + 4; ++y)
          for (int x = bx; x < bx + 4; ++x) {
            const bool in = x >= 0 && y >= 0 && x < static_cast<int>(w) && y < static_cast<int>(h);
            const std::uint32_t t = in ? texel(x, y) : 0;
            edge = edge || (t >> 24) < 128 || static_cast<int>((t >> 8) & 0xFF) != cell;
            shade = shade || static_cast<float>(t & 0xFF) < kFillLum;
          }
        if (cell != 0 && edge) {
          m = kOpen;
        } else if (cell != 0 && shade) {
          const bool smooth = ((here >> 16) & 0xFF) == 0;
          const std::uint32_t s = texup::FontSharpSample(cells, w, h, u, v, cell, 255.0f, 0.02f, smooth);
          if ((s >> 24) >= 128 && static_cast<float>(s & 0xFF) < kFillLum * 0.5f) m = kDark;
        }
        mask[static_cast<std::size_t>(j) * sw + i] = m;
      }
    constexpr int kNeck = 1;  // the dark eroded by one sample first: a bead behind a neck thinner than that is a dot too
    {
      const auto full = mask;
      for (int p = 0; p < sw * sh; ++p) {
        if (full[p] != kDark) continue;
        const int x = p % sw, y = p / sw;
        for (int dy = -kNeck; dy <= kNeck; ++dy)
          for (int dx = -kNeck; dx <= kNeck; ++dx)
            if (std::abs(dx) + std::abs(dy) <= kNeck && x + dx >= 0 && y + dy >= 0 && x + dx < sw && y + dy < sh && full[(y + dy) * sw + x + dx] == kClear) mask[p] = kClear;
      }
    }
    bool lifted = false;
    for (int start = 0; start < sw * sh; ++start) {
      if (mask[start] != kDark) continue;
      stack.assign(1, start);
      part.clear();
      mask[start] = kClear;
      bool open = false;
      while (!stack.empty()) {
        const int p = stack.back();
        stack.pop_back();
        part.push_back(p);
        const int x = p % sw, y = p / sw;
        for (const int q : {x > 0 ? p - 1 : -1, x + 1 < sw ? p + 1 : -1, y > 0 ? p - sw : -1, y + 1 < sh ? p + sw : -1}) {
          if (q < 0 || mask[q] == kOpen) {
            open = true;
          } else if (mask[q] == kDark) {
            mask[q] = kClear;
            stack.push_back(q);
          }
        }
      }
      if (open || part.size() > kSpeck) continue;
      for (const int p : part) {  // lift the darkest of the four texels round each sample of the dot
        const float u = (static_cast<float>(p % sw) + 0.5f) / kS - 0.5f, v = (static_cast<float>(p / sw) + 0.5f) / kS - 0.5f;
        const int x0 = static_cast<int>(std::floor(u)), y0 = static_cast<int>(std::floor(v));
        int bx = std::clamp(x0 + (u - x0 >= 0.5f ? 1 : 0), 0, static_cast<int>(w) - 1), by = std::clamp(y0 + (v - y0 >= 0.5f ? 1 : 0), 0, static_cast<int>(h) - 1);
        if (static_cast<float>(texel(bx, by) & 0xFF) >= kFillLum) {
          for (int y = std::max(y0, 0); y <= std::min(y0 + 1, static_cast<int>(h) - 1); ++y)
            for (int x = std::max(x0, 0); x <= std::min(x0 + 1, static_cast<int>(w) - 1); ++x)
              if ((texel(x, y) & 0xFF) < (texel(bx, by) & 0xFF)) bx = x, by = y;
        }
        std::uint32_t& t = cells[static_cast<std::size_t>(by) * w + static_cast<std::size_t>(bx)];
        if (static_cast<float>(t & 0xFF) < kFillLum) {
          t = (t & ~0xFFu) | static_cast<std::uint32_t>(kFillLum);
          lifted = true;
        }
      }
    }
    if (!lifted) break;
  }
}

std::uint32_t Next(std::uint32_t& s) { return s = s * 1664525u + 1013904223u; }
}  // namespace

TEST(sharp_font_trim_gives_the_same_texels_as_sampling_everything) {
  std::uint32_t seed = 132;
  int changed = 0;
  for (int round = 0; round < 24; ++round) {
    constexpr std::uint32_t kW = 48, kH = 36;
    std::vector<std::uint32_t> cells(kW * kH, 0);
    for (std::uint32_t y = 0; y < kH; ++y)
      for (std::uint32_t x = 0; x < kW; ++x) {
        const std::uint32_t id = x < 22 ? 1u : x < 46 ? 2u : 0u;  // two glyph cells to the texture's top, left and bottom edge, then none
        std::uint32_t lum = 222, alpha = 255;
        const std::uint32_t r = (Next(seed) >> 16) % 100;
        if (r < static_cast<std::uint32_t>(4 + round)) lum = (Next(seed) >> 16) % 223;  // dark texels, alone and in clusters
        if (round % 3 == 1 && r == 99) alpha = (Next(seed) >> 16) % 256;                // some rounds: holes in the coverage
        if (round % 4 == 2 && x > 6 && x < 9) lum = 0;                                  // and a bar through a cell
        cells[y * kW + x] = (alpha << 24) | (round % 2 && id == 2 ? 0xFF0000u : 0u) | (id << 8) | lum;
      }
    auto quick = cells, plain = cells;
    texup::TrimFontSpecks(quick, kW, kH);
    ReferenceTrim(plain, kW, kH);
    CHECK(quick == plain);
    changed += plain != cells;
  }
  CHECK(changed >= 20);  // (the rounds do hold dots)
}
MINITEST_MAIN()
