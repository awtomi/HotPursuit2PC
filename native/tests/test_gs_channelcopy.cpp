// The arrest camera's black-and-white picture (ADR 0047), as the game draws it: the scene's green copied into the alpha of the other
// buffer through 16-bit views, page by page, then that alpha drawn through a grey palette. The GPU renderer at 1x and 8x must give what
// the software GS gives, without a target per page. Skipped without a Direct3D 11 device.
#include <cstdint>
#include <cstdlib>
#include <vector>

#include "gs.h"
#include "gs_gpu.h"
#include "minitest.h"

namespace {
using u32 = std::uint32_t;
using u64 = std::uint64_t;
using Bytes = std::vector<std::uint8_t>;

struct Env {
  Env() {
    _putenv("HP2_GS_ASYNC=0");  // register writes act at once, on this thread
    _putenv("HP2_GS_THREADS=0");
    _putenv("HP2_WIDE_ALPHA=1");
  }
} g_env;

constexpr u32 kCbp = 0x3000, kScene = 8, kLuma = 0, kOut = 16, kPages = 4;  // buffers of 128 x 64 pixels: 2 x 2 pages

void Frame(u32 page, u32 fbw, u32 psm = 0, u32 mask = 0) {
  gs::RegWrite(0x4C, page | (static_cast<u64>(fbw) << 16) | (static_cast<u64>(psm) << 24) | (static_cast<u64>(mask) << 32));
  gs::RegWrite(0x40, (static_cast<u64>(fbw * 64 - 1) << 16) | (63ull << 48));
}
void Vertex(u32 x, u32 y) { gs::RegWrite(0x05, static_cast<u64>(x * 16) | (static_cast<u64>(y * 16) << 16)); }
void Uv(u32 u16th, u32 v16th) { gs::RegWrite(0x03, static_cast<u64>(u16th) | (static_cast<u64>(v16th) << 16)); }
void Flat(u32 x0, u32 y0, u32 x1, u32 y1, u32 rgba) {
  gs::RegWrite(0x00, 6u);
  gs::RegWrite(0x01, rgba);
  Vertex(x0, y0);
  Vertex(x1, y1);
}
void Tex0(u32 page, u32 tbw, u32 psm, u32 lw, u32 lh) {
  gs::RegWrite(0x06, static_cast<u64>(page * 32) | (static_cast<u64>(tbw) << 14) | (static_cast<u64>(psm) << 20) | (static_cast<u64>(lw) << 26) |
                         (static_cast<u64>(lh) << 30) | (1ull << 34) | (static_cast<u64>(kCbp) << 37) | (1ull << 61));
}

void SetUp(bool gpu, int scale) {
  gpu::SetActive(false);  // (drops the targets of the test before)
  gs::Reset();
  gpu::SetScale(scale);
  gpu::SetActive(gpu);
  gs::RegWrite(0x4E, 1ull << 32);  // ZBUF_1: depth mask
  gs::RegWrite(0x47, 0);           // TEST_1
  gs::RegWrite(0x18, 0);           // XYOFFSET_1
  gs::RegWrite(0x08, 5);           // CLAMP_1
  gs::RegWrite(0x14, 0);           // TEX1_1: nearest
  gs::RegWrite(0x3B, 0x80ull << 32);  // TEXA
  Bytes clut;
  for (u32 i = 0; i < 256; ++i) clut.insert(clut.end(), {static_cast<std::uint8_t>(i), static_cast<std::uint8_t>(i), static_cast<std::uint8_t>(i), 0x80});
  gs::RegWrite(0x50, (static_cast<u64>(kCbp) << 32) | (1ull << 48));
  gs::RegWrite(0x51, 0);
  gs::RegWrite(0x52, 16ull | (16ull << 32));
  gs::RegWrite(0x53, 0);
  gs::ImageData(clut.data(), clut.size());
}

void Arrest(bool gpu, int scale) {
  SetUp(gpu, scale);
  Frame(kLuma, 2);
  Flat(0, 0, 128, 64, 0x80102030u);
  Frame(kScene, 2);
  for (u32 y = 0; y < 64; y += 4)  // a different green in every 8 x 4 cell
    for (u32 x = 0; x < 128; x += 8) Flat(x, y, x + 8, y + 4, 0x80000000u | (200u << 16) | (((x * 2 + y * 3 + 5) & 255) << 8) | 40u);
  gs::RegWrite(0x47, 0x31001);  // ATE never, FB_ONLY
  for (u32 p = 0; p < kPages; ++p) {
    Frame(kLuma + p, 1, 0x02, 0x7FFF);
    Tex0(kScene + p, 1, 0x02, 6, 6);
    gs::RegWrite(0x00, 6u | 0x10u | 0x100u);
    gs::RegWrite(0x01, 0x80808080u);
    for (u32 x = 8; x < 64; x += 16) {
      Uv((x - 8) * 16, 8);
      Vertex(x, 0);
      Uv(x * 16, 64 * 16 + 8);
      Vertex(x + 8, 64);
    }
  }
  Frame(kOut, 2);
  Tex0(kLuma, 2, 0x1B, 7, 6);
  gs::RegWrite(0x00, 6u | 0x10u | 0x100u);
  gs::RegWrite(0x01, 0x80808080u);
  Uv(8, 8);
  Vertex(0, 0);
  Uv(128 * 16 + 8, 64 * 16 + 8);
  Vertex(128, 64);
  gs::RegWrite(0x47, 0);
}

Bytes Memory(u32 page) {  // (what the GPU holds there is stored first, as a T8 read of the pages does)
  gs::TestGpuTexture(static_cast<u64>(page * 32) | (4ull << 14) | (0x13ull << 20) | (8ull << 26) | (7ull << 30) | (1ull << 34) | (static_cast<u64>(kCbp) << 37), 0);
  std::size_t size = 0;
  const std::uint8_t* m = gs::TestLocalMemory(&size);
  return Bytes(m + page * 8192, m + (page + kPages) * 8192);
}
int WorstDifference(const Bytes& a, const Bytes& b) {
  int worst = 0;
  for (std::size_t i = 0; i < a.size(); ++i) worst = std::max(worst, std::abs(static_cast<int>(a[i]) - static_cast<int>(b[i])));
  return worst;
}
}  // namespace

