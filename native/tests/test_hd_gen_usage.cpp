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
        CHECK(p.tile == 0);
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
  CHECK(m.jLoad == 4 && m.jProc == 4 && m.jSave == 6 && m.tile == 0 && m.priorityClass == hw::kPriorityNormal);
  CHECK(h.jLoad == 3 && h.jProc == 3 && h.jSave == 4 && h.tile == 0 && h.priorityClass == hw::kPriorityNormal);
  CHECK(b.jLoad == 1 && b.jProc == 2 && b.jSave == 2 && b.tile == 0 && b.priorityClass == hw::kPriorityNormal);
  CHECK(o.jLoad == 1 && o.jProc == 2 && o.jSave == 1 && o.tile == 0 && o.priorityClass == hw::kPriorityBelowNormal);
  CHECK(l.jLoad == 1 && l.jProc == 1 && l.jSave == 1 && l.tile == 0 && l.priorityClass == hw::kPriorityBelowNormal);
  CHECK(g.jLoad == 1 && g.jProc == 1 && g.jSave == 1 && g.tile == 0 && g.priorityClass == hw::kPriorityIdle);
}

TEST(all_six_presets_on_a_16_logical_processor_pc) {
  struct Want {
    hw::GenUsage u;
    unsigned threads;
    int j[3];
    unsigned priority;
    bool background;
  };
  const Want want[] = {{hw::GenUsage::Maximum, 14, {4, 4, 6}, hw::kPriorityNormal, false},
                       {hw::GenUsage::High, 12, {3, 3, 4}, hw::kPriorityNormal, false},
                       {hw::GenUsage::Balanced, 9, {1, 2, 2}, hw::kPriorityNormal, false},
                       {hw::GenUsage::Moderate, 7, {1, 2, 1}, hw::kPriorityBelowNormal, false},
                       {hw::GenUsage::Low, 4, {1, 1, 1}, hw::kPriorityBelowNormal, false},
                       {hw::GenUsage::Background, 2, {1, 1, 1}, hw::kPriorityIdle, true}};
  for (const Want& w : want) {
    const hw::GenPreset p = hw::GenPresetFor(w.u, 16, 16384);
    CHECK_EQ(p.threads, w.threads);
    CHECK(p.jLoad == w.j[0] && p.jProc == w.j[1] && p.jSave == w.j[2]);
    CHECK_EQ(p.priorityClass, w.priority);
    CHECK_EQ(p.tile, 0);  // -t 0 never changes: an explicit tile changes the output
    CHECK_EQ(p.backgroundIo, w.background);
    CHECK_EQ(p.batchPauseMs, w.background ? hw::kBackgroundBatchPauseMs : 0u);
  }
  CHECK_EQ(hw::GenPresetFor(hw::GenUsage::Maximum, 1, 0).threads, 1u);
  CHECK_EQ(hw::GenPresetFor(hw::GenUsage::Maximum, 2, 0).threads, 1u);
}

TEST(the_command_line_carries_the_preset_explicitly) {
  const wchar_t* const want[] = {L"--usage maximum --threads 14", L"--usage high --threads 12", L"--usage balanced --threads 9",
                                 L"--usage moderate --threads 7", L"--usage low --threads 4", L"--usage background --threads 2"};
  for (int u = 0; u < hw::kGenUsageCount; ++u) CHECK(hw::UsageArgs(static_cast<hw::GenUsage>(u), 16) == want[u]);
  CHECK(hw::UsageArgs(hw::GenUsage::Background, 1) == L"--usage background --threads 1");
  hw::GenUsage k = hw::GenUsage::Low;
  CHECK(!hw::TryParseGenUsage(L"turbo", k));  // strict: unknown, empty and null are errors the caller reports
  CHECK(!hw::TryParseGenUsage(L"", k));
  CHECK(!hw::TryParseGenUsage(nullptr, k));
  CHECK(hw::TryParseGenUsage(L"high", k) && k == hw::GenUsage::High);
}

TEST(a_batch_never_holds_more_than_the_item_cap) {
  const std::vector<std::uint64_t> est(2500, 1);
  const auto b = hw::PlanBatches(est, ~0ull);
  CHECK_EQ(b.size(), 3u);  // 1024 + 1024 + 452
  for (const auto& [first, last] : b) CHECK(last - first <= hw::kMaxBatchItems);
  CHECK_EQ(b.back().second, est.size());
  CHECK_EQ(hw::PlanBatches(est, ~0ull, 1).size(), est.size());
}

TEST(the_pixel_budget_bounds_a_batch_and_the_caps_shrink_with_the_preset) {
  const std::vector<std::uint64_t> est(100, 1), px(100, 1000);
  const auto b = hw::PlanBatches(est, ~0ull, 1024, &px, 10000);
  CHECK_EQ(b.size(), 10u);  // 10 items of 1000 px each
  for (const auto& [first, last] : b) CHECK_EQ(last - first, 10u);
  const std::vector<std::uint64_t> big = {9000, 9000, 20000, 1};  // an item over the cap goes alone
  const auto g = hw::PlanBatches(std::vector<std::uint64_t>(4, 1), ~0ull, 1024, &big, 10000);
  CHECK_EQ(g.size(), 4u);
  // the caps follow the video memory budget of the preset: lower presets, smaller batches; the full caps from 4 GiB on
  CHECK_EQ(hw::MaxBatchItemsFor(8192), hw::kMaxBatchItems);
  CHECK_EQ(hw::MaxBatchPixelsFor(4096), hw::kMaxBatchPixels);
  for (const std::uint64_t vram : kVramMb) {
    std::size_t lastItems = ~std::size_t{0};
    std::uint64_t lastPx = ~0ull;
    for (int u = 0; u < hw::kGenUsageCount; ++u) {
      const unsigned mb = hw::GenPresetFor(static_cast<hw::GenUsage>(u), 8, vram).vramBudgetMb;
      CHECK(hw::MaxBatchItemsFor(mb) <= lastItems);
      CHECK(hw::MaxBatchPixelsFor(mb) <= lastPx);
      CHECK(hw::MaxBatchItemsFor(mb) >= hw::kMaxBatchItems / 17);
      lastItems = hw::MaxBatchItemsFor(mb);
      lastPx = hw::MaxBatchPixelsFor(mb);
    }
  }
  CHECK_EQ(hw::MaxBatchItemsFor(2048), hw::kMaxBatchItems / 2);
  CHECK_EQ(hw::MaxBatchPixelsFor(256), hw::kMaxBatchPixels * 63 / 1000);
  CHECK(hw::MaxBatchItemsFor(0) >= 1);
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
