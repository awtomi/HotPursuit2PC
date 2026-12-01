// Hardware usage presets of the HD texture generation (hp2-texup, launcher "Hardware Usage"). Pure functions, no system calls:
// the callers read the hardware (hwinfo.h cores, Vulkan device memory) and pass the numbers in; tests hold the rules.
#pragma once
#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cwchar>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace hw {

enum class GenUsage { Maximum, High, Balanced, Moderate, Low, Background };
constexpr int kGenUsageCount = 6;
constexpr GenUsage kDefaultGenUsage = GenUsage::Balanced;

// Windows priority classes (the values of NORMAL_PRIORITY_CLASS etc., so this header needs no windows.h).
constexpr unsigned kPriorityNormal = 0x00000020, kPriorityBelowNormal = 0x00004000, kPriorityIdle = 0x00000040;

struct GenPreset {
  unsigned threads;        // CPU worker threads of the parallel stages (never 0, never above the LOGICAL cpu count)
  unsigned vramBudgetMb;   // video memory one Real-ESRGAN batch may take
  int jLoad, jProc, jSave; // realesrgan-ncnn-vulkan -j load:proc:save
  int tile;                // realesrgan-ncnn-vulkan -t: ALWAYS 0 (automatic), an explicit tile changes the output (ADR 0033)
  unsigned priorityClass;  // kPriority*
  unsigned batchPauseMs;   // pause between two Real-ESRGAN batches (only Background: lets the machine breathe)
  bool backgroundIo;       // process background mode: low I/O and memory priority too (only Background)
};

constexpr std::size_t kMaxBatchItems = 1024;          // textures per Real-ESRGAN batch at the full budget (many tiny textures: the tool's per-run cost)
constexpr std::uint64_t kMaxBatchPixels = 16000000;   // input pixels per batch at the full budget
constexpr unsigned kFullBatchBudgetMb = 4096;         // a video memory budget of this size or more gets the full caps; less scales linearly

// The caps follow the preset's video memory budget: lower presets get proportionally smaller batches (never below 1/16 of the caps).
inline std::uint64_t BatchScaleMilli(unsigned budgetMb) {
  return std::clamp<std::uint64_t>(static_cast<std::uint64_t>(budgetMb) * 1000 / kFullBatchBudgetMb, 63, 1000);  // (floor: about 1/16)
}
inline std::size_t MaxBatchItemsFor(unsigned budgetMb) { return std::max<std::size_t>(1, kMaxBatchItems * BatchScaleMilli(budgetMb) / 1000); }
inline std::uint64_t MaxBatchPixelsFor(unsigned budgetMb) { return std::max<std::uint64_t>(1, kMaxBatchPixels * BatchScaleMilli(budgetMb) / 1000); }

// v0.5.3: ONE tool process per "run" over a whole input folder (the tool lists it once and works through it image by image, so its
// video memory does not grow with the number of images): a run is capped only by sanity limits for the disk and the RAM the tool's
// loader queue may take, scaled down like the batches for the small presets.
constexpr std::size_t kMaxRunItems = 4096;
constexpr std::uint64_t kMaxRunPixels = 256000000;  // input pixels per run at the full budget
constexpr std::uint64_t kRunPixelRamDivisor = 48;   // and never more than RAM / 48 input pixels (the loader holds ~12 bytes per pixel, 4x safety)
inline std::size_t MaxRunItemsFor(unsigned budgetMb) { return std::max<std::size_t>(1, kMaxRunItems * BatchScaleMilli(budgetMb) / 1000); }
inline std::uint64_t MaxRunPixelsFor(unsigned budgetMb, std::uint64_t ramBytes = 0) {
  std::uint64_t px = std::max<std::uint64_t>(1, kMaxRunPixels * BatchScaleMilli(budgetMb) / 1000);
  if (ramBytes) px = std::min(px, std::max<std::uint64_t>(1, ramBytes / kRunPixelRamDivisor));
  return px;
}

inline const wchar_t* GenUsageKey(GenUsage u) {
  static const wchar_t* const k[] = {L"maximum", L"high", L"balanced", L"moderate", L"low", L"background"};
  return k[static_cast<int>(u)];
}
// The ini / command line key; anything unknown is the default (balanced).
inline GenUsage ParseGenUsage(const wchar_t* s) {
  if (s)
    for (int i = 0; i < kGenUsageCount; ++i)
      if (std::wcscmp(s, GenUsageKey(static_cast<GenUsage>(i))) == 0) return static_cast<GenUsage>(i);
  return kDefaultGenUsage;
}
// Strict form: false for null, empty or unknown keys (the caller reports it, never a silent Balanced).
inline bool TryParseGenUsage(const wchar_t* s, GenUsage& out) {
  if (s)
    for (int i = 0; i < kGenUsageCount; ++i)
      if (std::wcscmp(s, GenUsageKey(static_cast<GenUsage>(i))) == 0) {
        out = static_cast<GenUsage>(i);
        return true;
      }
  return false;
}

constexpr unsigned kUnknownVramMb = 2048;  // the video memory is not known: assume a modest card
constexpr unsigned kBackgroundBatchPauseMs = 250;

