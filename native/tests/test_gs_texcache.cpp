// The GS's decoded-texture cache by content (P3 of the performance plan) and the palette snapshots (P2): a texture whose
// stored bytes and palette were decoded before comes back as the same buffer (so the GPU renderer keeps its texture and
// texture pack replacement), whatever address it is at; a changed palette decodes again.
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <random>
#include <vector>

#include "gs.h"
#include "minitest.h"
#include "perf.h"
#include "tex_content_cache.h"

namespace {
using u32 = std::uint32_t;
using u64 = std::uint64_t;

struct Env {
  Env() {
    _putenv("HP2_GS_ASYNC=0");  // register writes act at once, on this thread
    _putenv("HP2_GS_THREADS=0");
    _putenv("HP2_GPU=0");
  }
} g_env;

void Upload(u32 bp, u32 bw, u32 psm, u32 w, u32 h, const std::vector<std::uint8_t>& data) {
  gs::RegWrite(0x50, (static_cast<u64>(bp) << 32) | (static_cast<u64>(bw) << 48) | (static_cast<u64>(psm) << 56));  // BITBLTBUF (destination)
  gs::RegWrite(0x51, 0);                                                                                           // TRXPOS
  gs::RegWrite(0x52, w | (static_cast<u64>(h) << 32));                                                            // TRXREG
  gs::RegWrite(0x53, 0);                                                                                           // TRXDIR: host to local
  gs::ImageData(data.data(), data.size());
}
// 16x16 palette of 256 CT32 entries at `cbp`: entry i = base + i
void UploadPalette(u32 cbp, u32 base) {
  std::vector<std::uint8_t> d(256 * 4);
  for (u32 i = 0; i < 256; ++i) {
    // the palette is stored as the GS's 8-bit CLUT layout expects it: the uploaded 16x16 pixels are read back by CSM1 order
    const u32 e = base + i * 0x01010101u;
    std::memcpy(&d[i * 4], &e, 4);
  }
  Upload(cbp, 1, 0x00, 16, 16, d);
}
void UploadTexture8(u32 tbp) {  // 16x16 T8, index = x + 16 * y
  std::vector<std::uint8_t> d(256);
  for (u32 i = 0; i < 256; ++i) d[i] = static_cast<std::uint8_t>(i);
  Upload(tbp, 1, 0x13, 16, 16, d);
}
u64 Tex0T8(u32 tbp, u32 cbp) {
  return static_cast<u64>(tbp) | (1ull << 14) | (0x13ull << 20) | (4ull << 26) | (4ull << 30) | (1ull << 34) | (static_cast<u64>(cbp) << 37) |
         (1ull << 61);  // 16x16, CBP, CSM1, CLD 1
}
u64 Hits() { return perf::Get(perf::g.texCacheHits); }
u64 Misses() { return perf::Get(perf::g.texCacheMisses); }
}  // namespace

TEST(the_content_cache_finds_what_it_was_given_and_forgets_the_oldest) {
  gs::TexContentCache cache(100);
  const auto make = [] { return std::shared_ptr<const u32[]>(new u32[4]); };
  const gs::TexContentKey a{1, 0, 11}, b{1, 0, 12}, c{1, 0, 13};
  const auto pa = make(), pb = make(), pc = make();
  cache.Insert(a, pa, 40);
  cache.Insert(b, pb, 40);
  CHECK(cache.Find(a) == pa);  // (a is now the newest)
  cache.Insert(c, pc, 40);     // 120 bytes: b, the least recently used, goes
  CHECK(cache.Find(b) == nullptr);
  CHECK(cache.Find(a) == pa);
  CHECK(cache.Find(c) == pc);
  CHECK(cache.Find(gs::TexContentKey{2, 0, 11}) == nullptr);  // another shape
  CHECK(cache.Find(gs::TexContentKey{1, 5, 11}) == nullptr);  // another TEXA
  CHECK(cache.Bytes() <= 100);
}

