// The startup controls card (ADR 0037 C): timing and animation state, the automatic trigger, placement at every resolution / aspect, and the
// [overlay] startup_controls / reduce_motion settings (overlay_ini.h). Pure code: no window, no drawing.
#include "minitest.h"
#include <process.h>

#include <cmath>
#include <cstdlib>
#include <filesystem>

#include "overlay_ini.h"
#include "startup_card.h"

using namespace startupcard;
namespace fs = std::filesystem;

TEST(easing_is_monotonic_and_hits_both_ends) {
  CHECK(EaseOutCubic(0.0) == 0.0f);
  CHECK(EaseOutCubic(1.0) == 1.0f);
  CHECK(EaseInCubic(0.0) == 0.0f);
  CHECK(EaseInCubic(1.0) == 1.0f);
  CHECK(EaseOutCubic(-3.0) == 0.0f && EaseOutCubic(7.0) == 1.0f);  // clamped
  float po = -1, pi = -1;
  for (int i = 0; i <= 100; ++i) {
    const float o = EaseOutCubic(i / 100.0), n = EaseInCubic(i / 100.0);
    CHECK(o >= po && n >= pi);
    po = o;
    pi = n;
  }
  CHECK(EaseOutCubic(0.5) > 0.5f && EaseInCubic(0.5) < 0.5f);  // out is fast first, in is slow first
}

TEST(card_enters_in_280_ms_stays_7_s_and_leaves_in_220_ms) {
  Card c;
  CHECK(!c.Visible());
  CHECK(c.Opacity(0) == 0.0f);
  c.Show(1000, false);
  CHECK(c.phase() == Phase::In);
  CHECK(c.Opacity(1000) == 0.0f);
  CHECK(c.OffsetY(1000) == kSlide);
  CHECK(c.Opacity(1140) > 0.0f && c.Opacity(1140) < 1.0f);
  CHECK(c.Tick(1279) && c.phase() == Phase::In);
  CHECK(c.Tick(1280) && c.phase() == Phase::Shown);
  CHECK(c.Opacity(1280) == 1.0f && c.OffsetY(1280) == 0.0f);
  CHECK(c.Tick(1280 + 6999) && c.phase() == Phase::Shown);  // 7000 ms after the entrance ended
  CHECK(c.Tick(1280 + 7000) && c.phase() == Phase::Out);
  const double outAt = 1280 + 7000;
  CHECK(c.Opacity(outAt) == 1.0f);
  CHECK(c.Opacity(outAt + 110) > 0.0f && c.Opacity(outAt + 110) < 1.0f);
  CHECK(c.Tick(outAt + 219) && c.phase() == Phase::Out);
  CHECK(!c.Tick(outAt + 220) && c.phase() == Phase::Hidden);
  CHECK(c.Opacity(outAt + 300) == 0.0f);
}

TEST(opacity_and_slide_are_monotonic_through_the_entrance_and_exit) {
  Card c;
  c.Show(0, false);
  float prevO = -1, prevY = 1000;
  for (double t = 0; t <= 280; t += 7) {
    CHECK(c.Opacity(t) >= prevO && c.OffsetY(t) <= prevY);
    prevO = c.Opacity(t);
    prevY = c.OffsetY(t);
  }
  c.Tick(280);
  c.Dismiss(300);
  prevO = 2;
  prevY = -1;
  for (double t = 300; t <= 520; t += 5) {
    CHECK(c.Opacity(t) <= prevO && c.OffsetY(t) >= prevY);
    prevO = c.Opacity(t);
    prevY = c.OffsetY(t);
  }
}

TEST(dismiss_during_the_entrance_leaves_from_where_the_card_is) {
  Card c;
  c.Show(0, false);
  const float o = c.Opacity(100), y = c.OffsetY(100);
  CHECK(o > 0.0f && o < 1.0f);
  c.Dismiss(100);
  CHECK(c.phase() == Phase::Out);
  CHECK(std::fabs(c.Opacity(100) - o) < 1e-6f && std::fabs(c.OffsetY(100) - y) < 1e-4f);  // no jump
  CHECK(c.Opacity(210) < o);
  CHECK(!c.Tick(100 + 220));
}

