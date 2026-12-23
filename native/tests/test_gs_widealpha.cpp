// Wide-alpha GPU targets (ADR 0043): a frame buffer keeps all 8 bits of alpha only while a PSMT8H read uses it, its pixels
// are converted both ways, a blend with Ad gives what the software GS gives, and a texture that wraps past the end of GS
// memory onto the buffer changes nothing. Runs on the GPU renderer at 1x and 8x (skipped without a Direct3D 11 device).
#include <cstdint>
#include <cstdlib>
#include <vector>

#include "gs.h"
#include "gs_gpu.h"
#include "minitest.h"

namespace {
using u32 = std::uint32_t;
using u64 = std::uint64_t;

struct Env {
  Env() {
    _putenv("HP2_GS_ASYNC=0");  // register writes act at once, on this thread
    _putenv("HP2_GS_THREADS=0");
    _putenv("HP2_WIDE_ALPHA=1");
  }
} g_env;

constexpr u32 kCbp = 0x3000;
constexpr u64 kAdLayer = 0x58;  // ALPHA: Cs * Ad + Cd

void Frame(u32 page, u32 fbw) {
  gs::RegWrite(0x4C, page | (static_cast<u64>(fbw) << 16));                    // FRAME_1: CT32
  gs::RegWrite(0x40, (static_cast<u64>(fbw * 64 - 1) << 16) | (31ull << 48));  // SCISSOR_1
}

void SetUp(bool gpu, int scale) {
  gpu::SetActive(false);  // (drops the targets of the test before)
  gs::Reset();
  gpu::SetScale(scale);
  gpu::SetActive(gpu);
  gs::RegWrite(0x4E, 1ull << 32);  // ZBUF_1: depth mask
  gs::RegWrite(0x47, 0);           // TEST_1: none
  gs::RegWrite(0x18, 0);           // XYOFFSET_1
  gs::RegWrite(0x08, 0);           // CLAMP_1: repeat
  gs::RegWrite(0x14, 0);           // TEX1_1: nearest
  gs::RegWrite(0x42, kAdLayer);
  std::vector<std::uint8_t> clut(256 * 4, 0x40);
  gs::RegWrite(0x50, (static_cast<u64>(kCbp) << 32) | (1ull << 48));  // BITBLTBUF: the palette, CT32
  gs::RegWrite(0x51, 0);
  gs::RegWrite(0x52, 16ull | (16ull << 32));
  gs::RegWrite(0x53, 0);
  gs::ImageData(clut.data(), clut.size());
}

void Vertex(u32 x, u32 y) { gs::RegWrite(0x05, static_cast<u64>(x * 16) | (static_cast<u64>(y * 16) << 16)); }

// An untextured sprite over [x0, x1) x [0, 32) of the frame, blended or not.
void Sprite(u32 x0, u32 x1, u32 r, u32 g, u32 b, u32 a, bool blend = false) {
  gs::RegWrite(0x00, 6u | (blend ? 0x40u : 0u));
  gs::RegWrite(0x01, r | (g << 8) | (b << 16) | (static_cast<u64>(a) << 24));
  Vertex(x0, 0);
  Vertex(x1, 32);
}

// A textured sprite into the buffer at page 64 that samples the texture at block `tbp`; the frame is set back afterwards.
void SampleElsewhere(u32 tbp, u32 tbw, u32 psm, u32 lw, u32 lh, u32 fbw) {
  Frame(64, fbw);
  gs::RegWrite(0x06, static_cast<u64>(tbp) | (static_cast<u64>(tbw) << 14) | (static_cast<u64>(psm) << 20) | (static_cast<u64>(lw) << 26) |
                         (static_cast<u64>(lh) << 30) | (1ull << 34) | (1ull << 35) | (static_cast<u64>(kCbp) << 37) | (1ull << 61));
  gs::RegWrite(0x00, 6u | 0x10u | 0x100u);  // PRIM: sprite, textured, UV
  gs::RegWrite(0x01, 0x80808080u);
  gs::RegWrite(0x03, 0);
  Vertex(0, 0);
  gs::RegWrite(0x03, (16ull * 16) | ((16ull * 16) << 16));
  Vertex(16, 16);
  Frame(0, fbw);
}
void ReadIndexed() { SampleElsewhere(0, 1, 0x1B, 6, 5, 1); }  // page 0 as PSMT8H

void Refreshes(int n) {
  bool fresh = false;
  for (int i = 0; i < n; ++i) gpu::Present(1ull << 9, 0, 0, 64, 32, &fresh);  // page 0, FBW 1
}

// The GPU target at page 0 as it is now (a pixel is drawn in the far corner first, so that a fresh read-back is due).
gpu::ColorRead Target0(u32 fbw) {
  Refreshes(1);
  gs::RegWrite(0x00, 6u);
  gs::RegWrite(0x01, 0x80000000u);
  Vertex(fbw * 64 - 1, 31);
  Vertex(fbw * 64, 32);
  std::vector<gpu::ColorRead> reads;
  if (gpu::ReadColor({0}, reads) != 1 || reads.empty()) return {};
  return reads[0];
}

u32 SoftwarePixel0() {  // the frame's pixel (0, 0): the first word of block 0
  std::size_t size = 0;
  const std::uint8_t* m = gs::TestLocalMemory(&size);
  return static_cast<u32>(m[0]) | (static_cast<u32>(m[1]) << 8) | (static_cast<u32>(m[2]) << 16) | (static_cast<u32>(m[3]) << 24);
}

bool Near(u32 a, u32 b) {  // colours within one step, alpha exact
  for (int shift = 0; shift < 24; shift += 8) {
    const int d = static_cast<int>((a >> shift) & 255) - static_cast<int>((b >> shift) & 255);
    if (d < -1 || d > 1) return false;
  }
  return (a >> 24) == (b >> 24);
}

void Layered(bool gpu, int scale) {  // ground with alpha 0x30, an indexed read some time ago, then a layer scaled by Ad
  SetUp(gpu, scale);
  Frame(0, 1);
  Sprite(0, 32, 40, 60, 80, 0x30);
  ReadIndexed();
}
}  // namespace

