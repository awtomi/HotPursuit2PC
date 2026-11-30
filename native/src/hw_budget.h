// Budgets and presets derived from the hardware (low-end plan, docs/research/2026-11-29-opus/lowend-plan.md). Pure functions,
// no system calls: the game and the launcher read the hardware (hwinfo.h, DXGI) and pass the numbers in; tests hold the rules.
#pragma once
#include <algorithm>
#include <cstdint>
#include <vector>

namespace hw {

constexpr std::uint64_t kMiB = 1ull << 20, kGiB = 1ull << 30;

// ---- L5: worker threads of the software rasteriser, by physical cores (SMT siblings add little to a rasteriser) ----
inline unsigned RowWorkers(unsigned cores) { return cores > 1 ? std::min(cores - 1, 15u) : 0; }
inline unsigned BandWorkers(unsigned cores) {
  unsigned want = cores >= 12 ? cores * 5 / 8 : cores > 3 ? cores - 2 : 0;
  want = std::min(want, 16u);
  return want < 2 ? 0 : want;  // a single worker gains nothing over drawing in place
}

// ---- L7: spin windows. With 4 or fewer logical CPUs a spinning thread takes the core of the driver or the presenter ----
inline std::uint64_t SpinCycles(std::uint64_t baseCycles, unsigned logicalCpus) { return logicalCpus <= 4 ? baseCycles / 10 : baseCycles; }
inline int PauseSpins(int base, unsigned logicalCpus) { return logicalCpus <= 4 ? std::max(1, base / 10) : base; }

// ---- L4: decoded-texture caches in main memory, by installed RAM (what Windows reports is a little under the nominal size) ----
struct CacheBudgets {
  std::uint64_t texCache, content;  // bytes: gs.cpp's g_texCache budget and the content cache
};
inline CacheBudgets RamCacheBudgets(std::uint64_t ramBytes) {
  if (ramBytes == 0) return {512 * kMiB, 256 * kMiB};  // unknown: as before
  if (ramBytes <= 4 * kGiB + kGiB / 2) return {128 * kMiB, 64 * kMiB};
  if (ramBytes <= 8 * kGiB + kGiB / 2) return {256 * kMiB, 128 * kMiB};
  return {512 * kMiB, 256 * kMiB};
}

// ---- L3: video memory the texture pack's replacements may take ----
// A video card: 38 % of its own memory. An integrated one (shares system RAM): a quarter of the shared memory, 1 GiB at most.
inline std::uint64_t HdVramBudget(std::uint64_t dedicated, std::uint64_t sharedSystem, bool integrated) {
  if (!integrated && dedicated >= 1 * kGiB) return std::max<std::uint64_t>(256 * kMiB, dedicated * 38 / 100);
  const std::uint64_t quarter = sharedSystem ? sharedSystem / 4 : 512 * kMiB;
  return std::clamp<std::uint64_t>(quarter, 256 * kMiB, 1 * kGiB);
}
struct HdItem {
  std::uint64_t id, bytes, lastUsed;  // lastUsed: the frame the replacement was last drawn in
};
// What to drop when the replacements take more than `budget` bytes: least recently used first, until what is left is at most
// 90 % of the budget; never one used in the last `protectFrames` frames (those are being drawn).
inline std::vector<std::uint64_t> PlanEviction(std::vector<HdItem> items, std::uint64_t total, std::uint64_t budget, std::uint64_t now,
                                               std::uint64_t protectFrames) {
  std::vector<std::uint64_t> out;
  if (total <= budget) return out;
  std::sort(items.begin(), items.end(), [](const HdItem& a, const HdItem& b) { return a.lastUsed != b.lastUsed ? a.lastUsed < b.lastUsed : a.id < b.id; });
  const std::uint64_t target = budget / 10 * 9;
  for (const HdItem& it : items) {
    if (total <= target) break;
    if (it.lastUsed + protectFrames > now) continue;
    out.push_back(it.id);
    total -= std::min(total, it.bytes);
  }
  return out;
}
// Mip skip: the levels dropped from a replacement of `scale` times the texture's size (the texture's own size is kept).
inline unsigned EffectiveMipSkip(unsigned wanted, std::uint32_t scale) {
  unsigned most = 0;
  while ((scale >> most) > 1) ++most;
  return std::min(wanted, most);
}

// ---- performance presets (launcher) ----
enum class Preset { Minimum, Low, Medium, High, Ultra };
constexpr int kPresetCount = 5;
struct PresetValues {
  int resolution;  // ui::Settings::resolution index (0 1x, 1 2x, 3 4x, 4 6x, 5 8x)
  int frameRate;   // 0 30, 1 60
  int antialias;   // 0 off, 1 FXAA
  int aniso;       // 0 off, 1 2x, 2 4x, 3 8x, 4 16x
  int sharpen;     // 0 off, 1 low
  bool pack;       // texture pack replacements
  int mipSkip;     // levels dropped from every replacement
};
inline PresetValues PresetFor(Preset p, int screenH) {
  switch (p) {
    case Preset::Minimum: return {0, 0, 0, 0, 0, false, 0};
    case Preset::Low: return {0, 1, 0, 0, 0, true, 1};
    case Preset::Medium: return {1, 1, 0, 1, 0, true, 1};
    case Preset::High: return {3, 1, 1, 2, 1, true, 0};
    default: return {screenH <= 1600 ? 4 : 5, 1, 1, 4, 0, true, 0};
  }
}

struct HwProfile {
  int screenH = 1080;
  std::uint64_t vramDedicated = 0;  // 0: unknown (nothing is gated)
  bool integrated = false;          // shares system memory (UMA)
  bool softwareAdapter = false;     // WARP / basic render driver
  int featureLevel = 0;             // 110 = 11.0, 100 = 10.0; 0: unknown
  unsigned physicalCores = 0;       // 0: unknown
  std::uint64_t ramBytes = 0;       // 0: unknown
};
enum class Limit { Screen, FeatureLevel, Gpu, Cpu, Ram };
struct Recommendation {
  Preset preset;
  Limit limit;  // what set the preset (the screen when nothing else is lower)
};
// The lowest of what the screen, the GPU, the CPU and the RAM allow; the limit names the first one that is strictly lowest.
inline Recommendation Recommend(const HwProfile& h) {
  Recommendation best{h.screenH <= 800 ? Preset::Medium : h.screenH <= 1200 ? Preset::High : Preset::Ultra, Limit::Screen};
  const auto take = [&](Preset p, Limit l) {
    if (p < best.preset) best = {p, l};
  };
  if (h.softwareAdapter || (h.featureLevel && h.featureLevel < 110)) take(Preset::Minimum, Limit::FeatureLevel);
  if (h.vramDedicated) {
    const Preset gpu = (h.integrated || h.vramDedicated < 1 * kGiB) ? Preset::Low : h.vramDedicated < 2 * kGiB ? Preset::Medium
                       : h.vramDedicated < 4 * kGiB                                                                 ? Preset::High
                                                                                                                    : Preset::Ultra;
    take(gpu, Limit::Gpu);
  }
  if (h.physicalCores) {
    const unsigned c = h.physicalCores;
    take(c <= 1 ? Preset::Minimum : c == 2 ? Preset::Low : c <= 4 ? Preset::Medium : c <= 6 ? Preset::High : Preset::Ultra, Limit::Cpu);
  }
  if (h.ramBytes) {
    const std::uint64_t r = h.ramBytes;
    take(r < 3 * kGiB ? Preset::Minimum : r <= 4 * kGiB + kGiB / 2 ? Preset::Low : r < 6 * kGiB + kGiB / 2 ? Preset::Medium : Preset::Ultra, Limit::Ram);
  }
  return best;
}

}  // namespace hw
