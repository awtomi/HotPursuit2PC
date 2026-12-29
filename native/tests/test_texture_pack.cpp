// Texture packs (ADR 0018): the texel hash (frozen: pack files are named by it), names, scales, alpha, mips, upscaling and
// the PNG round trip. No game data: synthetic images only.
#include "minitest.h"
#include "hd_option.h"
#include "texture_pack.h"
#include "upscale.h"
#include "wrap_stats.h"

#include <windows.h>

#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <memory>
#include <set>

namespace {
std::vector<std::uint32_t> Pattern(std::uint32_t w, std::uint32_t h) {
  std::vector<std::uint32_t> v(static_cast<std::size_t>(w) * h);
  for (std::uint32_t i = 0; i < v.size(); ++i) v[i] = i * 2654435761u ^ (i << 7);
  return v;
}
}  // namespace

TEST(upload_budget_logic) {
  CHECK(texpack::UploadBudgetAllows(0, 100, 0));         // unlimited
  CHECK(texpack::UploadBudgetAllows(1u << 30, 100, 0));
  CHECK(texpack::UploadBudgetAllows(0, 5000, 1000));     // the first image of a refresh always passes
  CHECK(texpack::UploadBudgetAllows(600, 400, 1000));    // exactly at the budget
  CHECK(!texpack::UploadBudgetAllows(600, 401, 1000));   // over: Pending
  CHECK(!texpack::UploadBudgetAllows(1000, 1, 1000));
}

TEST(hash_is_frozen) {
  // These values name every pack file made so far: a change here breaks the players' packs.
  const auto a = Pattern(64, 32);
  CHECK_EQ(texpack::Hash(a.data(), 64, 32), 0xDC6FB9039362B038ull);
  const std::uint32_t one = 0x80FFFFFFu;
  CHECK_EQ(texpack::Hash(&one, 1, 1), 0x4E4BEE88F2EC5F2Eull);
}

TEST(hash_depends_on_size_and_every_texel) {
  auto a = Pattern(64, 32);
  const std::uint64_t h = texpack::Hash(a.data(), 64, 32);
  CHECK(texpack::Hash(a.data(), 32, 64) != h);  // same texels, other shape
  for (std::size_t i : {std::size_t{0}, std::size_t{7}, std::size_t{1000}, a.size() - 1}) {
    a[i] ^= 1u << 24;
    CHECK(texpack::Hash(a.data(), 64, 32) != h);
    a[i] ^= 1u << 24;
  }
  CHECK_EQ(texpack::Hash(a.data(), 64, 32), h);
}

TEST(names) {
  std::uint64_t hash = 0;
  CHECK(texpack::ParseName(L"0123456789ABCDEF-64x32.png", hash));
  CHECK_EQ(hash, 0x0123456789ABCDEFull);
  CHECK(texpack::ParseName(L"0123456789abcdef_my_edit.png", hash));
  CHECK_EQ(hash, 0x0123456789ABCDEFull);
  CHECK(!texpack::ParseName(L"0123456789ABCDE.png", hash));     // too short
  CHECK(!texpack::ParseName(L"0123456789ABCDEF0.png", hash));   // a longer number
  CHECK(!texpack::ParseName(L"x123456789ABCDEF-64x32.png", hash));
  CHECK(texpack::DumpName(0xABCull, 64, 32) == L"0000000000000ABC-64x32.png");
}

TEST(replacement_scale) {
  CHECK_EQ(texpack::ReplacementScale(256, 128, 64, 32), 4u);
  CHECK_EQ(texpack::ReplacementScale(64, 32, 64, 32), 1u);
  CHECK_EQ(texpack::ReplacementScale(8192, 8192, 1024, 1024), 8u);  // the largest texture at 8x
  CHECK_EQ(texpack::ReplacementScale(6144, 6144, 1024, 1024), 0u);  // 6x: not a power of two
  CHECK_EQ(texpack::ReplacementScale(192, 96, 64, 32), 0u);   // 3x
  CHECK_EQ(texpack::ReplacementScale(256, 64, 64, 32), 0u);   // not the same both ways
  CHECK_EQ(texpack::ReplacementScale(130, 64, 64, 32), 0u);
  CHECK_EQ(texpack::ReplacementScale(2048, 1024, 64, 32), 0u);  // 32x
}

TEST(alpha_round_trip) {
  for (std::uint32_t a = 0; a <= 128; ++a) CHECK_EQ(texpack::AlphaFromFile(texpack::AlphaToFile(a)), a);
  CHECK_EQ(texpack::AlphaToFile(128), std::uint8_t{255});
  CHECK_EQ(texpack::AlphaToFile(200), std::uint8_t{255});  // (above opaque: saturates)
  CHECK_EQ(texpack::AlphaToFile(4), std::uint8_t{8});       // a smoke sheet's faint haze stays faint
}

TEST(mips_down_to_the_texture_size) {
  texpack::Image img;
  img.w = 8;
  img.h = 4;
  img.scale = 4;
  img.texels.assign(32, 0x80402010u);
  img.texels[0] = 0x80402014u;  // (one texel off: rounding of the average)
  texpack::BuildMips(img);
  CHECK_EQ(img.levels, 3u);
  CHECK_EQ(img.texels.size(), std::size_t{32 + 8 + 2});
  CHECK_EQ(img.texels[32], 0x80402011u);  // (0x14 + 3 * 0x10 + 2) / 4
  CHECK_EQ(img.texels[41], 0x80402010u);
}

TEST(mips_weight_colour_by_alpha) {
  // 4 x 2 at 2x. Left block: two opaque red texels, two hidden green ones. Right block: all four hidden.
  texpack::Image img;
  img.w = 4;
  img.h = 2;
  img.scale = 2;
  img.texels = {0x800000FFu, 0x0000FF00u, 0x00000010u, 0x00000020u,
                0x0000FF00u, 0x800000FFu, 0x00000030u, 0x00000041u};
  texpack::BuildMips(img);
  REQUIRE(img.texels.size() == 10u);
  CHECK_EQ(img.texels[8], 0x400000FFu);  // colour of the visible texels only; alpha is the plain mean of the four
  CHECK_EQ(img.texels[9], 0x00000028u);  // nothing visible: the plain mean (a texture drawn without alpha shows it)
}

