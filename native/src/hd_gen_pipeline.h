// The batch pipeline of hp2-texup's Real-ESRGAN step: the GPU stage (the tool, one process per batch) of batch N+1 runs while the
// CPU stage of batch N (quality judgment, colour restore under alpha, PNG encoding) runs on the worker threads. Pure logic with
// injected stages (no tool, no files): the tests plug a fake GPU stage in and compare overlapped and sequential runs.
//
// Determinism: a texture's result is decided by its own pixels and the tool's output for it only, and it is written under its own
// name, so the overlap, the thread count and the batch sizes change the time, never the bytes. The order in which rejected textures
// are retried is the order of the items (independent of the scheduling).
#pragma once
#include <algorithm>
#include <atomic>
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
  unsigned cpuThreads = 1;
  bool overlap = true;       // false: the sequential reference (GPU, then CPU, batch by batch)
  bool retryRejected = true; // a second pass on the Safe device for the rejected results
  std::size_t retryBatch = esrgan::kRetryBatch;
};

struct PipelineStats {
  int upscaled = 0, fellBack = 0, rejected = 0, retried = 0;
  bool stalled = false, toolFailed = false;
};

// `batches`: ranges of item indices (consecutive items, PlanBatches); every item in [0, n) must be in exactly one.
inline PipelineStats RunBatchPipeline(std::size_t n, const std::vector<std::pair<std::size_t, std::size_t>>& batches, const PipelineHooks& h) {
  PipelineStats st;
  std::vector<unsigned char> done(n, 0);
  std::atomic<int> upscaled{0}, fellBack{0}, rejectedCount{0};
  const auto cpuStage = [&](const std::vector<std::size_t>& ids, bool ran, bool retry, std::vector<std::size_t>& rejected) {
    std::vector<Verdict> v(ids.size(), Verdict::Missing);
    ParallelForIndex(ids.size(), h.cpuThreads, [&](std::size_t i) {
      if (ran) v[i] = h.judge(ids[i], retry);
      if (!retry && v[i] == Verdict::Rejected) rejectedCount.fetch_add(1);
      // final now: a good result, a missing one (Lanczos), or any verdict of a pass that has no retry after it
      if (v[i] == Verdict::Ok || v[i] == Verdict::Missing || retry || !h.retryRejected) {
        h.finish(ids[i], v[i]);
        done[ids[i]] = 1;
        (v[i] == Verdict::Ok ? upscaled : fellBack).fetch_add(1);
      }
    });
    for (std::size_t i = 0; i < ids.size(); ++i)
      if (!done[ids[i]] && v[i] == Verdict::Rejected) rejected.push_back(ids[i]);
  };
  // one pass over `groups` of item ids; the rejected ones come back in item order
  const auto pass = [&](const std::vector<std::vector<std::size_t>>& groups, bool retry) {
    std::vector<std::vector<std::size_t>> rejectedOf(groups.size());
    std::thread worker, prep;
    bool dead = false, preparedAhead = false;
    for (std::size_t b = 0; b < groups.size(); ++b) {
      bool ran = !dead;
      if (ran) {
        if (h.prepare && !preparedAhead) h.prepare(groups[b], retry);
        preparedAhead = false;
        if (h.prepare && b + 1 < groups.size() && h.overlap) prep = std::thread([&, b] { h.prepare(groups[b + 1], retry); });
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
  if (!pending.empty() && h.retryRejected && !st.stalled) {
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
