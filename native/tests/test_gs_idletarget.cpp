// Small GPU targets the game stopped using are written back to GS memory and freed: never over the pixels of a target drawn later, and
// a read of memory that two targets stand for ends with the newer picture. Skipped without a Direct3D 11 device.
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <thread>
#include <vector>

#include "gs.h"
#include "gs_gpu.h"
#include "gs_scale.h"
#include "minitest.h"

namespace {
using u32 = std::uint32_t;
using u64 = std::uint64_t;

struct Env {
  Env() {
    _putenv("HP2_GS_ASYNC=0");
    _putenv("HP2_GS_THREADS=0");
  }
} g_env;

void SetUp() {
  gpu::SetActive(false);  // (drops the targets of the test before)
  gs::Reset();
  gpu::SetScale(1);
  gpu::SetActive(true);
  gs::RegWrite(0x4E, 1ull << 32);  // ZBUF_1: depth mask
  gs::RegWrite(0x47, 0);
  gs::RegWrite(0x18, 0);
}
void Fill(u32 page, u32 fbw, u32 psm, u32 rows, u32 rgba) {
  gs::RegWrite(0x4C, page | (static_cast<u64>(fbw) << 16) | (static_cast<u64>(psm) << 24));
  gs::RegWrite(0x40, (static_cast<u64>(fbw * 64 - 1) << 16) | (static_cast<u64>(rows - 1) << 48));
  gs::RegWrite(0x00, 6u);
  gs::RegWrite(0x01, rgba);
  gs::RegWrite(0x05, 0);
  gs::RegWrite(0x05, static_cast<u64>(fbw * 64 * 16) | (static_cast<u64>(rows * 16) << 16));
}
void Small(u32 rows) { Fill(4, 1, 0x02, rows, 0x800000FFu); }                    // page 4 (and 5): 16-bit, one page wide
void Large(u32 pageRows) { Fill(0, 4, 0x00, pageRows * 32, 0x8000FF00u); }       // from page 0, four pages a row

std::vector<gpu::ColorRead> WhenIdle() {  // everything FreeIdleTargets hands back once the small target is idle
  std::vector<gpu::ColorRead> all, out;
  Fill(100, 4, 0x00, 32, 0x80000000u);  // the buffer on screen (a refresh counts only when it shows a target)
  bool fresh = false;
  for (int i = 0; i < static_cast<int>(gpuscale::kIdleTargetRefreshes) + 60; ++i) {
    if (i > static_cast<int>(gpuscale::kIdleTargetRefreshes)) {  // (the read is collected when the GPU is done: give it work and time)
      Fill(100, 4, 0x00, 32, 0x80000000u + static_cast<u32>(i));
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    gpu::Present(100ull | (4ull << 9), 0, 0, 64, 32, &fresh);
    gpu::FreeIdleTargets(out);
    all.insert(all.end(), out.begin(), out.end());
  }
  return all;
}
}  // namespace

#define NEEDS_GPU()                \
  do {                             \
    gpu::SetActive(true);          \
    if (!gpu::Enabled()) SKIP("no Direct3D 11 device"); \
  } while (0)

TEST(an_idle_small_target_alone_is_written_back) {
  NEEDS_GPU();
  SetUp();
  Small(64);
  const auto out = WhenIdle();
  REQUIRE(out.size() == 1);
  CHECK_EQ(out[0].page, 4u);
  CHECK_EQ(out[0].skipRows, 0ull);
}

TEST(an_idle_small_target_is_not_written_over_a_newer_picture) {
  NEEDS_GPU();
  SetUp();
  Small(64);
  Large(2);  // pages 0..7
  std::vector<gpu::ColorRead> reads;
  CHECK_EQ(gpu::ReadColor({0}, reads), 1);  // GS memory holds the large one from here on
  CHECK_EQ(WhenIdle().size(), 0u);
}

TEST(only_the_pages_no_newer_target_holds_are_written_back) {
  NEEDS_GPU();
  SetUp();
  Fill(3, 1, 0x02, 128, 0x800000FFu);  // pages 3 and 4
  Large(1);                            // pages 0..3
  const auto out = WhenIdle();
  REQUIRE(out.size() == 1);
  CHECK_EQ(out[0].page, 3u);
  CHECK_EQ(out[0].skipRows, 1ull);
}

TEST(a_small_target_newer_than_an_unread_one_is_kept_and_read_last) {
  NEEDS_GPU();
  SetUp();
  Large(2);
  Small(64);
  CHECK_EQ(WhenIdle().size(), 0u);
  std::vector<gpu::ColorRead> reads;
  CHECK_EQ(gpu::ReadColor({4}, reads), 1);
  REQUIRE(reads.size() == 2);
  CHECK_EQ(reads[0].page, 0u);
  CHECK_EQ(reads[1].page, 4u);
}

TEST(both_pictures_come_back_again_in_the_same_refresh) {  // (a cached read must not hide the other target)
  NEEDS_GPU();
  SetUp();
  Small(64);
  Large(2);
  std::vector<gpu::ColorRead> reads;
  CHECK_EQ(gpu::ReadColor({4}, reads), 1);
  CHECK_EQ(reads.size(), 2u);
  Small(64);
  Large(2);
  CHECK_EQ(gpu::ReadColor({4}, reads), 1);
  REQUIRE(reads.size() == 2);
  CHECK_EQ(reads[1].page, 0u);
}

MINITEST_MAIN()
