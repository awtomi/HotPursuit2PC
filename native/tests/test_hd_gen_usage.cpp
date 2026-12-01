// Hardware usage presets of the HD generation (hd_gen_usage.h): fake hardware, no system calls.
#include "hd_gen_usage.h"
#include "minitest.h"

#include <atomic>
#include <vector>

namespace {
constexpr unsigned kCores[] = {1, 2, 4, 6, 8, 16, 32};
constexpr std::uint64_t kVramMb[] = {0, 512, 1024, 2048, 4096, 8192, 16384};
}  // namespace

TEST(every_preset_is_valid_on_every_fake_pc) {
  for (int u = 0; u < hw::kGenUsageCount; ++u)
    for (const unsigned cores : kCores)
      for (const std::uint64_t vram : kVramMb) {
        const hw::GenPreset p = hw::GenPresetFor(static_cast<hw::GenUsage>(u), cores, vram);
        CHECK(p.threads >= 1);
        CHECK(p.threads <= cores);                      // never more threads than cores: no overflow
        CHECK(p.vramBudgetMb >= 1);
        CHECK(p.vramBudgetMb <= (vram ? vram : hw::kUnknownVramMb));  // never more than the card
        CHECK(p.jLoad >= 1 && p.jProc >= 1 && p.jSave >= 1);
        CHECK(p.tile >= 0);
        CHECK(p.priorityClass == hw::kPriorityNormal || p.priorityClass == hw::kPriorityBelowNormal || p.priorityClass == hw::kPriorityIdle);
      }
}

TEST(unknown_hardware_still_gives_a_usable_preset) {
  for (int u = 0; u < hw::kGenUsageCount; ++u) {
    const hw::GenPreset p = hw::GenPresetFor(static_cast<hw::GenUsage>(u), 0, 0);
    CHECK_EQ(p.threads, 1u);
    CHECK(p.vramBudgetMb >= 1);
  }
}

TEST(maximum_leaves_two_cores_free_from_six_cores_up) {
  for (const unsigned cores : kCores) {
    const hw::GenPreset p = hw::GenPresetFor(hw::GenUsage::Maximum, cores, 8192);
    if (cores >= 6) CHECK(cores - p.threads >= 2);
    else if (cores >= 2) CHECK_EQ(p.threads, cores - 1);
    else CHECK_EQ(p.threads, 1u);
  }
  CHECK_EQ(hw::GenPresetFor(hw::GenUsage::Maximum, 16, 8192).threads, 14u);  // floor(14.4) = 14 <= 16 - 2
  CHECK_EQ(hw::GenPresetFor(hw::GenUsage::Maximum, 32, 8192).threads, 28u);
  CHECK_EQ(hw::GenPresetFor(hw::GenUsage::Maximum, 8, 8192).threads, 6u);   // cores - 2 < floor(7.2)
}

TEST(the_thread_shares_follow_the_percentages) {
  CHECK_EQ(hw::GenPresetFor(hw::GenUsage::High, 16, 4096).threads, 12u);
  CHECK_EQ(hw::GenPresetFor(hw::GenUsage::Balanced, 16, 4096).threads, 9u);
  CHECK_EQ(hw::GenPresetFor(hw::GenUsage::Moderate, 16, 4096).threads, 7u);
  CHECK_EQ(hw::GenPresetFor(hw::GenUsage::Low, 16, 4096).threads, 4u);
  CHECK_EQ(hw::GenPresetFor(hw::GenUsage::Background, 16, 4096).threads, 2u);
  CHECK_EQ(hw::GenPresetFor(hw::GenUsage::Background, 4, 4096).threads, 1u);
  // more usage never means fewer threads
  for (const unsigned cores : kCores) {
    unsigned last = 0;
    for (int u = hw::kGenUsageCount - 1; u >= 0; --u) {
      const unsigned t = hw::GenPresetFor(static_cast<hw::GenUsage>(u), cores, 4096).threads;
      CHECK(t >= last);
      last = t;
    }
  }
}

TEST(the_tool_settings_and_priority_of_each_preset) {
  const hw::GenPreset m = hw::GenPresetFor(hw::GenUsage::Maximum, 8, 8192), h = hw::GenPresetFor(hw::GenUsage::High, 8, 8192),
                      b = hw::GenPresetFor(hw::GenUsage::Balanced, 8, 8192), o = hw::GenPresetFor(hw::GenUsage::Moderate, 8, 8192),
                      l = hw::GenPresetFor(hw::GenUsage::Low, 8, 8192), g = hw::GenPresetFor(hw::GenUsage::Background, 8, 8192);
  CHECK(m.jLoad == 2 && m.jProc == 4 && m.jSave == 2 && m.tile == 0 && m.priorityClass == hw::kPriorityNormal);
  CHECK(h.jLoad == 2 && h.jProc == 3 && h.jSave == 2 && h.tile == 256 && h.priorityClass == hw::kPriorityNormal);
  CHECK(b.jLoad == 1 && b.jProc == 2 && b.jSave == 2 && b.tile == 200 && b.priorityClass == hw::kPriorityNormal);
  CHECK(o.jLoad == 1 && o.jProc == 2 && o.jSave == 1 && o.tile == 160 && o.priorityClass == hw::kPriorityBelowNormal);
  CHECK(l.jLoad == 1 && l.jProc == 1 && l.jSave == 1 && l.tile == 128 && l.priorityClass == hw::kPriorityBelowNormal);
  CHECK(g.jLoad == 1 && g.jProc == 1 && g.jSave == 1 && g.tile == 96 && g.priorityClass == hw::kPriorityIdle);
}

