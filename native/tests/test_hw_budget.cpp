// Low-end rules (hw_budget.h): worker counts, spin scaling, RAM cache budgets, the HD pack's video memory budget with LRU
// eviction, mip skip, and the launcher's performance preset recommendation.
#include "hw_budget.h"
#include "minitest.h"

#include <iterator>

using namespace hw;

TEST(worker_counts_follow_physical_cores) {
  CHECK_EQ(RowWorkers(1), 0u);
  CHECK_EQ(RowWorkers(2), 1u);
  CHECK_EQ(RowWorkers(8), 7u);
  CHECK_EQ(RowWorkers(64), 15u);
  CHECK_EQ(BandWorkers(2), 0u);  // two cores: draw in place
  CHECK_EQ(BandWorkers(4), 2u);
  CHECK_EQ(BandWorkers(8), 6u);
  CHECK_EQ(BandWorkers(16), 10u);
  CHECK_EQ(BandWorkers(64), 16u);
}

TEST(spin_windows_shrink_on_small_cpus) {
  CHECK_EQ(SpinCycles(2'000'000, 2), 200'000u);
  CHECK_EQ(SpinCycles(2'000'000, 4), 200'000u);
  CHECK_EQ(SpinCycles(2'000'000, 5), 2'000'000u);
  CHECK_EQ(SpinCycles(2'000'000, 16), 2'000'000u);
  CHECK_EQ(PauseSpins(2000, 4), 200);
  CHECK_EQ(PauseSpins(2000, 8), 2000);
  CHECK_EQ(PauseSpins(5, 2), 1);
}

TEST(ram_cache_budgets_scale_with_installed_ram) {
  CHECK_EQ(RamCacheBudgets(0).texCache, 512 * kMiB);          // unknown: unchanged
  CHECK_EQ(RamCacheBudgets(3 * kGiB + 900 * kMiB).texCache, 128 * kMiB);  // a "4 GB" PC reports a little less
  CHECK_EQ(RamCacheBudgets(3 * kGiB + 900 * kMiB).content, 64 * kMiB);
  CHECK_EQ(RamCacheBudgets(7 * kGiB + 900 * kMiB).texCache, 256 * kMiB);
  CHECK_EQ(RamCacheBudgets(7 * kGiB + 900 * kMiB).content, 128 * kMiB);
  CHECK_EQ(RamCacheBudgets(15 * kGiB + 900 * kMiB).texCache, 512 * kMiB);
  CHECK_EQ(RamCacheBudgets(15 * kGiB + 900 * kMiB).content, 256 * kMiB);
}

TEST(hd_budget_is_a_share_of_video_memory) {
  CHECK_EQ(HdVramBudget(16 * kGiB, 0, false), 16 * kGiB * 38 / 100);
  CHECK_EQ(HdVramBudget(2 * kGiB, 0, false), 2 * kGiB * 38 / 100);
  CHECK_EQ(HdVramBudget(1 * kGiB, 0, false), 1 * kGiB * 38 / 100);
  CHECK_EQ(HdVramBudget(512 * kMiB, 16 * kGiB, true), 1 * kGiB);   // integrated: a quarter of 16 GB, capped at 1 GiB
  CHECK_EQ(HdVramBudget(128 * kMiB, 4 * kGiB, true), 1 * kGiB);    // (a quarter of 4 GB is exactly the cap)
  CHECK_EQ(HdVramBudget(128 * kMiB, 2 * kGiB, true), 512 * kMiB);
  CHECK_EQ(HdVramBudget(0, 0, true), 512 * kMiB);                  // nothing known
  CHECK_EQ(HdVramBudget(64 * kMiB, 512 * kMiB, true), 256 * kMiB); // floor
}

TEST(eviction_takes_the_least_recently_used_first) {
  const std::vector<HdItem> items = {{1, 100, 50}, {2, 100, 10}, {3, 100, 30}, {4, 100, 99}};
  // total 400, budget 300: target 270 -> two items out (400 -> 200 is the first that is <= 270): the oldest two
  const auto out = PlanEviction(items, 400, 300, 100, 2);
  CHECK_EQ(out.size(), 2u);
  CHECK_EQ(out[0], 2u);
  CHECK_EQ(out[1], 3u);
}

TEST(nothing_is_evicted_under_budget) {
  const std::vector<HdItem> items = {{1, 100, 1}, {2, 100, 2}};
  CHECK(PlanEviction(items, 200, 200, 100, 2).empty());
  CHECK(PlanEviction(items, 200, 300, 100, 2).empty());
}

TEST(eviction_never_takes_what_is_being_drawn) {
  const std::vector<HdItem> items = {{1, 100, 99}, {2, 100, 98}, {3, 100, 10}};
  // way over budget, but 1 and 2 were used in the last 3 frames: only 3 goes
  const auto out = PlanEviction(items, 300, 50, 100, 3);
  CHECK_EQ(out.size(), 1u);
  CHECK_EQ(out[0], 3u);
}

TEST(eviction_ties_break_by_id) {
  const std::vector<HdItem> items = {{9, 10, 5}, {3, 10, 5}, {7, 10, 5}};
  const auto out = PlanEviction(items, 30, 20, 100, 1);  // target 18: one out is enough (30 -> 20 is > 18: two)
  CHECK_EQ(out.size(), 2u);
  CHECK_EQ(out[0], 3u);
  CHECK_EQ(out[1], 7u);
}

TEST(mip_skip_keeps_the_textures_own_size) {
  CHECK_EQ(EffectiveMipSkip(1, 4), 1u);
  CHECK_EQ(EffectiveMipSkip(2, 4), 2u);
  CHECK_EQ(EffectiveMipSkip(3, 4), 2u);  // 4x -> 1x at most
  CHECK_EQ(EffectiveMipSkip(1, 1), 0u);  // already at the texture's size
  CHECK_EQ(EffectiveMipSkip(0, 16), 0u);
}

TEST(targets_estimate_scales_with_internal_resolution) {
  CHECK_EQ(TargetsEstimate(16), 1536 * kMiB);
  CHECK_EQ(TargetsEstimate(8), 384 * kMiB);
  CHECK_EQ(TargetsEstimate(4), 96 * kMiB);
  CHECK_EQ(TargetsEstimate(1), 64 * kMiB);
}

TEST(hd_vram_max_clamped_by_physical_limits) {
  // dGPU: 75 % of memory minus targets
  CHECK_EQ(HdVramMax(8 * kGiB, 0, false, 4), 6 * kGiB - 96 * kMiB);
  CHECK_EQ(HdVramMax(4 * kGiB, 0, false, 4), 3 * kGiB - 96 * kMiB);
  CHECK_EQ(HdVramMax(8 * kGiB, 0, false, 16), 6 * kGiB - 1536 * kMiB);  // 4.5 GiB
  CHECK_EQ(HdVramMax(1 * kGiB, 0, false, 16), 256 * kMiB);  // 768 MiB room minus 1.5 GiB of targets: floor
  // iGPU: half of shared memory, capped at 2 GiB
  CHECK_EQ(HdVramMax(0, 8 * kGiB, true, 1), 2 * kGiB);
  CHECK_EQ(HdVramMax(0, 4 * kGiB, true, 1), 2 * kGiB);  // half of 4 GiB
  CHECK_EQ(HdVramMax(0, 512 * kMiB, true, 1), 256 * kMiB);  // floor
}

TEST(resolve_hd_budget_clamps_requests) {
  // Auto (0) uses HdVramBudget
  CHECK_EQ(ResolveHdBudget(0, 8 * kGiB, 0, false, 1), HdVramBudget(8 * kGiB, 0, false));
  // Request clamped to [256 MiB, max(Auto, HdVramMax)]
  CHECK_EQ(ResolveHdBudget(4096, 8 * kGiB, 0, false, 4), 4 * kGiB);  // max request
  CHECK_EQ(ResolveHdBudget(4096, 4 * kGiB, 0, false, 4), (4 * kGiB / 4 * 3) - 96 * kMiB);  // 2.9 GiB
  CHECK_EQ(ResolveHdBudget(4096, 8 * kGiB, 0, false, 16), 4 * kGiB);  // max request
  CHECK_EQ(ResolveHdBudget(4096, 0, 8 * kGiB, true, 1), 2 * kGiB);  // iGPU max
  CHECK_EQ(ResolveHdBudget(100, 8 * kGiB, 0, false, 1), 256 * kMiB);  // floor
}

TEST(resolve_ram_caches_clamps_requests) {
  // Auto (0) uses RamCacheBudgets
  CHECK_EQ(ResolveRamCaches(0, 16 * kGiB).texCache, 512 * kMiB);
  // Request clamped to [128 MiB, max(Auto, RAM/8)], content = half
  CHECK_EQ(ResolveRamCaches(2048, 16 * kGiB).texCache, 2048 * kMiB);
  CHECK_EQ(ResolveRamCaches(2048, 16 * kGiB).content, 1024 * kMiB);
  const std::uint64_t ram8 = 7 * kGiB + 900 * kMiB, ram4 = 3 * kGiB + 900 * kMiB;
  CHECK_EQ(ResolveRamCaches(2048, ram8).texCache, ram8 / 8);  // RAM/8 (Auto is 256 MiB)
  CHECK_EQ(ResolveRamCaches(1024, ram4).texCache, std::max(128 * kMiB, ram4 / 8));  // max(Auto, RAM/8)
  CHECK_EQ(ResolveRamCaches(1024, ram4).content, ram4 / 8 / 2);  // content = half of the texture cache
  CHECK_EQ(ResolveRamCaches(1024, 0).texCache, 512 * kMiB);  // unknown RAM: cap is 512 MiB
}

TEST(auto_mip_skip_adjusts_for_draw_scale) {
  CHECK_EQ(AutoMipSkip(0, 8, 4), 1u);  // 8x -> 4x: skip 1 level
  CHECK_EQ(AutoMipSkip(0, 8, 8), 0u);  // same scale: no skip
  CHECK_EQ(AutoMipSkip(0, 8, 6), 0u);  // 8x -> 6x: no skip (6x is finer than the target)
  CHECK_EQ(AutoMipSkip(0, 4, 6), 0u);  // 4x -> 6x: no skip (can't upscale)
  CHECK_EQ(AutoMipSkip(0, 8, 2), 2u);  // 8x -> 2x: skip 2 levels
  CHECK_EQ(AutoMipSkip(1, 8, 8), 1u);  // player wants at least 1 level skipped
  CHECK_EQ(AutoMipSkip(0, 16, 1), 4u);  // 16x -> 1x: skip 4 levels (16->8->4->2->1)
}

TEST(preset_values_follow_the_table) {
  const PresetValues m = PresetFor(Preset::Minimum, 1080);
  CHECK_EQ(m.resolution, 0);
  CHECK_EQ(m.frameRate, 0);
  CHECK(!m.pack);
  const PresetValues l = PresetFor(Preset::Low, 1080);
  CHECK_EQ(l.resolution, 0);
  CHECK_EQ(l.frameRate, 1);
  CHECK(l.pack);
  CHECK_EQ(l.mipSkip, 1);
  const PresetValues md = PresetFor(Preset::Medium, 1080);
  CHECK_EQ(md.resolution, 1);
  CHECK_EQ(md.aniso, 1);
  CHECK_EQ(PresetFor(Preset::High, 1080).resolution, 3);
  CHECK_EQ(PresetFor(Preset::Ultra, 1080).resolution, 4);  // 6x up to 1440p
  CHECK_EQ(PresetFor(Preset::Ultra, 2160).resolution, 5);  // 8x at 4K
}

TEST(largest_choice_picks_the_biggest_allowed) {
  CHECK_EQ(LargestChoice(kVramChoicesMb, std::size(kVramChoicesMb), 2 * kGiB + 900 * kMiB), 2048);
  CHECK_EQ(LargestChoice(kRamChoicesMb, std::size(kRamChoicesMb), 1 * kGiB + 512 * kMiB), 1024);
  CHECK_EQ(LargestChoice(kVramChoicesMb, 4, 900 * kMiB), 0);  // nothing fits: Auto
}

TEST(ultra_preset_has_largest_choice_flags) {
  const PresetValues u = PresetFor(Preset::Ultra, 1080);
  CHECK_EQ(u.hdVramMb, -1);
  CHECK_EQ(u.ramCacheMb, -1);
}

TEST(recommendation_is_the_lowest_limit) {
  HwProfile strong;  // a big desktop: 4K, 16 GB card, 16 cores, 32 GB
  strong.screenH = 2160;
  strong.vramDedicated = 16 * kGiB;
  strong.featureLevel = 121;
  strong.physicalCores = 16;
  strong.ramBytes = 32 * kGiB;
  CHECK(Recommend(strong).preset == Preset::Ultra);
  CHECK(Recommend(strong).limit == Limit::Screen);

  HwProfile fhd = strong;
  fhd.screenH = 1080;
  CHECK(Recommend(fhd).preset == Preset::High);  // the screen sets it

  HwProfile twoCores = strong;
  twoCores.physicalCores = 2;
  CHECK(Recommend(twoCores).preset == Preset::Low);
  CHECK(Recommend(twoCores).limit == Limit::Cpu);

  HwProfile igpu = strong;
  igpu.integrated = true;
  igpu.vramDedicated = 128 * kMiB;
  CHECK(Recommend(igpu).preset == Preset::Low);
  CHECK(Recommend(igpu).limit == Limit::Gpu);

  HwProfile smallCard = strong;
  smallCard.vramDedicated = 3 * kGiB;
  CHECK(Recommend(smallCard).preset == Preset::High);
  smallCard.vramDedicated = 1536 * kMiB;
  CHECK(Recommend(smallCard).preset == Preset::Medium);

  HwProfile lowRam = strong;
  lowRam.ramBytes = 3 * kGiB + 900 * kMiB;  // "4 GB"
  CHECK(Recommend(lowRam).preset == Preset::Low);
  CHECK(Recommend(lowRam).limit == Limit::Ram);
  lowRam.ramBytes = 5 * kGiB + 900 * kMiB;  // "6 GB"
  CHECK(Recommend(lowRam).preset == Preset::Medium);
}

TEST(no_gpu_or_old_feature_level_means_minimum) {
  HwProfile p;
  p.screenH = 1080;
  p.vramDedicated = 8 * kGiB;
  p.softwareAdapter = true;
  CHECK(Recommend(p).preset == Preset::Minimum);
  CHECK(Recommend(p).limit == Limit::FeatureLevel);
  p.softwareAdapter = false;
  p.featureLevel = 100;  // FL 10.0
  CHECK(Recommend(p).preset == Preset::Minimum);
  p.featureLevel = 110;
  CHECK(Recommend(p).preset == Preset::High);
}

TEST(unknown_hardware_is_not_gated) {
  HwProfile p;  // nothing known but the screen
  p.screenH = 1440;
  CHECK(Recommend(p).preset == Preset::Ultra);
  p.screenH = 768;
  CHECK(Recommend(p).preset == Preset::Medium);
  p.physicalCores = 1;
  CHECK(Recommend(p).preset == Preset::Minimum);
}

MINITEST_MAIN()