TEST(prepare_keeps_restored_colour_and_bleeds_only_without_a_restore) {
  // the forest's dirt shoulder: the lower half is hidden dirt colour, the 2x copy lost it
  std::uint32_t orig[16];
  for (int i = 0; i < 16; ++i) orig[i] = i < 8 ? 0x802A2A2Au : 0x00405060u;
  texpack::Image img;
  img.w = img.h = 8;
  img.scale = 2;
  img.texels.assign(64, 0x802A2A2Au);
  for (int i = 32; i < 64; ++i) img.texels[i] = 0;
  texpack::Image restored = img;
  REQUIRE(texpack::RestoreHiddenColour(restored, orig));
  texpack::Image made = img;
  const texpack::Prepared p = texpack::PrepareReplacement(made, orig);
  CHECK(p.restored && !p.bled && !p.rejected);
  CHECK_EQ(made.levels, 2u);
  REQUIRE(made.texels.size() == 80u);
  for (int i = 0; i < 64; ++i) CHECK_EQ(made.texels[i], restored.texels[i]);  // nothing written over the restored colour
  // a cut-out whose hidden colour is the texture's own (black): no restore, so the bleed runs
  for (int i = 8; i < 16; ++i) orig[i] = 0;
  texpack::Image cut = img;
  const texpack::Prepared q = texpack::PrepareReplacement(cut, orig);
  CHECK(!q.restored && q.bled && !q.rejected);
  CHECK_EQ(cut.texels[32], 0x002A2A2Au);  // the neighbour's colour, alpha still 0
  texpack::Image kept = img;  // the cache builder's way: no bleed, the hidden colour stays
  CHECK(!texpack::PrepareReplacement(kept, orig, true, false).bled);
  CHECK_EQ(kept.texels[32], 0u);
  // another picture's alpha: refused, nothing built
  texpack::Image wrong = img;
  for (auto& t : wrong.texels) t &= 0x00FFFFFFu;
  const std::vector<std::uint32_t> before = wrong.texels;
  CHECK(texpack::PrepareReplacement(wrong, orig).rejected);
  CHECK(wrong.texels == before);
}

TEST(restored_texture_mips_are_plain_means) {
  // As above, with one fine texel of alpha 1 (a mask edge) in a hidden 2x2 block: it must not decide the block's colour.
  std::uint32_t orig[16];
  for (int i = 0; i < 16; ++i) orig[i] = i < 8 ? 0x802A2A2Au : 0x00405060u;
  texpack::Image img;
  img.w = img.h = 8;
  img.scale = 2;
  img.texels.assign(64, 0x802A2A2Au);
  for (int i = 32; i < 64; ++i) img.texels[i] = 0;
  img.texels[32] = 0x01C8C8C8u;
  REQUIRE(texpack::PrepareReplacement(img, orig).restored);
  REQUIRE(img.texels.size() == 80u);
  std::uint32_t mean = 0;  // (alpha (1 + 0 + 0 + 0 + 2) / 4 = 0)
  for (int c = 0; c < 24; c += 8) {
    std::uint32_t s = 0;
    for (const int i : {32, 33, 40, 41}) s += (img.texels[static_cast<std::size_t>(i)] >> c) & 0xFFu;
    mean |= ((s + 2) / 4) << c;
  }
  CHECK_EQ(img.texels[32], 0x01C8C8C8u);
  CHECK(mean != 0x00C8C8C8u);
  CHECK_EQ(img.texels[72], mean);  // level 1, column 0, row 2
}

TEST(mip_skip_drops_the_top_levels) {
  texpack::Image img;
  img.w = 8;
  img.h = 4;
  img.scale = 4;
  img.texels.assign(32, 0x80402010u);
  texpack::BuildMips(img);  // 8x4, 4x2, 2x1
  img.texels[32] = 0x11111111u;  // first texel of level 1
  texpack::DropTopLevels(img, 1);
  CHECK_EQ(img.levels, 2u);
  CHECK_EQ(img.w, 4u);
  CHECK_EQ(img.h, 2u);
  CHECK_EQ(img.scale, 2u);
  CHECK_EQ(img.texels.size(), std::size_t{8 + 2});
  CHECK_EQ(img.texels[0], 0x11111111u);
  texpack::DropTopLevels(img, 5);  // never below the texture's own size
  CHECK_EQ(img.levels, 1u);
  CHECK_EQ(img.scale, 1u);
  CHECK_EQ(img.w, 2u);
  CHECK_EQ(img.texels.size(), std::size_t{2});
  texpack::DropTopLevels(img, 1);  // nothing left to drop
  CHECK_EQ(img.levels, 1u);
}

TEST(upscale_keeps_flat_images_and_alpha) {
  const std::vector<std::uint32_t> flat(16, 0x40A0B0C0u);
  for (auto f : {texup::Filter::Nearest, texup::Filter::Lanczos}) {
    const auto big = texup::Upscale(flat, 4, 4, 4, f);
    REQUIRE(big.size() == 256);
    for (std::uint32_t v : big) CHECK_EQ(v, 0x40A0B0C0u);
  }
  // a cut-out: an opaque white texel among transparent black ones gets no dark fringe
  std::vector<std::uint32_t> cut(16, 0x00000000u);
  cut[5] = 0xFFFFFFFFu;
  const auto big = texup::Upscale(cut, 4, 4, 4, texup::Filter::Lanczos);
  for (std::uint32_t v : big)
    if ((v >> 24) >= 8) CHECK_EQ(v & 0xFFFFFFu, 0xFFFFFFu);
}

TEST(bilinear_alpha_keeps_smoke_haze_under_the_cut) {
  // a smoke sheet's haze (file alpha 8 = GS 4/128) ending in a hard square: no enlarged texel may rise above it
  std::vector<std::uint32_t> haze(16 * 16, 0x00808080u);
  for (std::uint32_t y = 2; y < 14; ++y)
    for (std::uint32_t x = 2; x < 14; ++x) haze[y * 16 + x] = 0x08808080u;
  const auto big = texup::Upscale(haze, 16, 16, 4, texup::Filter::Bilinear);
  for (std::uint32_t v : big) CHECK((v >> 24) <= 8u);
  CHECK_EQ(big[(32u * 64u) + 32u] >> 24, 8u);
}

