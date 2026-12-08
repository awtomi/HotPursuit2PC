// gs_colormath.h: COLCLAMP, DIMX/dither, GS blend equation, alpha bleed, premultiplied bilinear (pure maths, no GS sources).
#include "gs_colormath.h"

#include <cstdint>
#include <cstdlib>
#include <utility>
#include <cstdio>
#include <vector>

using namespace gscolor;

static int g_fail = 0;
#define CHECK(cond)                                                    \
  do {                                                                 \
    if (!(cond)) {                                                     \
      std::printf("%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
      ++g_fail;                                                        \
    }                                                                  \
  } while (0)

int main() {
  // COLCLAMP
  CHECK(ColClamp(300, true) == 255 && ColClamp(-5, true) == 0 && ColClamp(300, false) == 44 && ColClamp(-1, false) == 255);

  // Blend: (Cs - Cd) * As + Cd
  for (int cs : {0, 17, 200, 255})
    for (int cd : {0, 33, 128, 255}) {
      CHECK(GsBlendChannel(0, 1, 0, 1, 0, cs, cd, 0, 0) == cd);       // As = 0 -> Cd
      CHECK(GsBlendChannel(0, 1, 0, 1, 0, cs, cd, 0x80, 0) == cs);    // As = 0x80 -> Cs
    }
  CHECK(GsBlendChannel(0, 1, 2, 1, 0x40, 200, 100, 0, 0) == 150);     // FIX operand
  CHECK(GsBlendChannel(1, 0, 0, 2, 0, 200, 10, 128, 0) == 0);         // (Cd - Cs) negative -> clamps to 0
  CHECK(GsBlendChannel(0, 2, 0, 0, 0, 200, 0, 128, 0) == 255);        // Cs*As + Cs = 400 -> saturates
  CHECK(ColClamp(400, false) == 144);                                 // the same value wraps with COLCLAMP = 0
  CHECK(GsBlendChannel(0, 2, 1, 2, 0, 200, 0, 0, 64) == 100);        // Ad as the coefficient
  const Rgb8 r = BlendRGB(0, 1, 0, 1, 0, {255, 100, 0}, {0, 200, 50}, 0x40, 0);
  CHECK(r.r == GsBlendChannel(0, 1, 0, 1, 0, 255, 0, 0x40, 0) && r.g == GsBlendChannel(0, 1, 0, 1, 0, 100, 200, 0x40, 0) &&
        r.b == GsBlendChannel(0, 1, 0, 1, 0, 0, 50, 0x40, 0));
  CHECK(r.r == 127 && r.g == 150 && r.b == 25);

  // DIMX: signed 3-bit entries, bit 3 ignored, x/y wrap with & 3
  CHECK(DimxEntry(0x7, 0, 0) == -1 && DimxEntry(0x4, 0, 0) == -4 && DimxEntry(0x3, 0, 0) == 3 && DimxEntry(0xC, 0, 0) == -4);
  CHECK(DimxEntry(0x10, 1, 0) == 1 && DimxEntry(0x10, 5, 4) == 1 && DimxEntry(0x10, 0, 0) == 0);
  CHECK(DimxEntry(0x3ull << 24, 2, 1) == 3);                           // nibble 6
  CHECK(DimxEntry(0x7ull << 60, 3, 3) == -1);                          // nibble 15

  // Dither16 (add before the cut, clamp before the cut)
  CHECK(Dither16(126, 0, true) == 15 && Dither16(126, 3, true) == 16 && Dither16(128, -4, true) == 15 && Dither16(128, -1, true) == 15);
  CHECK(Dither16(250, 3, true) == 31 && Dither16(254, 3, true) == 31 && Dither16(254, 3, false) == 0 && Dither16(2, -4, true) == 0);

  // AlphaBleed
  {
    std::vector<std::uint8_t> a = {255, 255, 255, 255, 0, 0, 0, 0, 0, 0, 0, 0};
    const std::vector<std::uint8_t> before = a;
    AlphaBleed(a.data(), 3, 1, 1);
    CHECK(a[4] == 255 && a[5] == 255 && a[6] == 255 && a[7] == 0);
    CHECK(a[8] == 0 && a[9] == 0 && a[10] == 0 && a[11] == 0);
    for (int i = 0; i < 4; ++i) CHECK(a[static_cast<std::size_t>(i)] == before[static_cast<std::size_t>(i)]);
    for (int i = 0; i < 3; ++i) CHECK(a[static_cast<std::size_t>(i * 4 + 3)] == before[static_cast<std::size_t>(i * 4 + 3)]);
    std::vector<std::uint8_t> b = before;
    AlphaBleed(b.data(), 3, 1, 2);
    CHECK(b[8] == 255 && b[10] == 255 && b[11] == 0);
  }
  {
    std::vector<std::uint8_t> a(3 * 3 * 4, 0);
    a[4 * 4] = 200; a[4 * 4 + 3] = 255;
    AlphaBleed(a.data(), 3, 3, 1);
    for (int i = 0; i < 9; ++i) {
      CHECK(a[static_cast<std::size_t>(i * 4)] == 200 && a[static_cast<std::size_t>(i * 4 + 1)] == 0 && a[static_cast<std::size_t>(i * 4 + 2)] == 0);
      CHECK(a[static_cast<std::size_t>(i * 4 + 3)] == (i == 4 ? 255 : 0));
    }
    AlphaBleed(nullptr, 3, 3, 1);  // guards: no crash
    AlphaBleed(a.data(), 0, 3, 1);
  }

  // AlphaBleed on non-square, non-multiple-of-4 images: rows keep their own columns (no stride / w-h mix-up), size untouched
  for (const auto& wh : {std::pair<int, int>{64, 16}, {16, 64}, {7, 5}, {5, 7}}) {
    const int w = wh.first, h = wh.second;
    std::vector<std::uint8_t> a(static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4, 0);
    const int ox = w / 2, oy = h / 2;  // one opaque texel, colour (10 + x, 20 + y, 30)
    const std::size_t o = (static_cast<std::size_t>(oy) * static_cast<std::size_t>(w) + static_cast<std::size_t>(ox)) * 4;
    a[o] = static_cast<std::uint8_t>(10 + ox); a[o + 1] = static_cast<std::uint8_t>(20 + oy); a[o + 2] = 30; a[o + 3] = 255;
    AlphaBleed(a.data(), w, h, 1);
    CHECK(a.size() == static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4);
    for (int y = 0; y < h; ++y)
      for (int x = 0; x < w; ++x) {
        const std::size_t i = (static_cast<std::size_t>(y) * static_cast<std::size_t>(w) + static_cast<std::size_t>(x)) * 4;
        const bool inRing = std::abs(x - ox) <= 1 && std::abs(y - oy) <= 1;  // the 8-neighbourhood plus the texel itself
        CHECK(a[i + 3] == (x == ox && y == oy ? 255 : 0));
        if (inRing) CHECK(a[i] == 10 + ox && a[i + 1] == 20 + oy && a[i + 2] == 30);
        else CHECK(a[i] == 0 && a[i + 1] == 0 && a[i + 2] == 0);
      }
  }

  // Halo regression: transparent black next to opaque white
  {
    const std::uint8_t tl[4] = {0, 0, 0, 0}, tr[4] = {255, 255, 255, 255}, bl[4] = {0, 0, 0, 0}, br[4] = {255, 255, 255, 255};
    std::uint8_t s[4], p[4];
    BilinearStraight(tl, tr, bl, br, 128, 0, s);
    BilinearPremul(tl, tr, bl, br, 128, 0, p);
    CHECK(s[0] >= 126 && s[0] <= 130 && s[1] >= 126 && s[1] <= 130 && s[2] >= 126 && s[2] <= 130);  // gray halo
    CHECK(s[3] >= 126 && s[3] <= 130 && p[3] >= 126 && p[3] <= 130);
    CHECK(p[0] >= 253 && p[1] >= 253 && p[2] >= 253);  // white stays white
    BilinearPremul(tl, tl, bl, bl, 77, 200, p);        // all transparent: rgb 0
    CHECK(p[0] == 0 && p[1] == 0 && p[2] == 0 && p[3] == 0);
    const std::uint8_t c0[4] = {10, 20, 30, 255}, c1[4] = {200, 100, 50, 255};
    BilinearPremul(c0, c1, c1, c1, 0, 0, p);
    CHECK(p[0] == 10 && p[1] == 20 && p[2] == 30 && p[3] == 255);
    BilinearStraight(c0, c1, c1, c1, 0, 0, s);
    CHECK(s[0] == 10 && s[1] == 20 && s[2] == 30 && s[3] == 255);
  }

  if (g_fail) return 1;
  std::printf("test_gs_colormath: all passed\n");
  return 0;
}
