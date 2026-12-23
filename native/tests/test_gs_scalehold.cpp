// A change of internal resolution drops the GPU targets (scale_hold.h): the last picture stays on screen until the game has
// redrawn the displayed buffer at the new scale, never the stale GS memory behind it, and the hold always ends. The GPU tests
// are skipped without a Direct3D 11 device.
#include <cstdint>
#include <cstdlib>
#include <vector>

#include "gs.h"
#include "gs_gpu.h"
#include "minitest.h"
#include "scale_hold.h"

namespace {
using u32 = std::uint32_t;
using u64 = std::uint64_t;

struct Env {
  Env() {
    _putenv("HP2_GS_ASYNC=0");
    _putenv("HP2_GS_THREADS=0");
  }
} g_env;

constexpr u64 kShow0 = 1ull << 9, kShow1 = (1ull << 9) | 64;  // DISPFB: page 0 / page 64, FBW 1
constexpr u32 kRed = 0x0000C8, kGreen = 0x00C800, kBlue = 0xC80000;

void SetUp() {
  gpu::SetActive(false);
  gs::Reset();
  gpu::SetScale(2);
  gpu::SetActive(true);
  gs::RegWrite(0x4E, 1ull << 32);  // ZBUF_1: depth mask
  gs::RegWrite(0x47, 0);           // TEST_1: none
  gs::RegWrite(0x18, 0);           // XYOFFSET_1
}
void Vertex(u32 x, u32 y) { gs::RegWrite(0x05, static_cast<u64>(x * 16) | (static_cast<u64>(y * 16) << 16)); }
void Fill(u32 page, u32 rgb) {  // the whole 64x32 buffer
  gs::RegWrite(0x4C, page | (1ull << 16));             // FRAME_1: CT32, FBW 1
  gs::RegWrite(0x40, (63ull << 16) | (31ull << 48));   // SCISSOR_1
  gs::RegWrite(0x00, 6u);
  gs::RegWrite(0x01, rgb | (0x80ull << 24));
  Vertex(0, 0);
  Vertex(64, 32);
}
struct Refresh {
  bool shown = false, fresh = false;
};
Refresh Show(u64 dispfb) {
  Refresh r;
  r.shown = gpu::Present(dispfb, 0, 0, 64, 32, &r.fresh);
  return r;
}
u32 Pixel() {  // the shown picture's first pixel as 0xBBGGRR
  std::vector<std::uint32_t> bgra;
  int w = 0, h = 0;
  if (!gpu::ReadFrame(bgra, &w, &h) || bgra.empty()) return ~0u;
  const u32 v = bgra[0];
  return (v & 0xFF00u) | ((v & 0xFFu) << 16) | ((v >> 16) & 0xFFu);
}
}  // namespace

#define NEEDS_GPU()                                     \
  do {                                                  \
    gpu::SetActive(true);                               \
    if (!gpu::Enabled()) SKIP("no Direct3D 11 device"); \
  } while (0)

TEST(the_old_picture_stays_until_both_buffers_were_redrawn) {
  NEEDS_GPU();
  SetUp();
  Fill(0, kRed);
  CHECK(Show(kShow0).fresh);
  gpu::SetScale(4);
  Refresh r = Show(kShow0);  // no target: GS memory must not show
  CHECK(r.shown);
  CHECK(!r.fresh);
  CHECK_EQ(Pixel(), kRed);
  Fill(64, kBlue);  // half drawn when the targets went: the first buffer after the drop
  r = Show(kShow1);
  CHECK(r.shown);
  CHECK(!r.fresh);
  CHECK_EQ(Pixel(), kRed);
  Fill(0, kGreen);
  r = Show(kShow0);
  CHECK(r.fresh);
  CHECK_EQ(Pixel(), kGreen);
}

TEST(a_screen_that_is_not_redrawn_is_released_after_the_limit) {
  NEEDS_GPU();
  SetUp();
  Fill(0, kRed);
  Show(kShow0);
  gpu::SetScale(4);
  for (int i = 0; i < scalehold::kMaxRefreshes; ++i) REQUIRE(Show(kShow0).shown);
  CHECK(!Show(kShow0).shown);  // (GS memory again, as for any buffer without a target)
}

TEST(a_single_buffer_screen_shows_the_new_target_at_the_limit) {
  NEEDS_GPU();
  SetUp();
  Fill(0, kRed);
  Show(kShow0);
  gpu::SetScale(4);
  Fill(0, kGreen);
  for (int i = 0; i < scalehold::kMaxRefreshes; ++i) REQUIRE(!Show(kShow0).fresh);
  CHECK(Show(kShow0).fresh);
  CHECK_EQ(Pixel(), kGreen);
}

TEST(no_picture_is_held_over_a_screen_shown_from_gs_memory) {
  NEEDS_GPU();
  SetUp();
  Fill(0, kRed);
  Show(kShow0);
  CHECK(!Show(kShow1).shown);  // (no target there: the software picture is on screen)
  gpu::SetScale(4);
  CHECK(!Show(kShow1).shown);
}

TEST(the_software_gs_takes_over_at_once) {
  NEEDS_GPU();
  SetUp();
  Fill(0, kRed);
  Show(kShow0);
  gpu::SetScale(4);
  gpu::SetActive(false);
  gpu::SetActive(true);
  CHECK(!Show(kShow0).shown);
}

TEST(the_hold_counts_changes_of_buffer_not_of_offset) {
  scalehold::Hold h;
  CHECK(!h.Keep(kShow0, true));  // (not started)
  h.Start(false);
  CHECK(!h.Keep(kShow0, true));
  h.Start(true);
  CHECK(h.Keep(kShow0, false));
  CHECK(h.Keep(kShow0 | (1ull << 43), true));  // DBY: the same buffer
  CHECK(h.Keep(kShow1, true));
  CHECK(h.Keep(kShow1, true));
  CHECK(!h.Keep(kShow0, true));
  CHECK(!h.Keep(kShow1, true));
}

TEST(a_buffer_without_a_target_keeps_the_hold_until_the_limit) {
  scalehold::Hold h;
  h.Start(true);
  for (int i = 0; i < scalehold::kMaxRefreshes; ++i) CHECK(h.Keep(i & 1 ? kShow0 : kShow1, false));
  CHECK(!h.Keep(kShow0, false));
}

MINITEST_MAIN()