TEST(opaque_fill_grows_visible_colours_into_holes) {
  // 4 x 1: red, transparent, transparent, blue -> the holes take their nearest visible neighbour's colour
  const std::vector<std::uint32_t> img = {0xFFFF0000u, 0x00000000u, 0x00000000u, 0xFF0000FFu};
  const auto filled = texup::OpaqueFilled(img, 4, 1);
  CHECK_EQ(filled[0], 0xFFFF0000u);
  CHECK_EQ(filled[1], 0xFFFF0000u);
  CHECK_EQ(filled[2], 0xFF0000FFu);
  CHECK_EQ(filled[3], 0xFF0000FFu);
  const auto back = texup::WithAlpha(filled, img);
  CHECK_EQ(back[1] >> 24, 0u);
  CHECK_EQ(back[0], img[0]);
}

TEST(opaque_fill_keeps_a_hidden_picture) {
  // the forest's dirt shoulder: dirt colour everywhere, alpha (a gravel mask) 0 on the lower half - the game draws the dirt
  std::vector<std::uint32_t> img(16 * 16);
  for (std::uint32_t i = 0; i < img.size(); ++i) img[i] = ((i * 2654435761u) & 0x3F3F3Fu) | (i < 128 ? 0xFF000000u : 0u);
  CHECK(texup::HiddenColourIsPicture(img, 16, 16));
  const auto filled = texup::OpaqueFilled(img, 16, 16);
  for (std::uint32_t i = 128; i < img.size(); ++i) CHECK_EQ(filled[i], img[i] | 0xFF000000u);
  // flat black under a cut-out: filled as before
  std::vector<std::uint32_t> cut(16 * 16, 0x00000000u);
  for (std::uint32_t i = 0; i < 128; ++i) cut[i] = 0xFF8090A0u;
  CHECK(!texup::HiddenColourIsPicture(cut, 16, 16));
  const auto cutFilled = texup::OpaqueFilled(cut, 16, 16);  // (a named vector: CHECK_EQ binds a reference, and [200] of a temporary dangles)
  CHECK_EQ(cutFilled[200], 0xFF8090A0u);
}

TEST(replacement_gets_the_colour_under_transparent_texels_back) {
  // 4 x 4 original: opaque top half, transparent bottom half holding a dirt colour; a 2x replacement whose bottom was filled
  // with the top's dark colour (what the model path made)
  std::uint32_t orig[16];
  for (int i = 0; i < 16; ++i) orig[i] = i < 8 ? 0x7F2A2A2Au : 0x00405060u;
  texpack::Image img;
  img.w = img.h = 8;
  img.scale = 2;
  img.texels.assign(64, 0x7F2A2A2Au);
  for (int i = 32; i < 64; ++i) img.texels[i] = 0x002A2A2Au;
  const auto c = texpack::CheckReplacement(img, orig);
  CHECK(c.alphaDiff < 0.01);
  CHECK(std::fabs(c.hiddenShare - 0.5) < 1e-9);
  CHECK(std::fabs(c.hiddenColourDiff - (0x60 - 0x2A)) < 1e-9);
  CHECK(texpack::RestoreHiddenColour(img, orig));
  CHECK_EQ(img.texels[63], 0x00405060u);  // the hidden colour back, alpha kept at 0
  CHECK_EQ(img.texels[0], 0x7F2A2A2Au);   // visible texels untouched
  CHECK(!texpack::RestoreHiddenColour(img, orig));  // (now it matches: nothing more to do)
  // a faithful replacement is left alone; one whose alpha is another picture's fails the check
  texpack::Image other = img;
  for (auto& t : other.texels) t |= 0x7F000000u;
  CHECK(texpack::CheckReplacement(other, orig).alphaDiff > texpack::kAlphaDiffLimit);
}

TEST(seamless_wrap_makes_a_tiling_copy_tile_again) {
  const auto grey = [](double v) { return 0x7F000000u | (static_cast<std::uint32_t>(v) * 0x010101u); };
  std::vector<std::uint32_t> orig(16 * 8);  // 16 x 8, tiles in x (one sine period), flat in y
  for (int y = 0; y < 8; ++y)
    for (int x = 0; x < 16; ++x) orig[y * 16 + x] = grey(128 + 100 * std::sin(6.283185307 * x / 16));
  texpack::Image img;  // 64 x 32 "HD" copy, the last column off by 60 (the clamped upscaler edge)
  img.w = 64;
  img.h = 32;
  img.scale = 4;
  img.texels.resize(64 * 32);
  for (int y = 0; y < 32; ++y)
    for (int x = 0; x < 64; ++x) img.texels[y * 64 + x] = grey(128 + 100 * std::sin(6.283185307 * x / 64) + (x == 63 ? 60 : 0) * 0.0 + (x == 63 ? -60 : 0));
  const std::vector<std::uint32_t> before = img.texels;
  const auto step = [&](int x0, int x1) { return std::abs(static_cast<int>(img.texels[x0] & 0xFF) - static_cast<int>(img.texels[x1] & 0xFF)); };
  CHECK(step(0, 63) > 2 * step(0, 1) + 4);
  CHECK(texpack::WrapBroken(img, orig.data()));
  CHECK(texpack::SeamlessWrap(img, orig.data()));
  CHECK(step(0, 63) <= 2 * step(0, 1) + 4);
  CHECK(!texpack::WrapBroken(img, orig.data()));
  for (int y = 0; y < 32; ++y)
    for (int x = 8; x < 64 - 8; ++x) CHECK_EQ(img.texels[y * 64 + x], before[y * 64 + x]);  // interior untouched
  CHECK(!texpack::SeamlessWrap(img, orig.data()));  // (done: nothing more)
  // a texture that does not tile (a ramp): left alone
  std::vector<std::uint32_t> ramp(16 * 8);
  for (int y = 0; y < 8; ++y)
    for (int x = 0; x < 16; ++x) ramp[y * 16 + x] = grey(x * 16);
  texpack::Image ri;
  ri.w = 64;
  ri.h = 32;
  ri.scale = 4;
  ri.texels.resize(64 * 32);
  for (int y = 0; y < 32; ++y)
    for (int x = 0; x < 64; ++x) ri.texels[y * 64 + x] = grey(x * 4);
  const auto same = ri.texels;
  CHECK(!texpack::SeamlessWrap(ri, ramp.data()));
  CHECK(ri.texels == same);
}

