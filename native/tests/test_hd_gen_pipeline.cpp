// The double-buffered batch pipeline of hp2-texup (hd_gen_pipeline.h) with a fake GPU stage (no tool, no GPU, no files): the overlapped
// run must give the same final result for every texture as the sequential reference, retries and failures included.
#include "hd_gen_pipeline.h"
#include "minitest.h"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <mutex>
#include <set>
#include <thread>
#include <vector>

namespace {

struct Fake {
  std::size_t n = 0;
  int failAtBatch = -1;      // main pass: the tool fails (non-zero exit) at this batch and no later batch runs
  int stallAtBatch = -1;     // main pass: the tool stalls at this batch
  bool sleepy = false;       // the stages take time, so that the overlap really happens
  std::vector<int> value;    // what the tool wrote for texture k (0: nothing)
  std::vector<std::uint64_t> result;  // the final "file" of texture k
  std::vector<int> times;    // how many times finish ran for k
  std::atomic<bool> gpuBusy{false};
  std::atomic<int> overlapped{0};
  int mainBatch = 0;

  // texture k: the main device gives garbage for k % 7 == 3 (rejected), nothing for k % 11 == 5 (missing); the retry device is right
  // except for k % 21 == 3 (rejected again -> Lanczos)
  static int Plain(std::size_t k) { return static_cast<int>(1000 + k); }
  static int Model(std::size_t k) { return static_cast<int>(5000 + 3 * k); }

  hw::PipelineHooks Hooks(bool overlap, unsigned threads, bool retryOk) {
    value.assign(n, 0);
    result.assign(n, 0);
    times.assign(n, 0);
    mainBatch = 0;
    overlapped = 0;
    hw::PipelineHooks h;
    h.overlap = overlap;
    h.cpuThreads = threads;
    h.retryRejected = retryOk;
    h.retryBatch = 5;
    h.gpu = [this](const std::vector<std::size_t>& ids, bool retry) {
      gpuBusy = true;
      if (sleepy) std::this_thread::sleep_for(std::chrono::milliseconds(4));
      hw::GpuRun r = hw::GpuRun::Ok;
      if (!retry) {
        const int b = mainBatch++;
        if (b == failAtBatch) r = hw::GpuRun::Failed;
        if (b == stallAtBatch) r = hw::GpuRun::Stalled;
      }
      if (r == hw::GpuRun::Ok || r == hw::GpuRun::Failed)  // (a failed run still wrote part of the batch: its first half)
        for (std::size_t i = 0; i < ids.size(); ++i) {
          const std::size_t k = ids[i];
          if (r == hw::GpuRun::Failed && i >= ids.size() / 2) continue;
          value[k] = retry ? (k % 21 == 3 ? -1 : Model(k)) : k % 11 == 5 ? 0 : k % 7 == 3 ? -1 : Model(k);
        }
      gpuBusy = false;
      return r;
    };
    h.judge = [this](std::size_t k, bool) {
      if (gpuBusy) ++overlapped;
      if (sleepy) std::this_thread::sleep_for(std::chrono::milliseconds(1));
      return value[k] == 0 ? hw::Verdict::Missing : value[k] < 0 ? hw::Verdict::Rejected : hw::Verdict::Ok;
    };
    h.finish = [this](std::size_t k, hw::Verdict v) {
      ++times[k];
      const std::uint64_t used = v == hw::Verdict::Ok ? static_cast<std::uint64_t>(value[k]) : static_cast<std::uint64_t>(Plain(k));
      result[k] = (used * 1000003ull) ^ (static_cast<std::uint64_t>(v) + 17) ^ (static_cast<std::uint64_t>(k) << 40);
    };
    return h;
  }
};

std::vector<std::pair<std::size_t, std::size_t>> Plan(std::size_t n, std::size_t per) {
  std::vector<std::pair<std::size_t, std::size_t>> r;
  for (std::size_t b = 0; b < n; b += per) r.emplace_back(b, std::min(n, b + per));
  return r;
}

}  // namespace

TEST(overlapped_pipeline_gives_the_sequential_results_with_retries) {
  for (const std::size_t n : {1u, 10u, 77u, 200u})
    for (const std::size_t per : {1u, 7u, 64u}) {
      Fake ref;
      ref.n = n;
      const hw::PipelineStats rs = hw::RunBatchPipeline(n, Plan(n, per), ref.Hooks(false, 1, true));
      for (const unsigned threads : {1u, 4u, 9u}) {
        Fake f;
        f.n = n;
        f.sleepy = n == 10 || (n == 77 && per == 7);  // (timed stages only where they are cheap)
        const hw::PipelineStats ps = hw::RunBatchPipeline(n, Plan(n, per), f.Hooks(true, threads, true));
        CHECK(f.result == ref.result);  // hash-equal, texture by texture
        CHECK_EQ(ps.upscaled, rs.upscaled);
        CHECK_EQ(ps.fellBack, rs.fellBack);
        CHECK_EQ(ps.rejected, rs.rejected);
        CHECK_EQ(ps.retried, rs.retried);
        for (std::size_t k = 0; k < n; ++k) CHECK_EQ(f.times[k], 1);  // every texture finished exactly once
      }
      CHECK_EQ(rs.upscaled + rs.fellBack, static_cast<int>(n));
    }
}