#define NEEDS_GPU()                \
  do {                             \
    gpu::SetActive(true);          \
    if (!gpu::Enabled()) SKIP("no Direct3D 11 device"); \
  } while (0)

TEST(the_software_gs_keeps_seven_bits_of_the_green) {
  Arrest(false, 1);
  const Bytes out = Memory(kOut);
  CHECK_EQ(static_cast<int>(out[0]), 5 & 0xFE);  // (pixel 0, 0: green 5; the lowest bit is the old alpha's, 0)
  std::vector<bool> seen(256);
  for (std::size_t i = 0; i < out.size(); i += 4) seen[out[i]] = true;
  int greys = 0;
  for (bool s : seen) greys += s ? 1 : 0;
  CHECK(greys > 60);  // (with the mask applied to the raw 16-bit value: two, black and white)
}

TEST(the_gpu_gives_the_same_grey_picture_without_a_target_per_page) {
  NEEDS_GPU();
  Arrest(false, 1);
  const Bytes want = Memory(kOut);
  for (int scale : {1, 8}) {
    Arrest(true, scale);
    std::vector<gpu::ColorRead> reads;
    CHECK_EQ(gpu::ReadColor({0, 1, 2, 3}, reads), 1);
    REQUIRE(reads.size() == 1);  // the luma buffer alone: nothing one page wide, and not read back before
    CHECK_EQ(reads[0].fbw, 2u);
    CHECK(!reads[0].is16);
    CHECK(WorstDifference(Memory(kOut), want) <= 1);
  }
}

MINITEST_MAIN()