// `cores` = LOGICAL processors (hardware threads), e.g. 16: Maximum 14, High 12, Balanced 9, Moderate 7, Low 4, Background 2.
// cores 0 (unknown) counts as 1; vramMb 0 (unknown) as kUnknownVramMb.
inline GenPreset GenPresetFor(GenUsage u, unsigned cores, std::uint64_t vramMb) {
  if (cores == 0) cores = 1;
  if (vramMb == 0) vramMb = kUnknownVramMb;
  const auto share = [&](unsigned pct) { return std::max(1u, cores * pct / 100); };
  // The GPU budget: what is left of the card after 1 GiB for Windows and the desktop (at least 256 MiB, never above the card), and a
  // share of that for the lighter presets.
  const std::uint64_t spare = vramMb > 1024 ? vramMb - 1024 : 0;
  const auto budget = [&](unsigned pct) {
    const std::uint64_t b = std::max<std::uint64_t>(256, spare * pct / 100);
    return static_cast<unsigned>(std::min<std::uint64_t>(b, vramMb));
  };
  switch (u) {
    case GenUsage::Maximum: {
      const unsigned t = cores >= 6 ? std::min(cores * 90 / 100, cores - 2) : cores >= 2 ? cores - 1 : 1;
      return {std::max(1u, t), budget(100), 4, 4, 6, 0, kPriorityNormal, 0, false};
    }
    case GenUsage::High: return {share(75), budget(60), 3, 3, 4, 0, kPriorityNormal, 0, false};
    case GenUsage::Balanced: return {share(60), budget(40), 1, 2, 2, 0, kPriorityNormal, 0, false};
    case GenUsage::Moderate: return {share(45), budget(25), 1, 2, 1, 0, kPriorityBelowNormal, 0, false};
    case GenUsage::Low: return {share(30), budget(15), 1, 1, 1, 0, kPriorityBelowNormal, 0, false};
    default: return {share(15), budget(8), 1, 1, 1, 0, kPriorityIdle, kBackgroundBatchPauseMs, true};
  }
}

// What the launcher puts on hp2-texup's command line for a preset: the key and the effective thread count, explicitly.
inline std::wstring UsageArgs(GenUsage u, unsigned logicalCpus) {
  return std::wstring(L"--usage ") + GenUsageKey(u) + L" --threads " + std::to_wstring(GenPresetFor(u, logicalCpus, 0).threads);
}

// Rough video memory (bytes) the tool takes for one texture at 4x: about 768 bytes per input texel, and with a tile only the tile counts.
inline std::uint64_t ToolEstimateBytes(std::uint32_t w, std::uint32_t h, int tile) {
  std::uint64_t cw = w, ch = h;
  if (tile > 0) cw = std::min<std::uint64_t>(cw, static_cast<std::uint64_t>(tile)), ch = std::min<std::uint64_t>(ch, static_cast<std::uint64_t>(tile));
  return cw * ch * 768;
}
// Consecutive groups [begin, end) of the items whose estimates add up to at most `budgetBytes` and that hold at most `maxItems`
// items (every group holds at least one item).
// `pixels` (optional, same length as `estimates`) = input pixels per item; with `maxPixels` > 0 a group also holds at most that many.
inline std::vector<std::pair<std::size_t, std::size_t>> PlanBatches(const std::vector<std::uint64_t>& estimates, std::uint64_t budgetBytes,
                                                                    std::size_t maxItems = kMaxBatchItems,
                                                                    const std::vector<std::uint64_t>* pixels = nullptr, std::uint64_t maxPixels = 0) {
  std::vector<std::pair<std::size_t, std::size_t>> r;
  std::size_t begin = 0;
  std::uint64_t sum = 0, pxSum = 0;
  if (maxItems == 0) maxItems = 1;
  const bool usePx = pixels && maxPixels > 0 && pixels->size() == estimates.size();
  for (std::size_t i = 0; i < estimates.size(); ++i) {
    const std::uint64_t px = usePx ? (*pixels)[i] : 0;
    if (i > begin && (sum + estimates[i] > budgetBytes || i - begin >= maxItems || (usePx && pxSum + px > maxPixels))) {
      r.emplace_back(begin, i);
      begin = i;
      sum = 0;
      pxSum = 0;
    }
    sum += estimates[i];
    pxSum += px;
  }
  if (begin < estimates.size()) r.emplace_back(begin, estimates.size());
  return r;
}

// How many items of `perItemBytes` may be in flight at once on `threads` workers with `ramBytes` installed (a quarter of the RAM).
inline unsigned StageThreads(unsigned threads, std::uint64_t perItemBytes, std::uint64_t ramBytes) {
  if (threads <= 1 || perItemBytes == 0 || ramBytes == 0) return std::max(1u, threads);
  const std::uint64_t fit = std::max<std::uint64_t>(1, ramBytes / 4 / perItemBytes);
  return static_cast<unsigned>(std::min<std::uint64_t>(threads, fit));
}

// Runs fn(i) for i in [0, n) on up to `threads` workers; results go to slots indexed by i, so the output order never depends on the
// scheduling. threads <= 1: a plain loop on the calling thread (the sequential reference).
template <class F>
void ParallelForIndex(std::size_t n, unsigned threads, F&& fn) {
  if (threads <= 1 || n <= 1) {
    for (std::size_t i = 0; i < n; ++i) fn(i);
    return;
  }
  std::atomic<std::size_t> next{0};
  const auto worker = [&] {
    for (std::size_t i; (i = next.fetch_add(1)) < n;) fn(i);
  };
  std::vector<std::thread> pool;
  const unsigned count = static_cast<unsigned>(std::min<std::size_t>(threads, n));
  for (unsigned t = 1; t < count; ++t) pool.emplace_back(worker);
  worker();
  for (std::thread& t : pool) t.join();
}

}  // namespace hw