TEST(the_shape_ignores_the_palette_fields_and_keeps_the_page_offset) {
  const u64 t = Tex0T8(0, 0x100);
  CHECK_EQ(gs::TexContentShape(t), gs::TexContentShape(Tex0T8(0, 0x200)));        // CBP is the palette's business
  CHECK_EQ(gs::TexContentShape(t), gs::TexContentShape(Tex0T8(32, 0x100)));       // 32 blocks = one page further
  CHECK(gs::TexContentShape(t) != gs::TexContentShape(Tex0T8(1, 0x100)));         // 256 bytes into the page
}

TEST(a_texture_decodes_once_then_comes_from_the_cache) {
  UploadPalette(0x100, 0x10203040u);
  UploadTexture8(0);
  const auto first = gs::TestDecodeTexture(Tex0T8(0, 0x100), 0);
  REQUIRE(first);
  const u64 decodes = gs::GetStats().textureDecodes;
  const auto again = gs::TestDecodeTexture(Tex0T8(0, 0x100), 0);
  CHECK(again == first);
  CHECK_EQ(gs::GetStats().textureDecodes, decodes);
}

TEST(a_changed_palette_misses_and_the_old_palette_hits_again) {
  UploadPalette(0x100, 0x10203040u);
  UploadTexture8(0);
  const auto a = gs::TestDecodeTexture(Tex0T8(0, 0x100), 0);
  REQUIRE(a);
  const u64 hits = Hits(), misses = Misses();
  UploadPalette(0x100, 0x55667788u);  // another palette at the same place
  const auto b = gs::TestDecodeTexture(Tex0T8(0, 0x100), 0);
  REQUIRE(b);
  CHECK(b != a);
  CHECK(b[5] != a[5]);
  CHECK_EQ(Misses(), misses + 1);
  UploadPalette(0x100, 0x10203040u);  // back to the first
  const auto c = gs::TestDecodeTexture(Tex0T8(0, 0x100), 0);
  CHECK(c == a);                      // the same buffer: no decode, the GPU keeps its texture
  CHECK_EQ(Hits(), hits + 1);
  CHECK_EQ(Misses(), misses + 1);
}

TEST(the_same_texels_at_another_address_share_the_buffer) {
  UploadPalette(0x100, 0x01020304u);
  UploadTexture8(0);
  const auto a = gs::TestDecodeTexture(Tex0T8(0, 0x100), 0);
  UploadTexture8(64);  // two pages further, same offset inside its page
  const auto b = gs::TestDecodeTexture(Tex0T8(64, 0x100), 0);
  REQUIRE(a);
  CHECK(a == b);
}

TEST(texa_is_part_of_the_content) {
  UploadPalette(0x100, 0x01020304u);
  UploadTexture8(0);
  const auto a = gs::TestDecodeTexture(Tex0T8(0, 0x100), 0);
  const auto b = gs::TestDecodeTexture(Tex0T8(0, 0x100), 0x80);
  CHECK(a != nullptr && b != nullptr);
  CHECK(b != nullptr);
  // (CT32 palette entries ignore TEXA: the texels are equal, the buffers need not be shared, but a hit must not give wrong texels)
  for (u32 i = 0; i < 256; ++i) CHECK_EQ(a[i], b[i]);
}

TEST(a_texture_that_starts_inside_a_page_sees_changes_in_the_page_after_its_last_one) {
  // 64x32 CT32 at block 16: 8 KB from byte 4096, so its bytes lie in pages 0 and 1 although only page 0 is named by its rectangle
  const u64 tex0 = 16ull | (1ull << 14) | (6ull << 26) | (5ull << 30) | (1ull << 34);
  std::mt19937_64 rng(99);
  std::vector<std::uint8_t> a(4u << 20), b;
  for (auto& v : a) v = static_cast<std::uint8_t>(rng());
  b = a;
  for (std::size_t i = 8192; i < 12288; ++i) b[i] = static_cast<std::uint8_t>(rng());
  gs::TestLoadLocalMemory(a.data(), a.size());
  const auto first = gs::TestDecodeTexture(tex0, 0);
  gs::TestLoadLocalMemory(b.data(), b.size());
  const auto changed = gs::TestDecodeTexture(tex0, 0);
  REQUIRE(first && changed);
  CHECK(first != changed);
  CHECK(std::memcmp(first.get(), changed.get(), 64 * 32 * 4) != 0);
  gs::TestLoadLocalMemory(a.data(), a.size());
  CHECK(gs::TestDecodeTexture(tex0, 0) == first);  // the old bytes again: found by content
}

