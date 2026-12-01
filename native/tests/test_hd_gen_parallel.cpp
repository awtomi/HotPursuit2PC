// The parallel stages of the HD generation give the same bytes as the one-thread run: classification, the built-in filters,
// the colour fill for the model, the colour restore under transparent texels, the tileable-edge repair and the BC7 compression, on
// small synthetic images built in memory (no game data). Every image is processed alone, results go to slots by index.
#include "bc7.h"
#include "hd_gen_usage.h"
#include "minitest.h"
#include "texture_pack.h"
#include "upscale.h"

#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <vector>

namespace {

struct Pic {
  std::uint32_t w = 0, h = 0;
  std::vector<std::uint32_t> bgra;  // straight alpha, file units
};

std::uint32_t Rng(std::uint32_t& s) {
  s = s * 1664525u + 1013904223u;
  return s >> 8;
}

std::uint64_t Fnv(std::uint64_t h, const void* p, std::size_t n) {
  const auto* b = static_cast<const std::uint8_t*>(p);
  for (std::size_t i = 0; i < n; ++i) h = (h ^ b[i]) * 0x100000001B3ull;
  return h;
}
std::uint64_t HashWords(std::uint64_t h, const std::vector<std::uint32_t>& v) { return Fnv(h, v.data(), v.size() * 4); }

// A set of images of every kind the pipeline tells apart.
std::vector<Pic> MakeSet() {
  std::vector<Pic> set;
  std::uint32_t seed = 12345;
  for (int n = 0; n < 24; ++n) {
    Pic p;
    p.w = 16 + 8 * (n % 4);
    p.h = 16 + 8 * ((n / 2) % 3);
    p.bgra.resize(static_cast<std::size_t>(p.w) * p.h);
    for (std::uint32_t y = 0; y < p.h; ++y)
      for (std::uint32_t x = 0; x < p.w; ++x) {
        std::uint32_t& t = p.bgra[y * p.w + x];
        switch (n % 6) {
          case 0:  // photo-like noise, opaque
            t = 0xFF000000u | (Rng(seed) & 0xFFFFFF);
            break;
          case 1:  // cut-out with a hidden dirt colour under the transparent half
            t = y < p.h / 2 ? 0xFF2A3A4Au + ((x * 3) << 8) : 0x00405060u + (x << 16);
            break;
          case 2:  // glyph-like: two inks, anti-aliased rim, mostly transparent
            t = (x + y) % 11 < 3 ? 0xFFFFFFFFu : (x + y) % 11 == 3 ? 0x80B0B0B0u : 0x00000000u;
            break;
          case 3:  // few-colour flat art
            t = (x / 4 + y / 4) % 2 ? 0xFFE0A020u : 0xFF204080u;
            break;
          case 4:  // soft sheet (smoke): partly transparent
            t = (static_cast<std::uint32_t>(20 + 200 * std::sin(0.3 * x) * std::sin(0.3 * y) * std::sin(0.3 * x) * std::sin(0.3 * y)) << 24) | 0x808080u;
            break;
          default:  // tiling sine in x
            t = 0xFF000000u | (static_cast<std::uint32_t>(128 + 100 * std::sin(6.283185307 * x / p.w)) * 0x010101u);
        }
      }
    set.push_back(std::move(p));
  }
  return set;
}

// Every stage of the pipeline that works on one image, in the order hp2-texup runs them; returns a hash of everything it made.
std::uint64_t Process(const Pic& p) {
  std::uint64_t h = 0xCBF29CE484222325ull;
  texup::KindStats st;
  const texup::Kind kind = texup::Classify(p.bgra, p.w, p.h, &st);
  h = Fnv(h, &kind, sizeof kind);
  h = Fnv(h, &st, sizeof st);
  const bool glyph = texup::IsGlyph(p.bgra, p.w, p.h);
  h = Fnv(h, &glyph, sizeof glyph);
  std::vector<std::uint32_t> big;
  if (glyph && texup::UpscaleGlyph(p.bgra, p.w, p.h, 4, big)) {
    h = HashWords(h, big);
  } else if (kind == texup::Kind::Flat && texup::IsFewColourFlat(p.bgra, p.w, p.h) && texup::UpscaleFewColour(p.bgra, p.w, p.h, 4, big)) {
    h = HashWords(h, big);
  } else {
    big = texup::WithAlpha(texup::Upscale(p.bgra, p.w, p.h, 4, texup::Filter::Lanczos), texup::Upscale(p.bgra, p.w, p.h, 4, texup::Filter::Bilinear));
    h = HashWords(h, big);
  }
  h = HashWords(h, texup::Upscale(p.bgra, p.w, p.h, 2, texup::Filter::Nearest));
  const std::vector<std::uint32_t> filled = texup::OpaqueFilled(p.bgra, p.w, p.h);  // what the model is given
  h = HashWords(h, filled);
  h = HashWords(h, texup::Half(big, p.w * 4, p.h * 4));
  // colour restore under transparent texels and tileable-edge repair, on a 4x copy in the game's texel format (GS alpha, RGBA)
  texpack::Image img;
  img.w = p.w * 4;
  img.h = p.h * 4;
  img.scale = 4;
  img.texels.resize(big.size());
  for (std::size_t i = 0; i < big.size(); ++i) {
    const std::uint32_t v = big[i];
    img.texels[i] = ((v >> 16) & 0xFF) | (v & 0xFF00) | ((v & 0xFF) << 16) | (texpack::AlphaFromFile(v >> 24) << 24);
  }
  std::vector<std::uint32_t> orig(p.bgra.size());
  for (std::size_t i = 0; i < orig.size(); ++i) {
    const std::uint32_t v = p.bgra[i];
    orig[i] = ((v >> 16) & 0xFF) | (v & 0xFF00) | ((v & 0xFF) << 16) | (texpack::AlphaFromFile(v >> 24) << 24);
  }
  const bool restored = texpack::RestoreHiddenColour(img, orig.data());
  const bool wrapped = texpack::SeamlessWrap(img, orig.data());
  h = Fnv(h, &restored, sizeof restored);
  h = Fnv(h, &wrapped, sizeof wrapped);
  h = HashWords(h, img.texels);
  // BC7 of the finished level
  std::vector<std::uint8_t> blocks(bc7::ImageBytes(img.w, img.h));
  bc7::EncodeImage(img.texels.data(), img.w, img.h, blocks.data());
  return Fnv(h, blocks.data(), blocks.size());
}

std::vector<std::uint64_t> Run(const std::vector<Pic>& set, unsigned threads) {
  std::vector<std::uint64_t> out(set.size());
  hw::ParallelForIndex(set.size(), threads, [&](std::size_t i) { out[i] = Process(set[i]); });
  return out;
}

}  // namespace

