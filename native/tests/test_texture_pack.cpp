// Texture packs (ADR 0018): the texel hash (frozen: pack files are named by it), names, scales, alpha, mips, upscaling and
// the PNG round trip. No game data: synthetic images only.
#include "minitest.h"
#include "texture_pack.h"
#include "upscale.h"

#include <windows.h>

#include <filesystem>

namespace {
std::vector<std::uint32_t> Pattern(std::uint32_t w, std::uint32_t h) {
  std::vector<std::uint32_t> v(static_cast<std::size_t>(w) * h);
  for (std::uint32_t i = 0; i < v.size(); ++i) v[i] = i * 2654435761u ^ (i << 7);
  return v;
}
}  // namespace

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
  CHECK_EQ(texup::OpaqueFilled(cut, 16, 16)[200], 0xFF8090A0u);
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
  const std::wstring path = std::wstring(tmp) + L"hp2_texpack_test.png";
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

MINITEST_MAIN()
