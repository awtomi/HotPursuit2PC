// Stall record and save phases (stall_record.h, save_phases.h): which waits a slow frame's line names, and what it adds up.
#include <string>

#include "minitest.h"
#include "save_phases.h"
#include "stall_record.h"
#include "stall_watch.h"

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
  CHECK(stall::ThreadOf(Site::GsNoWork) == stall::Thread::Gs);
  CHECK(stall::ThreadOf(Site::GsAlphaRange) == stall::Thread::Gs);
  CHECK(stall::ThreadOf(Site::WinIdle) == stall::Thread::Window);
  for (const char* n : stall::kSiteNames) CHECK(n && *n);
  CHECK(std::string(stall::NameOf(Site::GsNoWork)) == "no work");
  CHECK(std::string(stall::NameOf(Site::GsAlphaRange)) == "alpha range change");
  CHECK(std::string(stall::NameOf(Site::WinIdle)) == "idle wait");
  CHECK(std::string(stall::NameOf(Site::Count)) == "none");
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

TEST(step_mark_counts_every_move) {
  stall::SetStep(Site::GsDraw);
  const std::uint64_t a = stall::g_mark.load();
  stall::SetStep(Site::GsState);
  stall::SetStep(Site::GsDraw);
  const std::uint64_t b = stall::g_mark.load();
  CHECK(stall::MarkSite(a) == Site::GsDraw && stall::MarkSite(b) == Site::GsDraw);
  CHECK(a != b);  // (back at the same step is not standing still)
  CHECK_EQ(stall::MarkMoves(b) - stall::MarkMoves(a), static_cast<std::uint64_t>(2));
  CHECK(stall::CurrentStep() == Site::GsDraw);
}

namespace {
stall::Sample Look(double ms, std::uint64_t moves, Site step, std::uint64_t gsCpu = 0, std::uint32_t faults = 0) {
  stall::Sample s;
  s.ms = ms;
  s.mark = moves << 8 | static_cast<std::uint64_t>(step);
  s.cpu[static_cast<std::size_t>(stall::Thread::Gs)] = gsCpu;
  s.faults = faults;
  return s;
}
}  // namespace

TEST(watch_tells_of_a_mark_that_stood_still_once_when_it_ends) {
  stall::Watch w;
  stall::Held h;
  CHECK(!w.Wake(Look(0, 1, Site::GsBatch), &h));
  CHECK(!w.Wake(Look(10, 2, Site::GsDraw, 100, 5), &h));
  stall::Sample during = Look(60, 2, Site::GsDraw, 110, 6);
  during.game = Site::GamePresentQueued;
  during.window = Site::WinPresent;
  for (double ms = 20; ms < 60; ms += 10) CHECK(!w.Wake(Look(ms, 2, Site::GsDraw, 100, 5), &h));
  CHECK(!w.Wake(during, &h));  // 50 ms: seen, not told yet
  for (double ms = 70; ms < 200; ms += 10) CHECK(!w.Wake(Look(ms, 2, Site::GsDraw, 110, 6), &h));
  CHECK(w.Wake(Look(200, 9, Site::GsState, 130, 8), &h));
  CHECK(h.still && h.step == Site::GsDraw && h.game == Site::GamePresentQueued && h.window == Site::WinPresent);
  CHECK(h.ms == 190.0 && h.lateMs == 0.0);
  CHECK_EQ(h.moves, static_cast<std::uint64_t>(7));
  CHECK_EQ(h.cpu[static_cast<std::size_t>(stall::Thread::Gs)], static_cast<std::uint64_t>(30));
  CHECK_EQ(h.faults, static_cast<std::uint32_t>(3));
  CHECK(!w.Wake(Look(210, 10, Site::GsDraw), &h));
}

TEST(watch_says_nothing_about_short_holds_and_tells_of_its_own_oversleep) {
  stall::Watch w;
  stall::Held h;
  CHECK(!w.Wake(Look(0, 1, Site::GsDraw), &h));
  for (double ms = 10; ms <= 40; ms += 10) CHECK(!w.Wake(Look(ms, 1, Site::GsDraw), &h));
  CHECK(!w.Wake(Look(50, 2, Site::GsDraw), &h));  // 50 ms from sight to sight, never seen standing that long
  CHECK(w.Wake(Look(560, 3, Site::GsState), &h));  // everything stopped: the watcher itself woke 500 ms late
  CHECK(!h.still && h.step == Site::GsDraw);
  CHECK(h.ms == 510.0 && h.lateMs == 500.0);
  CHECK(!w.Wake(Look(570, 4, Site::GsDraw), &h));
}

TEST(watch_line) {
  stall::Held h;
  h.still = true;
  h.step = Site::GsDraw;
  h.game = Site::GamePresentQueued;
  h.window = Site::WinIdle;
  h.ms = 480;
  h.lateMs = 1;
  h.moves = 3;
  h.cpu[static_cast<std::size_t>(stall::Thread::Game)] = 4700;
  h.faults = 2;
  CHECK(stall::Describe(h, 0.1) ==
        "GSHOLD 480 ms, GS thread stood at 'Draw' (3 marks on) | CPU ms: gs 0.0, window 0.0, game 470.0 | page faults 2 (whole process, soft and hard)"
        " | watcher late 1 ms | game in: refresh still queued at the GS; window in: idle wait");
}

TEST(a_hold_lists_the_outside_events_near_it_in_time_order) {
  stall::Events e;
  CHECK(e.Near(10000, 10500).empty());
  e.Note(stall::Event::AudioDefaultChanged, 7000);  // 3000 ms before: not less than 3 s
  CHECK(e.Near(10000, 10500).empty());
  e.Note(stall::Event::DisplayChange, 9000);
  CHECK(e.Near(10000, 10500) == " | near: display change 1000 ms before it began");
  e.Note(stall::Event::AudioLost, 10200);
  e.Note(stall::Event::AudioOpenAgain, 12000);  // a follow-up does not hide the cause
  e.Note(stall::Event::DeviceChange, 13500);    // 3000 ms after: not near
  CHECK(e.Near(10000, 10500) ==
        " | near: display change 1000 ms before it began; audio output lost during it; audio output open again 1500 ms after it ended");
}

TEST(outside_events_are_listed_by_their_time_also_once_the_slots_have_gone_round) {
  stall::Events e;
  for (int i = 0; i < 70; ++i) e.Note(stall::Event::DeviceChange, 100);  // old ones, overwritten or not near
  e.Note(stall::Event::DisplayHandled, 10400);
  e.Note(stall::Event::AudioDefaultChanged, 8000);  // noted later, happened earlier; 2000 ms: near with 3 s
  CHECK(e.Near(10000, 10500) == " | near: audio default device change noticed 2000 ms before it began; display change handled during it");
}

TEST(a_burst_of_notes_is_cut_off_and_counted) {
  stall::Burst b;
  for (int i = 0; i < stall::Burst::kMost; ++i) CHECK(b.Allow(5000 + i));
  CHECK(!b.Allow(5100));
  CHECK(!b.Allow(5999));
  CHECK_EQ(b.TakeSkipped(), 2u);
  CHECK_EQ(b.TakeSkipped(), 0u);
  CHECK(b.Allow(6000));  // a new second
  CHECK(stall::ClockText(9, 5, 3, 7) == " (at 09:05:03.007)");
  for (const char* n : stall::kEventNames) CHECK(n && *n);
}

MINITEST_MAIN()