TEST(seamless_wrap_leaves_a_noisy_picture_alone) {
  // A loading-screen-like picture: sky on top, road below, texel noise larger than the sky/road difference, so that its top
  // and bottom rows differ about as much as neighbouring rows (the per-texel test alone took it for a texture tiling in y).
  constexpr int W = 64, H = 16;
  std::uint32_t seed = 12345;
  const auto noise = [&] { seed = seed * 1664525u + 1013904223u; return static_cast<int>((seed >> 16) % 121) - 60; };
  std::vector<std::uint32_t> orig(W * H);
  for (int y = 0; y < H; ++y)
    for (int x = 0; x < W; ++x) {
      const int base[3] = {y < H / 2 ? 150 : 110, y < H / 2 ? 110 : 120, y < H / 2 ? 100 : 130};  // (B, G, R)
      std::uint32_t v = 0x7F000000u;
      for (int c = 0; c < 3; ++c) v |= static_cast<std::uint32_t>(std::clamp(base[c] + x + noise(), 0, 255)) << (c * 8);  // (+ x: brighter to the right)
      orig[y * W + x] = v;
    }
  double wrap = 0, inner = 0;  // (the per-texel wrap test alone: passes)
  const auto d = [](std::uint32_t a, std::uint32_t b) {
    double s = 0;
    for (int c = 0; c < 3; ++c) s += std::abs(static_cast<int>((a >> (c * 8)) & 0xFF) - static_cast<int>((b >> (c * 8)) & 0xFF));
    return s;
  };
  for (int x = 0; x < W; ++x) {
    wrap += d(orig[x], orig[(H - 1) * W + x]);
    inner += (d(orig[x], orig[W + x]) + d(orig[(H - 2) * W + x], orig[(H - 1) * W + x])) * 0.5;
  }
  CHECK(wrap / W <= 1.5 * inner / W + 4.0);
  texpack::Image img;  // a 4x nearest copy: every edge texel's step lands within one fine texel
  img.w = W * 4;
  img.h = H * 4;
  img.scale = 4;
  img.texels.resize(static_cast<std::size_t>(img.w) * img.h);
  for (std::uint32_t y = 0; y < img.h; ++y)
    for (std::uint32_t x = 0; x < img.w; ++x) img.texels[y * img.w + x] = orig[(y / 4) * W + x / 4];
  const auto same = img.texels;
  CHECK(!texpack::WrapBroken(img, orig.data()));
  CHECK(!texpack::SeamlessWrap(img, orig.data()));
  CHECK(img.texels == same);
}

namespace {
// 32 x 32 art whose two side columns have like colours (18 apart, the texels inside further) but where `alpha(x, y)` decides whether
// it goes on across the edge; and its 4x nearest copy.
template <typename Alpha>
std::vector<std::uint32_t> EdgeArt(Alpha alpha) {
  std::vector<std::uint32_t> o(32 * 32);
  for (std::uint32_t y = 0; y < 32; ++y)
    for (std::uint32_t x = 0; x < 32; ++x) {
      const std::uint32_t v = x == 0 ? 0u : x == 31 ? 6u : x < 16 ? 20u : 120u;
      o[y * 32 + x] = (alpha(x, y) << 24) | v * 0x010101u;
    }
  return o;
}
texpack::Image Nearest4(const std::vector<std::uint32_t>& o) {
  texpack::Image img;
  img.w = img.h = 128;
  img.scale = 4;
  img.texels.resize(128 * 128);
  for (std::uint32_t y = 0; y < 128; ++y)
    for (std::uint32_t x = 0; x < 128; ++x) img.texels[y * 128 + x] = o[(y / 4) * 32 + x / 4];
  return img;
}
}  // namespace

TEST(seamless_wrap_leaves_cut_out_art_touching_one_edge_alone) {
  // the speedometer's face: opaque up to its right edge in some rows, empty at the left; the line it drew at the left was this blend
  const auto cut = EdgeArt([](std::uint32_t x, std::uint32_t y) { return x >= 8 && y >= 8 && y < 24 ? 0x7Fu : 0u; });
  texpack::Image img = Nearest4(cut);
  const auto same = img.texels;
  CHECK(!texpack::WrapBroken(img, cut.data()));
  CHECK(!texpack::SeamlessWrap(img, cut.data()));
  CHECK(img.texels == same);
  CHECK(texpack::WrapRuleChanged(cut.data(), 32, 32, 1));  // (both earlier rules blended it)
  CHECK(texpack::WrapRuleChanged(cut.data(), 32, 32, 2));
  CHECK(!texpack::WrapRuleChanged(cut.data(), 32, 32, 3));
}

TEST(seamless_wrap_still_fixes_tiling_art_with_holes) {
  // the controls: the same colours, opaque, or cut out by holes and rows that go on across the edge (a fence): tiling as before
  const auto solid = EdgeArt([](std::uint32_t, std::uint32_t) { return 0x7Fu; });
  const auto fence = EdgeArt([](std::uint32_t x, std::uint32_t y) { return (y >= 8 && y < 16) || (x >= 10 && x < 20) ? 0u : 0x7Fu; });
  const auto ice = EdgeArt([](std::uint32_t x, std::uint32_t) { return x < 16 ? 40u : 20u; });  // (translucent, no holes)
  CHECK(!texpack::WrapRuleChanged(ice.data(), 32, 32, 2));
  for (const auto* o : {&solid, &fence}) {
    texpack::Image img = Nearest4(*o);
    const auto before = img.texels;
    CHECK(texpack::WrapBroken(img, o->data()));
    CHECK(texpack::SeamlessWrap(img, o->data()));
    CHECK(img.texels != before);
    for (std::size_t y = 0; y < 128; ++y) {
      CHECK_EQ(img.texels[y * 128] & 0xFFu, img.texels[y * 128 + 127] & 0xFFu);  // (the two edges meet)
      for (std::size_t x = 0; x < 128; ++x) {
        CHECK_EQ(img.texels[y * 128 + x] >> 24, before[y * 128 + x] >> 24);
        if (x >= 8 && x < 120) CHECK_EQ(img.texels[y * 128 + x], before[y * 128 + x]);  // (interior untouched)
      }
    }
    CHECK(!texpack::WrapRuleChanged(o->data(), 32, 32, 1));
    CHECK(!texpack::WrapRuleChanged(o->data(), 32, 32, 2));
  }
}