TEST(parallel_stages_are_hash_identical_to_the_sequential_run) {
  const std::vector<Pic> set = MakeSet();
  const auto t0 = std::chrono::steady_clock::now();
  const std::vector<std::uint64_t> reference = Run(set, 1);
  const auto t1 = std::chrono::steady_clock::now();
  std::vector<std::uint64_t> parallel;
  for (const unsigned threads : {2u, 3u, 8u, 32u}) {
    parallel = Run(set, threads);
    CHECK(parallel == reference);
  }
  const auto t2 = std::chrono::steady_clock::now();
  parallel = Run(set, 8);
  const auto t3 = std::chrono::steady_clock::now();
  CHECK(parallel == reference);
  const double seq = std::chrono::duration<double, std::milli>(t1 - t0).count(), par = std::chrono::duration<double, std::milli>(t3 - t2).count();
  std::printf("  synthetic set of %zu images: 1 thread %.0f ms, 8 threads %.0f ms\n", set.size(), seq, par);
  // different images give different hashes (the comparison is not vacuous)
  CHECK(reference[0] != reference[1]);
  CHECK(reference[2] != reference[3]);
}

TEST(the_same_run_twice_is_stable) {
  const std::vector<Pic> set = MakeSet();
  CHECK(Run(set, 4) == Run(set, 4));
}

TEST(kinds_cover_every_branch_of_the_set) {
  const std::vector<Pic> set = MakeSet();
  int flat = 0, photo = 0, glyphs = 0, few = 0;
  for (const Pic& p : set) {
    (texup::Classify(p.bgra, p.w, p.h) == texup::Kind::Flat ? flat : photo) += 1;
    glyphs += texup::IsGlyph(p.bgra, p.w, p.h) ? 1 : 0;
    few += texup::IsFewColourFlat(p.bgra, p.w, p.h) ? 1 : 0;
  }
  CHECK(flat > 0);
  CHECK(photo > 0);
  CHECK(glyphs > 0);
  CHECK(few > 0);
}

MINITEST_MAIN()