#define NEEDS_GPU()                \
  do {                             \
    gpu::SetActive(true);          \
    if (!gpu::Enabled()) SKIP("no Direct3D 11 device"); \
  } while (0)

TEST(an_ad_blend_after_an_indexed_read_gives_what_the_software_gs_gives) {
  NEEDS_GPU();
  Layered(false, 1);
  Sprite(0, 32, 200, 200, 200, 0x60, true);
  const u32 want = SoftwarePixel0();
  for (int scale : {1, 8}) {
    Layered(true, scale);
    CHECK(Target0(1).wide);
    Refreshes(40);
    Sprite(0, 32, 200, 200, 200, 0x60, true);
    const gpu::ColorRead r = Target0(1);
    REQUIRE(r.px);
    CHECK(!r.wide);
    CHECK(Near((*r.px)[0], want));
  }
}

TEST(while_the_indexed_read_is_in_use_the_target_stays_wide) {  // (Ad counts as 1 then: the BUSTED camera keeps its luma)
  NEEDS_GPU();
  Layered(true, 1);
  Sprite(0, 32, 200, 200, 200, 0xC0, true);
  const gpu::ColorRead r = Target0(1);
  REQUIRE(r.px);
  CHECK(r.wide);
  CHECK_EQ((*r.px)[0] >> 24, 0xC0u);
  CHECK_EQ((*r.px)[0] & 255, 240u);
}

TEST(the_alpha_of_pixels_already_drawn_is_converted_both_ways) {
  NEEDS_GPU();
  const u32 alphas[] = {0, 1, 0x40, 0x7F, 0x80};
  for (int scale : {1, 8}) {
    SetUp(true, scale);
    Frame(0, 1);
    for (u32 i = 0; i < 5; ++i) Sprite(i * 4, i * 4 + 4, 9, 9, 9, alphas[i]);
    ReadIndexed();
    gpu::ColorRead r = Target0(1);
    REQUIRE(r.px);
    CHECK(r.wide);
    for (u32 i = 0; i < 5; ++i) CHECK_EQ((*r.px)[i * 4] >> 24, alphas[i]);
    Sprite(20, 24, 9, 9, 9, 0xC0);
    Refreshes(40);
    Sprite(40, 48, 1, 1, 1, 0x80, true);  // an Ad blend elsewhere in the buffer
    r = Target0(1);
    REQUIRE(r.px);
    CHECK(!r.wide);
    for (u32 i = 0; i < 5; ++i) CHECK_EQ((*r.px)[i * 4] >> 24, alphas[i]);
    CHECK_EQ((*r.px)[20] >> 24, 0x80u);
  }
}

TEST(a_texture_that_wraps_onto_the_frame_buffer_leaves_its_alpha_range_alone) {
  NEEDS_GPU();
  SetUp(true, 1);
  Frame(0, 8);
  Sprite(0, 512, 9, 9, 9, 0x80);
  SampleElsewhere(15986, 8, 0x14, 9, 9, 8);  // 512x512 PSMT4 near the end of GS memory: its last rows lie in pages 0..3
  std::vector<gpu::ColorRead> reads;
  CHECK_EQ(gpu::ReadColor({0}, reads), 0);  // (the draw read page 0 back, so it does count as covering it)
  const gpu::ColorRead r = Target0(8);
  REQUIRE(r.px);
  CHECK(!r.wide);
}

MINITEST_MAIN()