TEST(seamless_wrap_leaves_cut_lines_of_noisy_cut_out_art_alone) {
  // a plant: a few leaves end at one side, a few at the other; the mean alpha step still passes, those lines must not blend
  const auto plant = EdgeArt([](std::uint32_t x, std::uint32_t y) {
    return (x == 0 && y >= 4 && y < 8) || (x == 31 && y >= 20 && y < 24) ? 0u : 0x7Fu;
  });
  CHECK(texup::AlphaWraps(plant.data(), 32, 32, true));
  texpack::Image img = Nearest4(plant);
  const auto before = img.texels;
  CHECK(texpack::SeamlessWrap(img, plant.data()));  // (the other lines still tile)
  for (std::size_t y = 0; y < 128; ++y) {
    const bool cut = (y >= 16 && y < 32) || (y >= 80 && y < 96);
    if (!cut) CHECK_EQ(img.texels[y * 128] & 0xFFu, img.texels[y * 128 + 127] & 0xFFu);
    for (std::size_t x = 0; cut && x < 128; ++x) CHECK_EQ(img.texels[y * 128 + x], before[y * 128 + x]);
  }
  CHECK(texpack::WrapRuleChanged(plant.data(), 32, 32, 1));  // (both earlier rules blended those lines)
  CHECK(texpack::WrapRuleChanged(plant.data(), 32, 32, 2));
  CHECK(!texpack::WrapRuleChanged(plant.data(), 32, 32, 3));
  CHECK(texup::CutAcrossWrap(0u, 64u << 24));
  CHECK(texup::CutAcrossWrap(128u << 24, 0u));
  CHECK(!texup::CutAcrossWrap(0u, 63u << 24));
  CHECK(!texup::CutAcrossWrap(128u << 24, 128u << 24));
}

TEST(half_averages) {
  const std::vector<std::uint32_t> img = {0x00000000u, 0x04040404u, 0x08080808u, 0x0C0C0C0Cu};
  const auto h = texup::Half(img, 2, 2);
  REQUIRE(h.size() == 1);
  CHECK_EQ(h[0], 0x06060606u);
}

TEST(classify_flat_and_photo) {
  std::vector<std::uint32_t> flat(64 * 64, 0xFF203040u);
  for (std::uint32_t i = 0; i < 64; ++i) flat[i * 64 + i] = 0xFFFFFFFFu;  // a line drawing
  CHECK(texup::Classify(flat, 64, 64) == texup::Kind::Flat);
  std::vector<std::uint32_t> noisy(64 * 64);
  for (std::uint32_t i = 0; i < noisy.size(); ++i) noisy[i] = 0xFF000000u | ((i * 2654435761u) & 0xFFFFFFu);
  CHECK(texup::Classify(noisy, 64, 64) == texup::Kind::Photo);
  for (auto& v : noisy) v = (v & 0xFFFFFFu) | 0x30000000u;  // the same, faint (a smoke sheet): classic filter
  CHECK(texup::Classify(noisy, 64, 64) == texup::Kind::Flat);
}

TEST(png_round_trip) {
  wchar_t tmp[MAX_PATH];
  GetTempPathW(MAX_PATH, tmp);
  const std::wstring path = std::wstring(tmp) + L"hp2_texpack_test_" + std::to_wstring(GetCurrentProcessId()) + L".png"  /* per process: parallel ctest runs must not share the file */;
  std::vector<std::uint32_t> img = Pattern(16, 8);
  REQUIRE(texpack::WritePng(path, 16, 8, img));
  std::uint32_t w = 0, h = 0;
  std::vector<std::uint32_t> back;
  REQUIRE(texpack::ReadPng(path, w, h, back));
  CHECK_EQ(w, 16u);
  CHECK_EQ(h, 8u);
  // (fully transparent texels may come back with another colour from some codecs: compare only alpha there)
  for (std::size_t i = 0; i < img.size(); ++i)
    if (img[i] >> 24) CHECK_EQ(back[i], img[i]);
    else CHECK_EQ(back[i] >> 24, 0u);
  std::filesystem::remove(path);  // (this test's own temporary file)
}

TEST(edge_filter_keeps_flat_art_flat) {
  std::vector<std::uint32_t> img(8 * 8, 0xFF102030u);
  for (std::uint32_t i = 0; i < 8; ++i) img[i * 8 + i] = 0xFFF0E0D0u;  // a diagonal line: stairs to round
  const auto big = texup::Upscale(img, 8, 8, 4, texup::Filter::Edge);
  REQUIRE(big.size() == 32 * 32);
  std::set<std::uint32_t> colours(big.begin(), big.end());
  CHECK_EQ(colours.size(), std::size_t{2});  // only the colours it had
  CHECK_EQ(big[0], 0xFFF0E0D0u);
  const std::vector<std::uint32_t> solid(8 * 8, 0xFF445566u);
  for (std::uint32_t v : texup::Upscale(solid, 8, 8, 2, texup::Filter::Edge)) CHECK_EQ(v, 0xFF445566u);
}

TEST(sharpen_leaves_flat_areas_and_alpha_alone) {
  std::vector<std::uint32_t> img(8 * 8, 0x80808080u);
  img[27] = 0x80FFFFFFu;
  auto s = img;
  texup::Sharpen(s, 8, 8, 0.5f);
  CHECK_EQ(s[0], 0x80808080u);
  CHECK((s[27] & 0xFF) > 0xF0);  // the bright texel stays bright
  CHECK_EQ(s[27] >> 24, 0x80u);
}