TEST(dismiss_when_hidden_or_leaving_changes_nothing) {
  Card c;
  c.Dismiss(5);
  CHECK(c.phase() == Phase::Hidden);
  c.Show(0, false);
  c.Tick(280);
  c.Dismiss(1000);
  const float o = c.Opacity(1100);
  c.Dismiss(1100);  // second F1: the exit keeps its timeline
  CHECK(c.Opacity(1100) == o);
}

TEST(reduce_motion_is_instant_both_ways) {
  Card c;
  c.Show(500, true);
  CHECK(c.phase() == Phase::Shown);
  CHECK(c.Opacity(500) == 1.0f && c.OffsetY(500) == 0.0f);
  CHECK(c.Tick(500 + 6999));
  CHECK(!c.Tick(500 + 7000) && c.phase() == Phase::Hidden);  // no exit animation
  c.Show(0, true);
  c.Dismiss(10);
  CHECK(c.phase() == Phase::Hidden);
}

TEST(showing_twice_restarts_the_card) {
  Card c;
  c.Show(0, false);
  c.Tick(280);
  c.Tick(5000);
  c.Show(5000, false);
  CHECK(c.phase() == Phase::In && c.Opacity(5000) == 0.0f);
  c.Tick(5280);
  CHECK(c.Tick(5280 + 6999));  // a full 7 s again
  CHECK(!c.Tick(5280 + 7000 + 220));
}

TEST(a_late_tick_walks_through_every_phase) {
  Card c;
  c.Show(0, false);
  CHECK(!c.Tick(60000));  // the game stalled for a minute: the exit has long finished
  CHECK(c.phase() == Phase::Hidden);
}

TEST(cancel_hides_at_once) {
  Card c;
  c.Show(0, false);
  c.Cancel();
  CHECK(!c.Visible());
}

TEST(the_trigger_waits_for_thirty_frames_after_a_movie) {
  Trigger t;
  for (int i = 0; i < 10; ++i) CHECK(!t.Update(true, true, false, true));  // boot movie
  for (int i = 0; i < 29; ++i) CHECK(!t.Update(true, false, false, true));
  CHECK(t.Update(true, false, false, true));  // the 30th
  CHECK(!t.Update(true, false, false, true));  // once only
  CHECK(t.done());
}

TEST(the_trigger_without_any_movie_waits_for_600_frames) {
  Trigger t;
  for (int i = 0; i < 599; ++i) CHECK(!t.Update(true, false, false, true));
  CHECK(t.Update(true, false, false, true));
}

TEST(the_trigger_ignores_idle_passes_and_a_closed_setting_menu_or_movie) {
  Trigger t;
  t.Update(true, true, false, true);  // a movie came and went
  for (int i = 0; i < 100; ++i) CHECK(!t.Update(true, false, false, false));  // passes without a new game frame
  for (int i = 0; i < 100; ++i) CHECK(!t.Update(false, false, false, true));  // setting off
  CHECK(!t.done());
  for (int i = 0; i < 100; ++i) CHECK(!t.Update(true, false, true, true));  // F1 open
  for (int i = 0; i < 29; ++i) CHECK(!t.Update(true, false, false, true));
  CHECK(t.Update(true, false, false, true));
}

TEST(a_movie_resets_the_frame_count_and_reopen_makes_the_card_due_again) {
  Trigger t;
  t.Update(true, true, false, true);
  for (int i = 0; i < 20; ++i) t.Update(true, false, false, true);
  t.Update(true, true, false, true);  // the next movie
  for (int i = 0; i < 29; ++i) CHECK(!t.Update(true, false, false, true));
  CHECK(t.Update(true, false, false, true));
  t.Reopen();
  for (int i = 0; i < 29; ++i) CHECK(!t.Update(true, false, false, true));
  CHECK(t.Update(true, false, false, true));
  Trigger m;
  m.MarkDone();  // shown by hand: no automatic one
  for (int i = 0; i < 1000; ++i) CHECK(!m.Update(true, false, false, true));
}