namespace {
// Texture of `psm` (T8 0x13, T4 0x14, T8H 0x1B) of 2^lw x 2^lh at block `tbp`, buffer width 1, palette at `cbp`
u64 Tex0Of(u32 tbp, u32 psm, u32 lw, u32 lh, u32 cbp) {
  return static_cast<u64>(tbp) | (1ull << 14) | (static_cast<u64>(psm) << 20) | (static_cast<u64>(lw) << 26) | (static_cast<u64>(lh) << 30) |
         (1ull << 34) | (static_cast<u64>(cbp) << 37) | (1ull << 61);
}
std::vector<std::uint8_t> Ramp(std::size_t n, u32 mul) {
  std::vector<std::uint8_t> d(n);
  for (std::size_t i = 0; i < n; ++i) d[i] = static_cast<std::uint8_t>(i * mul + 3);
  return d;
}
}  // namespace

TEST(a_neighbour_in_the_same_page_does_not_decode_a_texture_again_but_its_own_texels_do) {
  UploadPalette(0x100, 0x10203040u);
  // two 16x16 T8 textures one block (256 bytes) apart in the same page, and two 32x16 T4 textures in the page after
  for (int t4 = 0; t4 < 2; ++t4) {
    const u32 psm = t4 ? 0x14 : 0x13, w = t4 ? 32 : 16, base = t4 ? 96 : 32, n = w * 16 / (t4 ? 2 : 1), lw = t4 ? 5 : 4;
    const std::vector<std::uint8_t> own = Ramp(n, 1), other = Ramp(n, 5);
    Upload(base, 1, psm, w, 16, own);
    Upload(base + 1, 1, psm, w, 16, other);
    const u64 tex0 = Tex0Of(base, psm, lw, 4, 0x100);
    const auto first = gs::TestDecodeTexture(tex0, 0);
    REQUIRE(first);
    const u64 decodes = gs::GetStats().textureDecodes, misses = Misses();
    Upload(base + 1, 1, psm, w, 16, Ramp(n, 9));  // (a) the neighbour is rewritten: same page, other bytes
    const auto again = gs::TestDecodeTexture(tex0, 0);
    CHECK(again == first);
    CHECK_EQ(gs::GetStats().textureDecodes, decodes);
    CHECK_EQ(Misses(), misses);
    std::vector<std::uint8_t> changed = own;  // (b) its last texel (the far corner of its block) changes
    changed[n - 1] = static_cast<std::uint8_t>(changed[n - 1] ^ 0xF0);
    Upload(base, 1, psm, w, 16, changed);
    const auto after = gs::TestDecodeTexture(tex0, 0);
    REQUIRE(after);
    CHECK(after != first);
    CHECK_EQ(Misses(), misses + 1);
    CHECK(after[w * 16 - 1] != first[w * 16 - 1]);
    CHECK_EQ(after[0], first[0]);
  }
}

TEST(a_high_byte_texture_over_32_bit_data_sees_a_change_in_the_far_block) {
  UploadPalette(0x100, 0x10203040u);
  std::vector<std::uint8_t> d(16 * 16 * 4);  // 16x16 CT32 = four 8x8 blocks; T8H reads the top byte of each word
  for (std::size_t i = 0; i < d.size(); ++i) d[i] = static_cast<std::uint8_t>(i * 7 + 1);
  Upload(64, 1, 0x00, 16, 16, d);
  const u64 tex0 = Tex0Of(64, 0x1B, 4, 4, 0x100);
  const auto first = gs::TestDecodeTexture(tex0, 0);
  REQUIRE(first);
  std::vector<std::uint8_t> changed = d;
  changed[d.size() - 1] = static_cast<std::uint8_t>(changed[d.size() - 1] + 1);  // texel (15,15), top byte
  Upload(64, 1, 0x00, 16, 16, changed);
  const auto after = gs::TestDecodeTexture(tex0, 0);
  REQUIRE(after);
  CHECK(after != first);
  CHECK(after[255] != first[255]);
  CHECK_EQ(after[254], first[254]);
  Upload(64, 1, 0x00, 16, 16, d);  // and back: found by content
  CHECK(gs::TestDecodeTexture(tex0, 0) == first);
}

