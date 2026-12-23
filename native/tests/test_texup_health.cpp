// Health checks of hp2-texup's upscaler runs (texup_health.h): device-lost text detection, the bounded output monitor, the retry
// ladder and the check of expected output files. No process, no GPU; fake files under .cache\scratch\texup-health.
#include "texup_health.h"
#include "minitest.h"

#include <process.h>

#include <cstdio>
#include <filesystem>
#include <string>
#include <vector>

namespace fs = std::filesystem;
using namespace texhealth;

namespace {
fs::path Scratch() {
  fs::path dir = fs::path(HP2_SOURCE_DIR) / ".cache" / "scratch" / "texup-health" / std::to_string(_getpid());
  std::error_code ec;
  static const bool cleared = (fs::remove_all(dir, ec), true);  // (once: a reused process id must not find old files)
  (void)cleared;
  fs::create_directories(dir, ec);
  return dir;
}
// a PNG header (signature + IHDR of w x h) and some filler: enough for the header check
void WriteFakePng(const fs::path& p, std::uint32_t w, std::uint32_t h) {
  unsigned char b[40] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n', 0, 0, 0, 13, 'I', 'H', 'D', 'R'};
  for (int i = 0; i < 4; ++i) b[16 + i] = static_cast<unsigned char>(w >> (24 - 8 * i)), b[20 + i] = static_cast<unsigned char>(h >> (24 - 8 * i));
  std::FILE* f = _wfopen(p.c_str(), L"wb");
  CHECK(f != nullptr);
  if (f) std::fwrite(b, 1, sizeof b, f), std::fclose(f);
}
}  // namespace

TEST(detects_the_real_device_lost_strings) {
  CHECK(ToolOutputLooksFailed("vkQueueSubmit failed -4"));
  CHECK(ToolOutputLooksFailed("0.00%\nvkQueueSubmit failed -4\n0.00%"));
  CHECK(ToolOutputLooksFailed("vkWaitForFences failed -4"));
  CHECK(ToolOutputLooksFailed("vkAllocateMemory failed -2"));
  CHECK(ToolOutputLooksFailed("ERROR: DEVICE LOST"));
  CHECK(ToolOutputLooksFailed("Out Of Memory while allocating"));
  CHECK(ToolOutputLooksFailed("something failed -7"));
}

TEST(clean_tool_output_is_not_flagged) {
  CHECK(!ToolOutputLooksFailed(""));
  CHECK(!ToolOutputLooksFailed("[0 NVIDIA GeForce RTX 5070 Ti]  queueC=2[8]  queueG=0[16]  queueT=1[2]"));
  CHECK(!ToolOutputLooksFailed("0.00%\n50.00%\n100.00%\n"));
  CHECK(!ToolOutputLooksFailed("[0 NVIDIA GeForce RTX 5070 Ti]  fp16-p/s/a=1/1/1  int8-p/s/a=1/1/1"));
}

TEST(monitor_counts_failing_lines_across_any_chunking) {
  const std::string text = "0.00%\nvkQueueSubmit failed -4\n10.00%\r\nvkQueueSubmit failed -4\nvkWaitForFences failed -4\n";
  for (const std::size_t step : {1u, 3u, 7u, 1000u}) {
    OutputMonitor m;
    for (std::size_t at = 0; at < text.size(); at += step) m.Feed(std::string_view(text).substr(at, step));
    CHECK_EQ(m.Failures(), 3);
  }
  OutputMonitor m;
  CHECK_EQ(m.Feed("vkQueueSubmit failed -4"), 1);  // no line end yet: seen at once, counted once
  CHECK_EQ(m.Feed("\n"), 0);
  CHECK_EQ(m.Failures(), 1);
}

TEST(monitor_memory_is_bounded) {
  OutputMonitor m;
  const std::string chunk(4096, 'x');
  for (int i = 0; i < 2000; ++i) m.Feed(chunk);  // 8 MB without a line end
  CHECK(m.Tail().size() <= OutputMonitor::kTailBytes);
  m.Feed("\nvkQueueSubmit failed -4\n");
  CHECK_EQ(m.Failures(), 1);
  CHECK(m.Tail().size() <= OutputMonitor::kTailBytes);
  m.Reset();
  CHECK_EQ(m.Failures(), 0);
}

TEST(retry_ladder_degrades_step_by_step) {
  const RetryRung r1 = PlanRetry(1, 200), r2 = PlanRetry(2, 200), r3 = PlanRetry(3, 200);
  CHECK(r1.valid && r2.valid && r3.valid);
  CHECK(r1.jLoad == 1 && r1.jProc == 1 && r1.jSave == 1 && r1.chunk == 200 && r1.sleepMs == 0);  // -j 1:1:1, same batch
  CHECK(r2.jProc == 1 && r2.chunk == 100);                                                          // half the batch
  CHECK(r3.jProc == 1 && r3.chunk == 1 && r3.sleepMs == 500);                                       // per file, pause between GPU re-inits
  CHECK_EQ(PlanRetry(2, 5).chunk, static_cast<std::size_t>(3));                                     // rounds up: never 0
  CHECK_EQ(PlanRetry(2, 1).chunk, static_cast<std::size_t>(1));
  CHECK(!PlanRetry(0, 10).valid);
  CHECK(!PlanRetry(kMaxRungs + 1, 10).valid);  // max 3 retries
  CHECK(!PlanRetry(1, 0).valid);               // nothing left: no process
  for (std::size_t n = 1; n < 300; ++n)
    for (int rung = 1; rung <= kMaxRungs; ++rung) CHECK(PlanRetry(rung, n).chunk >= 1 && PlanRetry(rung, n).chunk <= n);
}

TEST(output_check_accepts_only_the_expected_png) {
  const fs::path dir = Scratch();
  WriteFakePng(dir / "ok.png", 128, 64);
  CHECK(CheckOutputFile(dir / "ok.png", 32, 16, 4) == OutputCheck::Ok);
  CHECK(CheckOutputFile(dir / "ok.png", 32, 32, 4) == OutputCheck::WrongSize);
  CHECK(CheckOutputFile(dir / "nothing.png", 32, 16, 4) == OutputCheck::Missing);
  { std::FILE* f = _wfopen((dir / "zero.png").c_str(), L"wb"); if (f) std::fclose(f); }
  CHECK(CheckOutputFile(dir / "zero.png", 32, 16, 4) == OutputCheck::Empty);
  { std::FILE* f = _wfopen((dir / "junk.png").c_str(), L"wb"); if (f) { const char junk[64] = "not a png at all, only junk bytes......................."; std::fwrite(junk, 1, sizeof junk, f); std::fclose(f); } }
  CHECK(CheckOutputFile(dir / "junk.png", 32, 16, 4) == OutputCheck::Unreadable);
  { std::FILE* f = _wfopen((dir / "short.png").c_str(), L"wb"); if (f) { std::fwrite("\x89PNG", 1, 4, f); std::fclose(f); } }
  CHECK(CheckOutputFile(dir / "short.png", 32, 16, 4) == OutputCheck::Unreadable);
  std::error_code ec;
  fs::remove_all(dir, ec);
}

MINITEST_MAIN()