TEST(pad_to_full_repeats_the_last_row_and_column) {
  texpack::Image rgba;  // 8x4 picture at 2x (16x8), two levels, padded to 16x8 texels (32x16)
  rgba.w = 16;
  rgba.h = 8;
  rgba.scale = 2;
  rgba.levels = 2;
  for (std::uint32_t i = 0; i < 16 * 8 + 8 * 4; ++i) rgba.texels.push_back(i);
  texpack::PadToFull(rgba, 16, 8);
  CHECK_EQ(rgba.w, 32u);
  CHECK_EQ(rgba.h, 16u);
  REQUIRE(rgba.texels.size() == static_cast<std::size_t>(32 * 16 + 16 * 8));
  CHECK_EQ(rgba.texels[5 * 32 + 3], 5u * 16 + 3);    // inside: unchanged
  CHECK_EQ(rgba.texels[5 * 32 + 31], 5u * 16 + 15);  // right of the picture: the last column
  CHECK_EQ(rgba.texels[15 * 32 + 20], 7u * 16 + 15);  // below and right: the corner texel
  const std::size_t l1 = 32 * 16;                      // level 1: 16x8, the picture's 8x4 repeated at its edge
  CHECK_EQ(rgba.texels[l1 + 2 * 16 + 9], 16u * 8 + 2 * 8 + 7);
  texpack::Image bc;  // BC7: blocks of 4 words; picture 8x8 at 2x = 16x16 (4x4 blocks) + 8x8 (2x2 blocks), padded to 16x8 texels
  bc.w = 16;
  bc.h = 16;
  bc.scale = 2;
  bc.levels = 2;
  bc.format = 1;
  for (std::uint32_t b = 0; b < 16 + 4; ++b)
    for (std::uint32_t k = 0; k < 4; ++k) bc.texels.push_back(b * 10 + k);
  texpack::PadToFull(bc, 16, 8);  // 32x16 + 16x8 -> hmm: the picture is 8 high, the pad 8: no growth in height
  CHECK_EQ(bc.w, 32u);
  CHECK_EQ(bc.h, 16u);
  REQUIRE(bc.texels.size() == static_cast<std::size_t>((8 * 4 + 4 * 2) * 4));
  CHECK_EQ(bc.texels[(1 * 8 + 2) * 4 + 1], (1u * 4 + 2) * 10 + 1);  // inside
  CHECK_EQ(bc.texels[(1 * 8 + 7) * 4 + 3], (1u * 4 + 3) * 10 + 3);  // right of the picture: the last block of its row
  CHECK_EQ(bc.texels[(8 * 4) * 4 + (1 * 4 + 3) * 4], (16u + 1 * 2 + 1) * 10);  // level 1, block (3, 1): the picture's block (1, 1)
}

TEST(pad_to_full_uses_the_edge_blocks_when_it_has_them) {
  texpack::Image bc;  // 8x8 picture at 1x: 2x2 blocks, padded to 16x16 texels = 4x4 blocks
  bc.w = bc.h = 8;
  bc.format = 1;
  for (std::uint32_t b = 0; b < 4; ++b)
    for (std::uint32_t k = 0; k < 4; ++k) bc.texels.push_back(b * 10 + k);
  // the edge blocks: the right column (2), the bottom row (2), the corner
  for (std::uint32_t b = 0; b < 5; ++b)
    for (std::uint32_t k = 0; k < 4; ++k) bc.edge.push_back(1000 + b * 10 + k);
  texpack::PadToFull(bc, 16, 16);
  REQUIRE(bc.texels.size() == 64u);
  const auto at = [&](std::uint32_t bx, std::uint32_t by) { return bc.texels[(by * 4 + bx) * 4]; };
  CHECK_EQ(at(1, 1), 30u);    // inside
  CHECK_EQ(at(2, 0), 1000u);  // right of the picture
  CHECK_EQ(at(3, 1), 1010u);
  CHECK_EQ(at(0, 2), 1020u);  // below it
  CHECK_EQ(at(1, 3), 1030u);
  CHECK_EQ(at(2, 2), 1040u);  // both
  CHECK_EQ(at(3, 3), 1040u);
  CHECK(bc.edge.empty());
}