TEST(placement_is_bottom_right_inside_the_safe_area_at_every_resolution) {
  const float h = 430.0f;
  struct Size { float w, h; };
  for (const Size s : {Size{1920, 1080}, Size{2560, 1440}, Size{3840, 2160}, Size{1280, 720}}) {  // 16:9
    const Placement p = Place(0, 0, s.w, s.h, h);
    CHECK(std::fabs(p.scale - s.h / 720.0f) < 1e-4f);
    CHECK(p.x >= 0 && p.y >= 0);
    CHECK(p.x + p.w <= static_cast<int>(s.w) && p.y + p.h <= static_cast<int>(s.h));
    CHECK(std::fabs((s.w - (p.x + p.w)) - 24.0f * p.scale) <= 1.0f);  // 24 design px margins
    CHECK(std::fabs((s.h - (p.y + p.h)) - 24.0f * p.scale) <= 1.0f);
    CHECK(std::fabs(p.w - 420.0f * p.scale) <= 1.0f);
  }
  // 4:3 picture of a 16:9 window (pillar boxes): the card stays inside the picture rectangle
  const Placement q = Place(240, 0, 1440, 1080, h);
  CHECK(q.x >= 240 && q.x + q.w <= 240 + 1440 && q.y + q.h <= 1080);
  CHECK(q.scale > 0.9f);
  // a tiny window: never wider than half the safe width
  const Placement t = Place(0, 0, 640, 480, h);
  CHECK(t.w <= 640 / 2 + 1);
}

TEST(the_setting_parses_defaults_to_on_and_the_environment_wins) {
  const fs::path dir = fs::path(HP2_SOURCE_DIR) / ".cache" / "scratch" / "startup-card-tests" / std::to_string(_getpid());
  std::error_code ec;
  fs::remove_all(dir, ec);  // (a reused process id must not find an old ini)
  fs::create_directories(dir, ec);
  const std::wstring ini = (dir / L"hp2native.ini").wstring();
  CHECK_EQ(overlayini::LoadStartupCardFile(ini), 1);  // no file: on
  CHECK_EQ(overlayini::LoadReduceMotion(ini), 0);     // no file: motion on
  overlayini::SaveStartupCard(ini, 0);
  CHECK_EQ(overlayini::LoadStartupCardFile(ini), 0);
  overlayini::SaveStartupCard(ini, 1);
  CHECK_EQ(overlayini::LoadStartupCardFile(ini), 1);
  overlayini::SaveReduceMotion(ini, 1);
  CHECK_EQ(overlayini::LoadReduceMotion(ini), 1);
  WritePrivateProfileStringW(L"overlay", L"startup_controls", L"7", ini.c_str());  // any non-zero is on
  CHECK_EQ(overlayini::LoadStartupCardFile(ini), 1);
  WritePrivateProfileStringW(L"overlay", L"startup_controls", L"garbage", ini.c_str());  // unreadable = 0 (as GetPrivateProfileInt)
  CHECK_EQ(overlayini::LoadStartupCardFile(ini), 0);
  _putenv_s("HP2_STARTUP_CARD", "0");
  overlayini::SaveStartupCard(ini, 1);
  CHECK_EQ(overlayini::LoadStartupCard(ini), 0);  // the environment wins over the file
  _putenv_s("HP2_STARTUP_CARD", "1");
  overlayini::SaveStartupCard(ini, 0);
  CHECK_EQ(overlayini::LoadStartupCard(ini), 1);
  _putenv_s("HP2_STARTUP_CARD", "");  // (empty = unset: the file decides)
  CHECK_EQ(overlayini::LoadStartupCard(ini), 0);
  fs::remove_all(dir, ec);
}

MINITEST_MAIN()