TEST(the_per_primitive_texture_memo_answers_again_until_memory_or_palette_changes) {
  UploadPalette(0x100, 0x10203040u);
  const u64 tex0 = Tex0Of(200, 0x13, 4, 4, 0x100);
  Upload(200, 1, 0x13, 16, 16, Ramp(256, 1));
  const auto a = gs::TestGpuTexture(tex0, 0);
  REQUIRE(a);
  CHECK(gs::TestGpuTexture(tex0, 0) == a);  // memo hit: the same buffer
  Upload(200, 1, 0x13, 16, 16, Ramp(256, 3));  // an upload into its page between two primitives
  const auto b = gs::TestGpuTexture(tex0, 0);
  REQUIRE(b);
  CHECK(b != a);
  CHECK(b[7] != a[7]);
  CHECK(gs::TestGpuTexture(tex0, 0) == b);
  UploadPalette(0x100, 0x55667788u);  // a palette load
  const auto c = gs::TestGpuTexture(tex0, 0);
  REQUIRE(c);
  CHECK(c != b);
  CHECK(gs::TestGpuTexture(tex0, 0x80) != nullptr);  // another TEXA is asked afresh
}

namespace {
// A random run of palette uploads and loads over a few overlapping places (some off a page boundary); the palette buffer
// after every load, as hashes.
std::vector<u64> PaletteTrace(int memo, u64 seed) {
  gs::TestSetClutMemo(memo);
  gs::Reset();
  const auto tex0 = [](u32 psm, u32 cbp, u32 cpsm, u32 csa) {
    return static_cast<u64>(psm) << 20 | (static_cast<u64>(cbp) << 37) | (static_cast<u64>(cpsm) << 51) | (static_cast<u64>(csa) << 56) | (1ull << 61);
  };
  gs::RegWrite(0x06, tex0(0x13, 0x200, 0, 0));  // a known start: all 256 entries from empty memory
  std::mt19937_64 rng(seed);
  const u32 cbps[] = {0x100, 0x101, 0x11F, 0x120, 0x13F, 0x140, 0x141, 0x15F};
  std::vector<u64> trace;
  for (int step = 0; step < 900; ++step) {
    if (rng() % 3 == 0) {  // an upload: a few fixed contents, so the same palette comes back often
      const u32 psms[] = {0x00, 0x02, 0x0A};
      const u32 psm = psms[rng() % 3], bp = cbps[rng() % 8] + static_cast<u32>(rng() % 3);
      const u32 w = 8u << (rng() % 3), h = 8u << (rng() % 3);
      std::mt19937_64 content(static_cast<u64>(rng() % 3) * 977 + w + h);
      std::vector<std::uint8_t> d(static_cast<std::size_t>(w) * h * (psm == 0 ? 4 : 2));
      for (auto& v : d) v = static_cast<std::uint8_t>(content());
      Upload(bp, 1, psm, w, h, d);
    } else {
      const u32 cpsms[] = {0, 2, 0xA};
      gs::RegWrite(0x06, tex0(rng() % 2 ? 0x13 : 0x14, cbps[rng() % 8], cpsms[rng() % 3], static_cast<u32>(rng() % 32)));
      u32 clut[256];
      bool c16 = false;
      const u64 version = gs::TestClutState(clut, &c16);
      u64 h = version * 31 + (c16 ? 1 : 0);
      for (u32 v : clut) h = (h ^ v) * 1099511628211ull;
      trace.push_back(h);
    }
  }
  return trace;
}
}  // namespace

TEST(palette_snapshots_give_the_palette_a_full_load_gives) {
  for (u64 seed = 1; seed <= 4; ++seed) {
    const std::vector<u64> with = PaletteTrace(1, seed);
    const u64 skipsBefore = perf::Get(perf::g.clutSkips);
    (void)skipsBefore;
    const std::vector<u64> without = PaletteTrace(0, seed);
    CHECK_EQ(with.size(), without.size());
    CHECK(with == without);
  }
  gs::TestSetClutMemo(-1);
  CHECK(perf::Get(perf::g.clutSkips) > 0);  // (and the snapshots were used)
}

MINITEST_MAIN()