// The runtime (one process-wide state: set the environment first, ask once): crop keys, folder choice, the real-time upscaler.
TEST(hd_methods_at_run_time) {
  wchar_t tmp[MAX_PATH];
  GetTempPathW(MAX_PATH, tmp);
  const std::filesystem::path root = std::filesystem::path(tmp) / (L"hp2_hdmethods_test_" + std::to_wstring(GetCurrentProcessId()));
  std::error_code ec;
  std::filesystem::remove_all(root, ec);  // (this test's own folder from an earlier run)
  std::filesystem::create_directories(root / L"replace" / L"disc", ec);
  _putenv_s("HP2_TEX_DIR", root.string().c_str());
  _putenv_s("HP2_TEX_SYNC", "1");
  _putenv_s("HP2_HD_METHOD", "hybrid");
  _putenv_s("HP2_HD_SCALE", "8");  // (the real-time upscaler never goes above 4x)
  _putenv_s("HP2_TEX_CACHE", "0");
  _putenv_s("HP2_TEX_MIPSKIP_AUTO", "0");
  // a GS texture 128x64 whose top-left 104x40 is the picture the disc's extraction names by the crop key
  auto gs = Pattern(128, 64);
  std::vector<std::uint32_t> pic(104 * 40);
  for (std::uint32_t y = 0; y < 40; ++y) std::memcpy(&pic[y * 104], &gs[y * 128], 104 * 4);
  for (auto& v : pic) v = (v & 0x00FFFFFFu) | 0x80000000u;
  for (std::uint32_t y = 0; y < 40; ++y) std::memcpy(&gs[y * 128], &pic[y * 104], 104 * 4);
  const std::uint64_t key = texpack::Hash(pic.data(), 104, 40);
  std::vector<std::uint32_t> big(208 * 80);
  for (std::uint32_t y = 0; y < 80; ++y)
    for (std::uint32_t x = 0; x < 208; ++x) {
      const std::uint32_t v = pic[(y / 2) * 104 + x / 2];  // RGBA GS alpha -> BGRA file alpha
      big[y * 208 + x] = ((v >> 16) & 0xFF) | (v & 0xFF00) | ((v & 0xFF) << 16) | 0xFF000000u;
    }
  REQUIRE(texpack::WritePng((root / L"replace" / L"disc" / texpack::DumpName(key, 104, 40)).wstring(), 208, 80, big));
  // the dust sheet keeps the game's own texels although the pack has a file for it (ADR 0046)
  REQUIRE(texpack::WritePng((root / L"replace" / L"disc" / texpack::DumpName(texpack::kDustSheetHash, 104, 40)).wstring(), 208, 80, big));

  REQUIRE(texpack::Active());
  CHECK(texpack::CurrentMethod() == texpack::Method::Hybrid);
  {
    std::unique_ptr<texpack::Image> dust;
    CHECK(!texpack::Has(texpack::kDustSheetHash));
    CHECK(texpack::Find(texpack::kDustSheetHash, 104, 40, nullptr, dust) == texpack::Found::None);
    CHECK(!dust);
    CHECK(texpack::AutoRequest(texpack::kDustSheetHash, 104, 40, nullptr, 0));  // nothing to do, at first sight
    CHECK(texpack::KeepOriginal(texpack::kSmallDustSheetHash) && !texpack::KeepOriginal(key));
    CHECK(texpack::Has(key));  // the other replacements are found as before
  }
  CHECK(!texpack::Has(texpack::Hash(gs.data(), 128, 64)));  // (the whole GS texture has no file)
  texpack::CropKey c;
  REQUIRE(texpack::FindCropKey(gs.data(), 128, 64, c));
  CHECK_EQ(c.hash, key);
  CHECK_EQ(c.w, 104u);
  CHECK_EQ(c.h, 40u);
  CHECK(std::memcmp(c.texels.get(), pic.data(), pic.size() * 4) == 0);
  auto other = gs;
  other[3] ^= 0x00010101u;  // another picture in the same GS texture size: not found
  texpack::CropKey none;
  CHECK(!texpack::FindCropKey(other.data(), 128, 64, none));
  CHECK(!texpack::FindCropKey(gs.data(), 64, 64, none));  // a shape no file was made for
  // the replacement, padded to the GS texture's size
  std::unique_ptr<texpack::Image> img;
  REQUIRE(texpack::Find(c.hash, 104, 40, c.texels, img, 128, 64) == texpack::Found::Ready);
  CHECK_EQ(img->scale, 2u);
  CHECK_EQ(img->w, 256u);
  CHECK_EQ(img->h, 128u);
  CHECK_EQ(img->levels, 2u);
  CHECK_EQ(img->texels[5 * 256 + 255], img->texels[5 * 256 + 207]);        // right of the picture: its last column
  CHECK_EQ(img->texels[127 * 256 + 10], img->texels[79 * 256 + 10]);       // below it: its last row
  // the real-time upscaler: a texture nobody has a file for, asked for while it stays in use
  CHECK(texpack::AutoWanted());
  std::vector<std::uint32_t> photo(32 * 32);
  for (std::uint32_t i = 0; i < photo.size(); ++i) photo[i] = 0x80000000u | ((i * 2654435761u) & 0x7F7F7Fu);
  const auto keep = [](const std::vector<std::uint32_t>& v) {
    auto p = std::make_shared<std::uint32_t[]>(v.size());
    std::memcpy(p.get(), v.data(), v.size() * 4);
    return std::shared_ptr<const std::uint32_t[]>(p);
  };
  std::uint64_t hashes[3];
  for (int i = 0; i < 3; ++i) {
    photo[0] = 0x80000000u | (static_cast<std::uint32_t>(i + 1) * 0x010101u);
    hashes[i] = texpack::Hash(photo.data(), 32, 32);
    const auto orig = keep(photo);
    CHECK(!texpack::AutoRequest(hashes[i], 32, 32, orig, 0));            // first sight: not yet
    CHECK(!texpack::AutoRequest(hashes[i], 32, 32, orig, 3));            // in use for 3 refreshes: still not (videos, one-frame images)
    CHECK(texpack::AutoRequest(hashes[i], 32, 32, orig, texpack::kDumpAfter));  // long enough: made (synchronously in tests)
    CHECK(texpack::Has(hashes[i]));
  }
  std::unique_ptr<texpack::Image> a[4];
  CHECK(texpack::Find(hashes[0], 32, 32, nullptr, a[0]) == texpack::Found::Ready);
  CHECK(texpack::Find(hashes[1], 32, 32, nullptr, a[1]) == texpack::Found::Ready);
  CHECK(texpack::Find(hashes[2], 32, 32, nullptr, a[2]) == texpack::Found::Pending);  // two real-time images per refresh
  texpack::FrameEnd();
  REQUIRE(texpack::Find(hashes[2], 32, 32, nullptr, a[2]) == texpack::Found::Ready);
  CHECK_EQ(a[0]->format, 1u);   // BC7
  CHECK_EQ(a[0]->scale, 4u);    // min(hd_scale, 4)
  CHECK_EQ(a[0]->w, 128u);
  // kept for the next run in replace\auto, named like a dump: its size is the texture's
  CHECK(std::filesystem::exists(root / L"replace" / L"auto" / texpack::DumpName(hashes[0], 32, 32)));
  // not for the GS texture of a crop shape (its key is unstable)
  auto shapeTex = Pattern(128, 64);
  shapeTex[100] ^= 0x04040404u;
  const std::uint64_t sh = texpack::Hash(shapeTex.data(), 128, 64);
  CHECK(texpack::AutoRequest(sh, 128, 64, keep(shapeTex), 0) == false);
  CHECK(texpack::AutoRequest(sh, 128, 64, keep(shapeTex), texpack::kDumpAfter));
  CHECK(!std::filesystem::exists(root / L"replace" / L"auto" / texpack::DumpName(sh, 128, 64)));
  std::filesystem::remove_all(root, ec);  // (this test's own folder)
}

TEST(glyph_list_text_is_parsed_leniently) {
  const std::string text = "0123456789ABCDEF\n# a comment\n  fedcba9876543210  \r\nnot a hash at all\n0123456789ABCDEG\n0123456789ABCDE\n\n00000000000000FF";
  const std::vector<std::uint64_t> got = texpack::ParseGlyphList(text);
  REQUIRE(got.size() == 3u);
  CHECK_EQ(got[0], 0x0123456789ABCDEFull);
  CHECK_EQ(got[1], 0xFEDCBA9876543210ull);
  CHECK_EQ(got[2], 0xFFull);
  CHECK(texpack::ParseGlyphList("").empty());
  CHECK(!texpack::IsGlyphHash(0x0123456789ABCDEFull));  // (nothing was loaded: the list of the running pack is empty here)
}