TEST(the_video_memory_budget_keeps_headroom_and_shrinks_with_the_preset) {
  // maximum: free memory minus 1 GiB
  CHECK_EQ(hw::GenPresetFor(hw::GenUsage::Maximum, 8, 8192).vramBudgetMb, 8192u - 1024u);
  CHECK_EQ(hw::GenPresetFor(hw::GenUsage::Maximum, 8, 16384).vramBudgetMb, 16384u - 1024u);
  for (const std::uint64_t vram : kVramMb) {
    unsigned last = ~0u;
    for (int u = 0; u < hw::kGenUsageCount; ++u) {
      const unsigned b = hw::GenPresetFor(static_cast<hw::GenUsage>(u), 8, vram).vramBudgetMb;
      CHECK(b <= last);
      last = b;
    }
  }
  // a small card: the floor, still below the card
  CHECK_EQ(hw::GenPresetFor(hw::GenUsage::Maximum, 8, 1024).vramBudgetMb, 256u);
  CHECK_EQ(hw::GenPresetFor(hw::GenUsage::Maximum, 8, 512).vramBudgetMb, 256u);
}

TEST(keys_round_trip_and_unknown_is_balanced) {
  for (int u = 0; u < hw::kGenUsageCount; ++u) CHECK(hw::ParseGenUsage(hw::GenUsageKey(static_cast<hw::GenUsage>(u))) == static_cast<hw::GenUsage>(u));
  CHECK(hw::ParseGenUsage(L"") == hw::GenUsage::Balanced);
  CHECK(hw::ParseGenUsage(L"turbo") == hw::GenUsage::Balanced);
  CHECK(hw::ParseGenUsage(nullptr) == hw::GenUsage::Balanced);
}

TEST(batches_follow_the_budget_and_never_lose_an_item) {
  const std::vector<std::uint64_t> est = {10, 10, 10, 50, 5, 5, 200, 1};
  const auto b = hw::PlanBatches(est, 30);
  std::size_t at = 0;
  for (const auto& [first, last] : b) {
    CHECK_EQ(first, at);
    CHECK(last > first);
    std::uint64_t sum = 0;
    for (std::size_t i = first; i < last; ++i) sum += est[i];
    CHECK(sum <= 30 || last - first == 1);  // an item bigger than the budget goes alone
    at = last;
  }
  CHECK_EQ(at, est.size());
  CHECK(hw::PlanBatches({}, 100).empty());
  CHECK_EQ(hw::PlanBatches(est, 0).size(), est.size());                 // zero budget: one item per batch
  CHECK_EQ(hw::PlanBatches(est, ~0ull).size(), 1u);                     // everything fits
  CHECK(hw::ToolEstimateBytes(1024, 1024, 0) > hw::ToolEstimateBytes(1024, 1024, 128));  // a tile bounds the estimate
  CHECK_EQ(hw::ToolEstimateBytes(64, 64, 200), hw::ToolEstimateBytes(64, 64, 0));        // small images are smaller than the tile
}

TEST(stage_threads_never_exceed_the_ram_or_the_request) {
  CHECK_EQ(hw::StageThreads(8, 100, 0), 8u);                          // RAM unknown: the request
  CHECK_EQ(hw::StageThreads(8, 1ull << 30, 8ull << 30), 2u);          // a quarter of 8 GiB holds two 1 GiB items
  CHECK_EQ(hw::StageThreads(8, 1ull << 40, 8ull << 30), 1u);          // never 0
  CHECK_EQ(hw::StageThreads(8, 1, 16ull << 30), 8u);
  CHECK_EQ(hw::StageThreads(0, 1, 16ull << 30), 1u);
}

TEST(parallel_for_runs_every_index_once_in_any_thread_count) {
  for (const unsigned threads : {1u, 2u, 7u, 64u}) {
    std::vector<std::atomic<int>> seen(1000);
    for (auto& s : seen) s = 0;
    hw::ParallelForIndex(seen.size(), threads, [&](std::size_t i) { ++seen[i]; });
    for (const auto& s : seen) CHECK_EQ(s.load(), 1);
  }
  hw::ParallelForIndex(0, 4, [](std::size_t) { CHECK(false); });
}

MINITEST_MAIN()
