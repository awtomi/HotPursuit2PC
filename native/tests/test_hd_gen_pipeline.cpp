// The double-buffered batch pipeline of hp2-texup (hd_gen_pipeline.h) with a fake GPU stage (no tool, no GPU, no files): the overlapped
// run must give the same final result for every texture as the sequential reference, retries and failures included.
#include "hd_gen_pipeline.h"
#include "hd_gen_stream.h"
#include "minitest.h"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <memory>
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
  // streaming: result "files" appear one by one (avail[k] = the file of k is complete); judge() must never see an unpublished one while
  // the tool runs; `perItemMs` = time the fake tool takes for each item
  std::unique_ptr<std::atomic<char>[]> avail;
  std::atomic<int> early{0}, runsStarted{0}, judgedWhileRunning{0};
  int perItemMs = 0;
  std::vector<std::size_t> judgeOrder;  // (under orderMutex) the order in which items were judged
  std::mutex orderMutex;

  // texture k: the main device gives garbage for k % 7 == 3 (rejected), nothing for k % 11 == 5 (missing); the retry device is right
  // except for k % 21 == 3 (rejected again -> Lanczos)
  static int Plain(std::size_t k) { return static_cast<int>(1000 + k); }
  static int Model(std::size_t k) { return static_cast<int>(5000 + 3 * k); }

  hw::PipelineHooks Hooks(bool overlap, unsigned threads, bool retryOk, bool stream = false) {
    value.assign(n, 0);
    result.assign(n, 0);
    times.assign(n, 0);
    avail.reset(new std::atomic<char>[n]);
    for (std::size_t k = 0; k < n; ++k) avail[k] = 0;
    mainBatch = 0;
    overlapped = 0;
    early = runsStarted = judgedWhileRunning = 0;
    judgeOrder.clear();
    hw::PipelineHooks h;
    h.overlap = overlap;
    h.cpuThreads = threads;
    h.retryRejected = retryOk;
    h.retryBatch = 5;
    h.pollMs = 0;  // (a yield: the tests do not wait for timer ticks)
    if (stream) {
      h.begin = [this](const std::vector<std::size_t>& ids, bool) {
        for (const std::size_t k : ids) avail[k] = 0;  // (a new run writes new files)
      };
      h.listReady = [this](const std::vector<std::size_t>& pending, bool, std::vector<char>& ready) {
        for (std::size_t i = 0; i < pending.size(); ++i) ready[i] = avail[pending[i]].load();
      };
    }
    h.gpu = [this](const std::vector<std::size_t>& ids, bool retry) {
      gpuBusy = true;
      ++runsStarted;
      if (sleepy) std::this_thread::sleep_for(std::chrono::milliseconds(4));
      hw::GpuRun r = hw::GpuRun::Ok;
      if (!retry) {
        const int b = mainBatch++;
        if (b == failAtBatch) r = hw::GpuRun::Failed;
        if (b == stallAtBatch) r = hw::GpuRun::Stalled;
      }
      // (a failed or stalled run still wrote part of the batch: its first half)
      for (std::size_t i = 0; i < ids.size(); ++i) {
        const std::size_t k = ids[i];
        if (r != hw::GpuRun::Ok && i >= ids.size() / 2) continue;
        if (perItemMs) std::this_thread::sleep_for(std::chrono::milliseconds(perItemMs));
        value[k] = retry ? (k % 21 == 3 ? -1 : Model(k)) : k % 11 == 5 ? 0 : k % 7 == 3 ? -1 : Model(k);
        if (value[k] != 0) avail[k] = 1;  // (published once complete)
      }
      gpuBusy = false;
      return r;
    };
    h.judge = [this](std::size_t k, bool) {
      if (gpuBusy) ++overlapped;
      if (gpuBusy && avail[k] == 0) ++early;  // (only meaningful in the streaming tests: reading a file the tool has not finished)
      if (gpuBusy && avail[k] != 0) ++judgedWhileRunning;
      {
        std::lock_guard<std::mutex> lock(orderMutex);
        judgeOrder.push_back(k);
      }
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

// v0.5.4 "auto" probe: with retryMissing a failed/stalled native run is redone on the Safe device (the retry pass): nothing falls back
TEST(auto_probe_fallback_redoes_a_failed_or_stalled_native_run_on_the_safe_device) {
  for (const int mode : {0, 1})
    for (const bool stream : {false, true}) {
      Fake a;
      a.n = 50;
      (mode ? a.stallAtBatch : a.failAtBatch) = 2;
      hw::PipelineHooks h = a.Hooks(true, 4, true, stream);
      h.retryMissing = true;
      const hw::PipelineStats s = hw::RunBatchPipeline(a.n, Plan(a.n, 6), h);
      CHECK(mode ? s.stalled : s.toolFailed);
      for (std::size_t k = 0; k < a.n; ++k) CHECK_EQ(a.times[k], 1);
      int bad = 0;  // only what the Safe device itself gets wrong (k % 21 == 3) is left to Lanczos
      for (std::size_t k = 0; k < a.n; ++k) bad += k % 21 == 3 ? 1 : 0;
      CHECK_EQ(s.fellBack, bad);
      CHECK_EQ(s.upscaled, 50 - bad);
      CHECK(s.retried > 0);
    }
  // an explicit device choice (retryMissing off): the old behaviour, the rest is Lanczos
  Fake e;
  e.n = 50;
  e.failAtBatch = 2;
  const hw::PipelineStats se = hw::RunBatchPipeline(e.n, Plan(e.n, 6), e.Hooks(true, 4, true));
  CHECK(se.fellBack > 4);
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

// ---- streaming (v0.5.3): ONE tool run per group, results consumed as their files complete ----

TEST(streaming_gives_the_sequential_results_for_every_run_size) {
  for (const std::size_t n : {1u, 10u, 77u, 200u})
    for (const std::size_t per : {1u, 7u, 64u, 4096u}) {
      Fake ref;
      ref.n = n;
      const hw::PipelineStats rs = hw::RunBatchPipeline(n, Plan(n, per), ref.Hooks(false, 1, true));
      for (const unsigned threads : {1u, 4u, 9u}) {
        Fake f;
        f.n = n;
        f.sleepy = n == 10;
        const hw::PipelineStats ps = hw::RunBatchPipeline(n, Plan(n, per), f.Hooks(true, threads, true, true));
        CHECK(f.result == ref.result);  // hash-equal, texture by texture
        CHECK_EQ(ps.upscaled, rs.upscaled);
        CHECK_EQ(ps.fellBack, rs.fellBack);
        CHECK_EQ(ps.rejected, rs.rejected);
        CHECK_EQ(ps.retried, rs.retried);
        CHECK_EQ(ps.runs, rs.runs);
        CHECK_EQ(ps.runs, f.runsStarted.load());
        CHECK_EQ(f.early.load(), 0);  // no result was judged before its file was complete
        for (std::size_t k = 0; k < n; ++k) CHECK_EQ(f.times[k], 1);
      }
      // one tool run per group of the main pass (plus the retry groups of 5)
      const std::size_t groups = Plan(n, per).size(), retried = static_cast<std::size_t>(rs.retried);
      CHECK_EQ(static_cast<std::size_t>(rs.runs), groups + (retried + 4) / 5);
    }
}

TEST(streaming_consumes_results_one_by_one_while_the_tool_runs) {
  Fake f;
  f.n = 60;
  f.perItemMs = 2;  // the results appear one after another
  const hw::PipelineStats s = hw::RunBatchPipeline(f.n, Plan(f.n, 60), f.Hooks(true, 3, true, true));
  CHECK_EQ(f.early.load(), 0);
  CHECK(f.judgedWhileRunning.load() >= 20);  // most of the single run was judged while the tool still worked
  CHECK_EQ(s.runs, 1 + (s.retried + 4) / 5);
  // they were taken roughly in the order they appeared (first ones first), not all at the end
  CHECK(f.judgeOrder.size() >= 60);
  std::size_t inOrderPrefix = 0;
  for (std::size_t i = 0; i < 10 && i < f.judgeOrder.size(); ++i) inOrderPrefix += f.judgeOrder[i] < 30 ? 1 : 0;
  CHECK(inOrderPrefix >= 8);
  for (std::size_t k = 0; k < f.n; ++k) CHECK_EQ(f.times[k], 1);
}

TEST(streaming_failed_or_stalled_run_matches_the_sequential_reference) {
  for (const int mode : {0, 1})
    for (const std::size_t per : {6u, 25u, 50u}) {
      Fake a, b;
      a.n = b.n = 50;
      const int at = per == 6 ? 2 : 0;
      (mode ? a.stallAtBatch : a.failAtBatch) = at;
      (mode ? b.stallAtBatch : b.failAtBatch) = at;
      const hw::PipelineStats sa = hw::RunBatchPipeline(a.n, Plan(a.n, per), a.Hooks(true, 4, true, true));
      const hw::PipelineStats sb = hw::RunBatchPipeline(b.n, Plan(b.n, per), b.Hooks(false, 1, true));
      CHECK(a.result == b.result);
      CHECK(mode ? sa.stalled : sa.toolFailed);
      CHECK_EQ(sa.upscaled, sb.upscaled);
      CHECK_EQ(sa.fellBack, sb.fellBack);
      CHECK_EQ(sa.runs, sb.runs);
      CHECK_EQ(a.early.load(), 0);
      CHECK(sa.fellBack > 0);
      for (std::size_t k = 0; k < a.n; ++k) CHECK_EQ(a.times[k], 1);
    }
}

TEST(streaming_without_a_retry_device_and_with_ahead_written_inputs) {
  Fake ref;
  ref.n = 300;
  hw::RunBatchPipeline(ref.n, Plan(ref.n, 9), ref.Hooks(false, 1, false));
  for (const std::size_t per : {1u, 40u, 120u, 300u}) {
    Fake f;
    f.n = 300;
    hw::PipelineHooks h = f.Hooks(true, 4, false, true);
    std::mutex mx;
    std::set<std::size_t> prepared;
    int bad = 0;
    const auto gpu = h.gpu;
    h.prepare = [&](const std::vector<std::size_t>& ids, bool) {
      std::lock_guard<std::mutex> lock(mx);
      prepared.insert(ids.front());
    };
    h.gpu = [&](const std::vector<std::size_t>& ids, bool retry) {
      {
        std::lock_guard<std::mutex> lock(mx);
        if (!prepared.count(ids.front())) ++bad;  // the inputs of a run exist before its tool starts
        prepared.erase(ids.front());
      }
      return gpu(ids, retry);
    };
    const hw::PipelineStats ps = hw::RunBatchPipeline(f.n, Plan(f.n, per), h);
    CHECK_EQ(bad, 0);
    CHECK(prepared.empty());
    CHECK(f.result == ref.result);
    CHECK_EQ(ps.retried, 0);
    CHECK_EQ(static_cast<std::size_t>(ps.runs), Plan(f.n, per).size());
    for (std::size_t k = 0; k < f.n; ++k) CHECK_EQ(f.times[k], 1);
  }
}

TEST(a_result_file_still_held_by_the_writer_or_cut_short_is_not_complete) {
  namespace fs = std::filesystem;
  const fs::path p = fs::current_path() / L"hd_stream_test_result.png";
  // a minimal "PNG": signature, IHDR-sized filler, then IEND
  std::vector<unsigned char> full(8 + 25, 0x11);
  const unsigned char iend[12] = {0, 0, 0, 0, 'I', 'E', 'N', 'D', 0xAE, 0x42, 0x60, 0x82};
  full.insert(full.end(), iend, iend + 12);
  CHECK(hw::PngTailIsIend(iend));
  CHECK(!hw::PngTailIsIend(full.data()));
  {  // cut short: no IEND yet
    std::FILE* f = _wfopen(p.c_str(), L"wb");
    CHECK(f != nullptr);
    std::fwrite(full.data(), 1, full.size() - 5, f);
    std::fclose(f);
    CHECK(!hw::PngFileComplete(p.c_str()));
  }
  {  // complete bytes, but the writer still has the file open
    std::FILE* f = _wfopen(p.c_str(), L"wb");
    CHECK(f != nullptr);
    std::fwrite(full.data(), 1, full.size(), f);
    std::fflush(f);
    CHECK(!hw::PngFileComplete(p.c_str()));
    std::fclose(f);
    CHECK(hw::PngFileComplete(p.c_str()));  // closed: complete
  }
  CHECK(!hw::PngFileComplete((p.wstring() + L".missing").c_str()));
  std::error_code ec;
  fs::rename(p, fs::current_path() / L"hd_stream_test_result.png.old", ec);  // (no deletion: renamed, and overwritten by the next run)
}

MINITEST_MAIN()
