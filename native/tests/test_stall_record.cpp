// Stall record and save phases (stall_record.h, save_phases.h): which waits a slow frame's line names, and what it adds up.
#include <string>

#include "minitest.h"
#include "save_phases.h"
#include "stall_record.h"

using stall::Hold;
using stall::Site;

TEST(ring_gives_the_holds_of_the_frame_longest_first_and_cut_to_it) {
  stall::Ring r;
  r.Push({Site::GsPalette, 10, 90});      // before the frame
  r.Push({Site::GsMapVertices, 50, 150});  // began before it
  r.Push({Site::GsBatch, 200, 500});
  r.Push({Site::GsLock, 950, 1200});  // ends after it
  bool lost = true;
  const auto v = r.Overlapping(100, 1000, &lost);
  CHECK_EQ(v.size(), static_cast<std::size_t>(3));
  CHECK(v[0].site == Site::GsBatch && v[0].from == 200 && v[0].to == 500);
  CHECK(v[1].site == Site::GsMapVertices && v[1].from == 100 && v[1].to == 150);
  CHECK(v[2].site == Site::GsLock && v[2].from == 950 && v[2].to == 1000);
  CHECK(!lost);
}

TEST(ring_says_when_waits_of_the_frame_were_overwritten) {
  stall::Ring r;
  for (std::uint64_t i = 0; i < 100; ++i) r.Push({Site::GsBatch, i * 10, i * 10 + 5});
  bool lost = false;
  CHECK_EQ(r.Overlapping(0, 2000, &lost).size(), static_cast<std::size_t>(stall::Ring::kSize - 1));
  CHECK(lost);
  r.Overlapping(900, 2000, &lost);  // everything from 900 on is still there
  CHECK(!lost);
}

TEST(a_wait_that_has_not_ended_is_named_too) {
  stall::Ring r;
  const std::uint64_t ms = stall::kMinHoldCycles;
  r.Open(Site::WinPresent, 10 * ms);
  auto v = r.Overlapping(5 * ms, 50 * ms);
  CHECK_EQ(v.size(), static_cast<std::size_t>(1));
  CHECK(v[0].site == Site::WinPresent && v[0].from == 10 * ms && v[0].to == 50 * ms && v[0].open);
  CHECK(stall::Describe(stall::Thread::Window, v, 1.0 / static_cast<double>(ms), 1.0, false) == "window: on CPU 1.0 ms, named waits 40.0 ms: Present 40.0 (goes on)");
  CHECK(r.Overlapping(5 * ms, 10 * ms + 1).empty());  // (it has only just begun)
  r.Open(Site::Count, 0);
  CHECK(r.Overlapping(5 * ms, 50 * ms).empty());
}

TEST(a_wait_inside_another_counts_once) {
  CHECK_EQ(stall::Covered({{Site::GsBatch, 100, 600}, {Site::GsMapVertices, 110, 590}, {Site::GsPalette, 700, 800}}), static_cast<std::uint64_t>(600));
  CHECK_EQ(stall::Covered({}), static_cast<std::uint64_t>(0));
}

TEST(line_names_thread_cpu_and_waits) {
  const std::string s = stall::Describe(stall::Thread::Gs, {{Site::GsBatch, 0, 4800}, {Site::GsMapVertices, 1, 4791}}, 0.1, 12.04, false);
  CHECK(s == "gs: on CPU 12.0 ms, named waits 480.0 ms: batch 480.0, Map vertices 479.0");
  CHECK(stall::Describe(stall::Thread::Window, {}, 0.1, 0.0, true) == "window: on CPU 0.0 ms, named waits 0.0 ms (older waits lost)");
}

TEST(sites_belong_to_their_threads_and_have_names) {
  CHECK(stall::ThreadOf(Site::GameQueueFull) == stall::Thread::Game);
  CHECK(stall::ThreadOf(Site::GameIniFile) == stall::Thread::Game);
  CHECK(stall::ThreadOf(Site::GsLock) == stall::Thread::Gs);
  CHECK(stall::ThreadOf(Site::GsRowPool) == stall::Thread::Gs);
  CHECK(stall::ThreadOf(Site::WinFrameSlot) == stall::Thread::Window);
  CHECK(stall::ThreadOf(Site::WinMessages) == stall::Thread::Window);
  for (const char* n : stall::kSiteNames) CHECK(n && *n);
  CHECK(std::string(stall::kSiteNames[static_cast<std::size_t>(Site::GsLock)]) == "graphics lock");
  CHECK(std::string(stall::kSiteNames[static_cast<std::size_t>(Site::GsRowPool)]) == "row workers");
  CHECK(std::string(stall::kSiteNames[static_cast<std::size_t>(Site::WinPresent)]) == "Present");
}

TEST(switch_default_and_override) {
  CHECK(stall::Wanted(nullptr, true));
  CHECK(!stall::Wanted(nullptr, false));
  CHECK(stall::Wanted("1", false));
  CHECK(!stall::Wanted("0", true));
  CHECK(!stall::Wanted("", false));
}

TEST(save_line_adds_phases_and_waits_for_quiet) {
  savephase::Save s;
  s.Call(3.0, 90);  // reads only: no save has begun
  CHECK(!s.Done(1000));
  s.Add(savephase::Phase::Write, 1.0);
  s.Call(1.5, 100);
  s.Add(savephase::Phase::DiskCommit, 20.0);
  s.Add(savephase::Phase::DiskCommit, 5.0);
  s.Call(26.0, 110);
  CHECK(!s.Done(169));
  CHECK(s.Done(170));
  CHECK(s.Take() ==
        "save times: 2 calls in refreshes 100 to 110, 27.5 ms in all, longest call 26.0 ms; write 1.0 (1, longest 1.0); flush to disk 25.0 (2, longest 20.0)");
  CHECK(!s.Done(1000));  // (taken: a new save starts from nothing)
}
