// A picture uploaded over a buffer the GPU has just drawn into counts even when GS memory already holds the same bytes: the title
// screen clears a buffer and uploads the logo over it every refresh. Skipped without a Direct3D 11 device.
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
    _putenv("HP2_GS_ASYNC=0");
    _putenv("HP2_GS_THREADS=0");
  }
} g_env;

constexpr u32 kPage = 352, kCbp = 0x3000;

void SetUp() {
  gpu::SetActive(false);  // (drops the targets of the test before)
  gs::Reset();
  gpu::SetScale(1);
  gpu::SetActive(true);
  gs::RegWrite(0x4E, 1ull << 32);  // ZBUF_1: depth mask
  gs::RegWrite(0x47, 0);
  gs::RegWrite(0x18, 0);
}
void Clear() {  // black, alpha 0x80, as the game does
  gs::RegWrite(0x4C, kPage | (8ull << 16));
  gs::RegWrite(0x40, (511ull << 16) | (63ull << 48));
  gs::RegWrite(0x00, 6u);
  gs::RegWrite(0x01, 0x80000000u);
  gs::RegWrite(0x05, 0);
  gs::RegWrite(0x05, (512ull * 16) | ((64ull * 16) << 16));
}
void Upload(u32 bp, u32 bw, u32 psm, u32 w, u32 h, const Bytes& data) {
  gs::RegWrite(0x50, (static_cast<u64>(bp) << 32) | (static_cast<u64>(bw) << 48) | (static_cast<u64>(psm) << 56));
  gs::RegWrite(0x51, 0);
  gs::RegWrite(0x52, w | (static_cast<u64>(h) << 32));
  gs::RegWrite(0x53, 0);
  gs::ImageData(data.data(), data.size());
}
Bytes Noise(std::size_t n) {
  Bytes b(n);
  u32 v = 1;
  for (auto& x : b) x = static_cast<std::uint8_t>((v = v * 1103515245u + 12345u) >> 16);
  return b;
}
}  // namespace

#define NEEDS_GPU()                \
  do {                             \
    gpu::SetActive(true);          \
    if (!gpu::Enabled()) SKIP("no Direct3D 11 device"); \
  } while (0)

TEST(a_logo_uploaded_again_over_a_cleared_buffer_is_the_same_every_refresh) {
  NEEDS_GPU();
  SetUp();
  Bytes ramp;
  for (u32 i = 0; i < 256; ++i) ramp.insert(ramp.end(), {static_cast<std::uint8_t>(i), 0, static_cast<std::uint8_t>(255 - i), 0x80});
  Upload(kCbp, 1, 0, 16, 16, ramp);
  const Bytes logo = Noise(512 * 64);
  const u64 tex0 = static_cast<u64>(kPage * 32 + 4) | (8ull << 14) | (0x13ull << 20) | (9ull << 26) | (6ull << 30) | (1ull << 34) | (static_cast<u64>(kCbp) << 37) | (2ull << 61);
  std::vector<u32> first;
  for (int refresh = 0; refresh < 4; ++refresh) {
    Clear();
    Upload(kPage * 32 + 4, 8, 0x13, 512, 64, logo);
    gs::RegWrite(0x06, tex0);  // (loads the palette)
    const auto pix = gs::TestGpuTexture(tex0, 0);
    REQUIRE(pix);
    const std::vector<u32> now(pix.get(), pix.get() + 512 * 64);
    if (refresh == 0) first = now;
    CHECK(now == first);
  }
}

TEST(a_32_bit_picture_uploaded_again_replaces_what_the_gpu_drew) {
  NEEDS_GPU();
  SetUp();
  Bytes picture = Noise(512 * 64 * 4);
  for (std::size_t i = 3; i < picture.size(); i += 4) picture[i] = 0x40;
  for (int refresh = 0; refresh < 3; ++refresh) {
    Clear();
    Upload(kPage * 32, 8, 0, 512, 64, picture);
    std::vector<gpu::ColorRead> reads;
    CHECK_EQ(gpu::ReadColor({static_cast<std::uint16_t>(kPage)}, reads), 1);
    REQUIRE(reads.size() == 1);
    const std::uint8_t* p = picture.data();
    CHECK_EQ((*reads[0].px)[0] & 0xFFFFFF, static_cast<u32>(p[0]) | (static_cast<u32>(p[1]) << 8) | (static_cast<u32>(p[2]) << 16));
    bool fresh = false;
    gpu::Present(kPage | (8ull << 9), 0, 0, 64, 32, &fresh);  // (the next refresh may read again)
  }
}

MINITEST_MAIN()