TEST(hd_option_maps_the_ini_keys_and_1x_is_off) {
  CHECK(!hdopt::Enabled(0));  // Original (1x / Off)
  CHECK(hdopt::Enabled(1) && hdopt::Enabled(2) && hdopt::Enabled(3));
  CHECK_EQ(hdopt::AutoScale(4), 4);  // the start reads hd_scale like the F1 option: 3 rounds up to 4x, 8 caps at 4, 1/2 are 2x
  CHECK_EQ(hdopt::AutoScale(3), 4);
  CHECK_EQ(hdopt::AutoScale(8), 4);
  CHECK_EQ(hdopt::AutoScale(2), 2);
  CHECK_EQ(hdopt::AutoScale(1), 2);
  CHECK_EQ(hdopt::FromIni(false, 4), 0);  // replace=0: off whatever the scale says
  CHECK_EQ(hdopt::FromIni(false, 8), 0);
  CHECK_EQ(hdopt::FromIni(true, 2), 1);
  CHECK_EQ(hdopt::FromIni(true, 4), 2);
  CHECK_EQ(hdopt::FromIni(true, 8), 3);
  CHECK_EQ(hdopt::FromIni(true, 1), 1);   // below the steps: 2x
  CHECK_EQ(hdopt::FromIni(true, 3), 2);   // between: the next step
  CHECK_EQ(hdopt::FromIni(true, 16), 3);  // above: 8x
  CHECK_EQ(hdopt::FromIni(true, -5), 1);
  CHECK_EQ(hdopt::ScaleOf(1, 4), 2);
  CHECK_EQ(hdopt::ScaleOf(2, 2), 4);
  CHECK_EQ(hdopt::ScaleOf(3, 4), 8);
  CHECK_EQ(hdopt::ScaleOf(0, 4), 4);  // off keeps the pack's scale
  CHECK_EQ(hdopt::Clamp(-1), 0);
  CHECK_EQ(hdopt::Clamp(9), 3);
  CHECK_EQ(hdopt::ScaleOf(99, 4), 8);  // (clamped to the last option)
}

TEST(hd_replacement_active_only_for_2x_4x_8x) {
  CHECK(!hdopt::HdReplacementActive(1));  // 1x / Original: no replacement, no glyph shader
  CHECK(!hdopt::HdReplacementActive(0));
  CHECK(hdopt::HdReplacementActive(2) && hdopt::HdReplacementActive(4) && hdopt::HdReplacementActive(8));
  CHECK_EQ(hdopt::FactorOf(0), 1);
  CHECK_EQ(hdopt::FactorOf(1), 2);
  CHECK_EQ(hdopt::FactorOf(2), 4);
  CHECK_EQ(hdopt::FactorOf(3), 8);
  for (int o = 0; o < hdopt::kCount; ++o) CHECK_EQ(hdopt::Enabled(o), o != 0);
  CHECK(!hdopt::Enabled(hdopt::FromIni(false, 4)));  // replace=0 at any scale: 1x
  CHECK(hdopt::Enabled(hdopt::FromIni(true, 4)));
}

TEST(unusable_replacements_are_skipped_and_quarantined_once) {
  texpack::QuarantineClear();
  // scratch inside the build tree (per process: parallel ctest runs must not share it)
  const std::filesystem::path dir = std::filesystem::current_path() / (L"texquar-" + std::to_wstring(GetCurrentProcessId()));
  std::filesystem::remove_all(dir);  // (a reused process id must not find old files)
  std::filesystem::create_directories(dir);
  // 1: bytes that are not a PNG
  const std::filesystem::path bad = dir / L"0123456789ABCDEF-16x8.png";
  {
    FILE* f = nullptr;
    REQUIRE(_wfopen_s(&f, bad.c_str(), L"wb") == 0 && f);
    const char junk[] = "this is not a png at all, just bytes";
    fwrite(junk, 1, sizeof junk, f);
    fclose(f);
  }
  CHECK(texpack::LoadReplacement(0x0123456789ABCDEFull, bad.wstring(), 16, 8, nullptr) == nullptr);
  CHECK_EQ(texpack::QuarantineList().size(), std::size_t{1});
  CHECK(texpack::LoadReplacement(0x0123456789ABCDEFull, bad.wstring(), 16, 8, nullptr) == nullptr);  // again: reported once
  CHECK_EQ(texpack::QuarantineList().size(), std::size_t{1});
  // 2: a valid PNG whose size is not a whole multiple (1, 2, 4, 8, 16) of the texture
  const std::filesystem::path wrong = dir / L"FEDCBA9876543210-16x8.png";
  REQUIRE(texpack::WritePng(wrong.wstring(), 24, 8, Pattern(24, 8)));
  CHECK(texpack::LoadReplacement(0xFEDCBA9876543210ull, wrong.wstring(), 16, 8, nullptr) == nullptr);
  CHECK_EQ(texpack::QuarantineList().size(), std::size_t{2});
  // 3: a valid 2x replacement loads and is not quarantined
  const std::filesystem::path good = dir / L"00000000000000AA-16x8.png";
  REQUIRE(texpack::WritePng(good.wstring(), 32, 16, Pattern(32, 16)));
  const auto img = texpack::LoadReplacement(0xAA, good.wstring(), 16, 8, nullptr);
  CHECK(img != nullptr);
  CHECK_EQ(texpack::QuarantineList().size(), std::size_t{2});
  // the files are left where they were (the runtime never moves or deletes them)
  CHECK(std::filesystem::exists(bad));
  CHECK(std::filesystem::exists(wrong));
  texpack::QuarantineClear();
  CHECK(!texpack::QuarantineAdd(L"x", L"y") == false);  // first time: true
  CHECK(!texpack::QuarantineAdd(L"x", L"y"));          // second: false
  texpack::QuarantineClear();
  std::error_code ec;
  std::filesystem::remove_all(dir, ec);  // (this test's own scratch folder)
}

MINITEST_MAIN()
