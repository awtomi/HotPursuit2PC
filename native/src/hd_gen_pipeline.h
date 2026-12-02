// The pipeline of hp2-texup's Real-ESRGAN step. Streaming mode (hooks.listReady, v0.5.3): ONE tool process per group ("run", up to
// thousands of textures) and the CPU stage (quality judgment, colour restore under alpha, PNG encoding) consumes each result as soon as
// its file is complete, while the next run's inputs are written ahead. Without listReady (older mode): one process per batch, the GPU
// stage of batch N+1 runs while the CPU stage of batch N runs on the worker threads. Pure logic with
// injected stages (no tool, no files): the tests plug a fake GPU stage in and compare overlapped and sequential runs.
//
// Determinism: a texture's result is decided by its own pixels and the tool's output for it only, and it is written under its own
// name, so the overlap, the thread count and the batch sizes change the time, never the bytes. The order in which rejected textures
// are retried is the order of the items (independent of the scheduling).
#pragma once
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <functional>
#include <thread>
#include <utility>
#include <vector>

#include "esrgan_policy.h"
#include "hd_gen_usage.h"

namespace hw {

enum class Verdict { Ok, Missing, Rejected };
enum class GpuRun { Ok, Failed, Stalled };  // Failed: non-zero exit (later batches are not run); Stalled: also no retry pass

struct PipelineHooks {
  // GPU stage: runs the tool on the items `ids` (retry: on the Safe device). Thread: the caller's.
  std::function<GpuRun(const std::vector<std::size_t>& ids, bool retry)> gpu;
  // Optional input stage: prepares the inputs of a group (writes the files). Called for group N+1 on a helper thread while the GPU stage
  // of group N runs (never for a group after a dead tool is known), and inline for the first group of a pass; always finished before
  // gpu() gets that group. At most one group is prepared ahead (double buffering).
  std::function<void(const std::vector<std::size_t>& ids, bool retry)> prepare;
  // CPU stage: judges item k's tool result (called on the worker threads; k's own state only).
  std::function<Verdict(std::size_t k, bool retry)> judge;
  // CPU stage: item k is final: Ok = the model's result, otherwise the Lanczos fallback. Called once per item, on a worker thread.
  std::function<void(std::size_t k, Verdict v)> finish;
  // Optional (streaming): called on the caller's thread before a group's input is prepared and its tool run starts (sets the result paths).
  std::function<void(const std::vector<std::size_t>& ids, bool retry)> begin;
  // Optional (streaming): while a group's tool run executes, marks which of the `pending` items have a COMPLETE result file now
  // (ready[i] = 1; never a partially written one). The pipeline judges those at once, on the worker threads, while the same single tool
  // process keeps working on the rest; after the run ends every remaining item is judged as it is (a missing file = Missing).
  // Without it, or with overlap = false, a group is judged after its run (the older batch-by-batch behaviour).
  std::function<void(const std::vector<std::size_t>& pending, bool retry, std::vector<char>& ready)> listReady;
  unsigned cpuThreads = 1;
  unsigned pollMs = 100;      // streaming: pause between two looks at the result folder when nothing was ready
  unsigned chunkPauseMs = 0;  // streaming: pause after each consumed chunk of results (Background: lets the machine breathe)
  bool overlap = true;       // false: the sequential reference (GPU, then CPU, batch by batch)
  bool retryRejected = true; // a second pass on the Safe device for the rejected results
  bool retryMissing = false; // "auto" probe: results the main pass did not produce (tool failed/stalled/crashed) are retried too
  std::size_t retryBatch = esrgan::kRetryBatch;
};

struct PipelineStats {
  int upscaled = 0, fellBack = 0, rejected = 0, retried = 0;
  int runs = 0;  // tool runs (gpu() calls), main pass and retry pass
  bool stalled = false, toolFailed = false;
};

// `batches`: ranges of item indices (consecutive items, PlanBatches); every item in [0, n) must be in exactly one.
inline PipelineStats RunBatchPipeline(std::size_t n, const std::vector<std::pair<std::size_t, std::size_t>>& batches, const PipelineHooks& h) {
  PipelineStats st;
  std::vector<unsigned char> done(n, 0);
  std::atomic<int> upscaled{0}, fellBack{0}, rejectedCount{0};
  // one item of a group: judge it (when its tool run happened) and finish it when its verdict is final
  const auto handle = [&](const std::vector<std::size_t>& ids, std::vector<Verdict>& v, std::size_t i, bool ran, bool retry) {
    if (ran) v[i] = h.judge(ids[i], retry);
    if (!retry && v[i] == Verdict::Rejected) rejectedCount.fetch_add(1);
    // final now: a good result, a missing one (Lanczos), or any verdict of a pass that has no retry after it
    if (v[i] == Verdict::Ok || (v[i] == Verdict::Missing && !(h.retryMissing && h.retryRejected && !retry)) || retry || !h.retryRejected) {
      h.finish(ids[i], v[i]);
      done[ids[i]] = 1;
      (v[i] == Verdict::Ok ? upscaled : fellBack).fetch_add(1);
    }
  };
  const auto collectRejected = [&](const std::vector<std::size_t>& ids, const std::vector<Verdict>& v, std::vector<std::size_t>& rejected) {
    for (std::size_t i = 0; i < ids.size(); ++i)
      if (!done[ids[i]] && (v[i] == Verdict::Rejected || v[i] == Verdict::Missing)) rejected.push_back(ids[i]);
  };
  const auto cpuStage = [&](const std::vector<std::size_t>& ids, bool ran, bool retry, std::vector<std::size_t>& rejected) {
    std::vector<Verdict> v(ids.size(), Verdict::Missing);
    ParallelForIndex(ids.size(), h.cpuThreads, [&](std::size_t i) { handle(ids, v, i, ran, retry); });
    collectRejected(ids, v, rejected);
  };
  const bool streaming = h.overlap && static_cast<bool>(h.listReady);
  // one pass over `groups` of item ids; the rejected ones come back in item order
  const auto pass = [&](const std::vector<std::vector<std::size_t>>& groups, bool retry) {
    std::vector<std::vector<std::size_t>> rejectedOf(groups.size());
    std::thread worker, prep;
    bool dead = false, preparedAhead = false;
    for (std::size_t b = 0; b < groups.size(); ++b) {
      bool ran = !dead;
      if (ran && streaming) {
        // ONE tool run for the whole group on a helper thread; this thread consumes the results as they appear
        const std::vector<std::size_t>& ids = groups[b];
        if (h.begin) h.begin(ids, retry);
        if (h.prepare && !preparedAhead) h.prepare(ids, retry);
        preparedAhead = false;
        std::atomic<bool> gpuDone{false};
        GpuRun r = GpuRun::Ok;
        ++st.runs;
        std::thread tool([&] {
          r = h.gpu(ids, retry);
          gpuDone = true;
        });
        if (h.prepare && b + 1 < groups.size()) prep = std::thread([&, b] { h.prepare(groups[b + 1], retry); });
        std::vector<Verdict> v(ids.size(), Verdict::Missing);
        std::vector<std::size_t> pend(ids.size());
        for (std::size_t i = 0; i < pend.size(); ++i) pend[i] = i;
        while (!pend.empty()) {
          const bool over = gpuDone.load();  // (read first: what is complete after this is judged as it is)
          std::vector<std::size_t> take, keep;
          if (over) {
            take = std::move(pend);
            pend.clear();
          } else {
            std::vector<std::size_t> pendIds(pend.size());
            for (std::size_t i = 0; i < pend.size(); ++i) pendIds[i] = ids[pend[i]];
            std::vector<char> ready(pend.size(), 0);
            h.listReady(pendIds, retry, ready);
            for (std::size_t i = 0; i < pend.size(); ++i) (ready[i] ? take : keep).push_back(pend[i]);
            pend = std::move(keep);
          }
          if (!take.empty()) {
            ParallelForIndex(take.size(), h.cpuThreads, [&](std::size_t j) { handle(ids, v, take[j], true, retry); });
            if (h.chunkPauseMs && !pend.empty()) std::this_thread::sleep_for(std::chrono::milliseconds(h.chunkPauseMs));
          } else if (!pend.empty()) {
            if (h.pollMs) std::this_thread::sleep_for(std::chrono::milliseconds(h.pollMs));
            else std::this_thread::yield();
          }
        }
        tool.join();
        if (prep.joinable()) prep.join(), preparedAhead = true;
        if (r == GpuRun::Stalled) st.stalled = dead = true;
        else if (r == GpuRun::Failed && !retry) st.toolFailed = dead = true;
        collectRejected(ids, v, rejectedOf[b]);
        continue;
      }
      if (ran) {
        if (h.begin) h.begin(groups[b], retry);
        if (h.prepare && !preparedAhead) h.prepare(groups[b], retry);
        preparedAhead = false;
        if (h.prepare && b + 1 < groups.size() && h.overlap) prep = std::thread([&, b] { h.prepare(groups[b + 1], retry); });
        ++st.runs;
        const GpuRun r = h.gpu(groups[b], retry);
        if (prep.joinable()) prep.join(), preparedAhead = true;
        if (r == GpuRun::Stalled) st.stalled = dead = true;
        else if (r == GpuRun::Failed && !retry) st.toolFailed = dead = true;
      }
      if (worker.joinable()) worker.join();  // (one CPU stage in flight: double buffering)
      if (h.overlap) worker = std::thread([&, b, ran] { cpuStage(groups[b], ran, retry, rejectedOf[b]); });
      else cpuStage(groups[b], ran, retry, rejectedOf[b]);
    }
    if (worker.joinable()) worker.join();
    std::vector<std::size_t> all;
    for (const auto& r : rejectedOf) all.insert(all.end(), r.begin(), r.end());
    return all;
  };
  std::vector<std::vector<std::size_t>> mainGroups;
  for (const auto& [first, last] : batches) {
    std::vector<std::size_t> ids;
    for (std::size_t k = first; k < last; ++k) ids.push_back(k);
    mainGroups.push_back(std::move(ids));
  }
  // Rejected results are deferred while a retry can follow (the stall is only known on the caller's thread); what no retry
  // pass takes is finished with the Lanczos fallback below.
  const std::vector<std::size_t> pending = pass(mainGroups, false);
  if (!pending.empty() && h.retryRejected && (!st.stalled || h.retryMissing)) {
    std::vector<std::vector<std::size_t>> groups;
    for (const auto& [b, e] : esrgan::Batches(pending.size(), h.retryBatch)) groups.emplace_back(pending.begin() + static_cast<std::ptrdiff_t>(b), pending.begin() + static_cast<std::ptrdiff_t>(e));
    st.retried = static_cast<int>(pending.size());
    pass(groups, true);
  }
  for (const std::size_t k : pending)  // (no retry possible: the rejected result is replaced by Lanczos)
    if (!done[k]) {
      h.finish(k, Verdict::Rejected);
      done[k] = 1;
      fellBack.fetch_add(1);
    }
  for (std::size_t k = 0; k < n; ++k)  // (never reached by any batch)
    if (!done[k]) {
      h.finish(k, Verdict::Missing);
      done[k] = 1;
      fellBack.fetch_add(1);
    }
  st.rejected = rejectedCount.load();
  st.upscaled = upscaled.load();
  st.fellBack = fellBack.load();
  return st;
}

}  // namespace hw