TEST(rejected_results_are_retried_and_the_still_bad_ones_fall_back) {
  Fake f;
  f.n = 100;
  const hw::PipelineStats s = hw::RunBatchPipeline(f.n, Plan(f.n, 10), f.Hooks(true, 3, true));
  int rejected = 0, missing = 0, stillBad = 0;
  for (std::size_t k = 0; k < f.n; ++k) {
    if (k % 11 == 5) ++missing;
    else if (k % 7 == 3) ++rejected, stillBad += k % 21 == 3 ? 1 : 0;
  }
  CHECK_EQ(s.rejected, rejected);
  CHECK_EQ(s.retried, rejected);
  CHECK_EQ(s.fellBack, missing + stillBad);
  CHECK_EQ(s.upscaled, 100 - missing - stillBad);
  // a retried texture that came out right uses the model's value, a missing or still bad one the plain enlargement
  CHECK(f.result[10] != 0);  // k = 10: 10 % 7 == 3, 10 % 21 != 3 -> retried and good
  Fake g;
  g.n = 100;
  hw::RunBatchPipeline(g.n, Plan(g.n, 10), g.Hooks(false, 1, true));
  CHECK(f.result == g.result);
}

TEST(without_a_retry_device_the_rejected_ones_use_lanczos_at_once) {
  Fake a, b;
  a.n = b.n = 60;
  const hw::PipelineStats sa = hw::RunBatchPipeline(a.n, Plan(a.n, 8), a.Hooks(true, 4, false));
  const hw::PipelineStats sb = hw::RunBatchPipeline(b.n, Plan(b.n, 8), b.Hooks(false, 1, false));
  CHECK(a.result == b.result);
  CHECK_EQ(sa.retried, 0);
  CHECK_EQ(sa.fellBack, sb.fellBack);
  CHECK_EQ(sa.rejected, sb.rejected);
  for (std::size_t k = 0; k < a.n; ++k) CHECK_EQ(a.times[k], 1);
}

TEST(a_failed_or_stalled_tool_stops_the_batches_and_the_rest_uses_lanczos) {
  for (const int mode : {0, 1}) {
    Fake a, b;
    a.n = b.n = 50;
    (mode ? a.stallAtBatch : a.failAtBatch) = 2;
    (mode ? b.stallAtBatch : b.failAtBatch) = 2;
    const hw::PipelineStats sa = hw::RunBatchPipeline(a.n, Plan(a.n, 6), a.Hooks(true, 4, true));
    const hw::PipelineStats sb = hw::RunBatchPipeline(b.n, Plan(b.n, 6), b.Hooks(false, 1, true));
    CHECK(a.result == b.result);
    CHECK(mode ? sa.stalled : sa.toolFailed);
    CHECK_EQ(sa.upscaled, sb.upscaled);
    CHECK(sa.fellBack > 0);
    for (std::size_t k = 0; k < a.n; ++k) CHECK_EQ(a.times[k], 1);  // nothing is lost, nothing is made twice
    for (std::size_t k = 18; k < a.n; ++k) CHECK(a.value[k] == 0);   // (the batches after the failure never ran)
  }
}

TEST(inputs_are_written_ahead_and_big_batches_keep_the_results) {
  for (const std::size_t per : {1u, 5u, 300u}) {
    Fake ref;
    ref.n = 400;
    const hw::PipelineStats rs = hw::RunBatchPipeline(ref.n, Plan(ref.n, 7), ref.Hooks(false, 1, true));  // small batches, no ahead-writing
    Fake f;
    f.n = 400;
    f.sleepy = per == 5;
    hw::PipelineHooks h = f.Hooks(true, 4, true);
    std::mutex mx;
    std::set<std::size_t> prepared;
    int ahead = 0, bad = 0;
    const auto gpu = h.gpu;
    h.prepare = [&](const std::vector<std::size_t>& ids, bool retry) {
      if (f.sleepy) std::this_thread::sleep_for(std::chrono::milliseconds(2));
      std::lock_guard<std::mutex> lock(mx);
      prepared.insert(ids.front() + (retry ? 1000000 : 0));
    };
    h.gpu = [&](const std::vector<std::size_t>& ids, bool retry) {
      {
        std::lock_guard<std::mutex> lock(mx);
        if (!prepared.count(ids.front() + (retry ? 1000000 : 0))) ++bad;  // every group is prepared before its GPU stage
        if (f.gpuBusy.load() == false && ids.front() != 0) ++ahead;
        prepared.erase(ids.front() + (retry ? 1000000 : 0));
      }
      return gpu(ids, retry);
    };
    const hw::PipelineStats ps = hw::RunBatchPipeline(f.n, Plan(f.n, per), h);
    CHECK_EQ(bad, 0);
    CHECK(prepared.empty());  // nothing prepared and left unused (no failure in this run)
    CHECK(f.result == ref.result);  // bigger batches, retries and ahead-writing: the same bytes per texture
    CHECK_EQ(ps.upscaled, rs.upscaled);
    CHECK_EQ(ps.fellBack, rs.fellBack);
    CHECK_EQ(ps.retried, rs.retried);
    for (std::size_t k = 0; k < f.n; ++k) CHECK_EQ(f.times[k], 1);
    (void)ahead;
  }
}

TEST(the_overlap_really_happens_and_the_sequential_reference_never_overlaps) {
  Fake a, b;
  a.n = b.n = 60;
  a.sleepy = b.sleepy = true;
  hw::RunBatchPipeline(a.n, Plan(a.n, 6), a.Hooks(true, 2, true));
  hw::RunBatchPipeline(b.n, Plan(b.n, 6), b.Hooks(false, 2, true));
  CHECK(a.overlapped.load() > 0);   // the CPU judged batch N while the GPU stage of batch N+1 ran
  CHECK_EQ(b.overlapped.load(), 0);
  CHECK(a.result == b.result);
}

MINITEST_MAIN()
