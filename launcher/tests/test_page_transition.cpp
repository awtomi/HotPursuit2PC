// The page transitions' pure logic (page_transition.h): ini ids, the Off forcing, every style's start / end / direction, the game
// style's stagger and clipping, cancellation. No drawing.
#include "minitest.h"
#include "page_transition.h"

#include <cmath>

using namespace pagetrans;

namespace {
bool Near(float a, float b, float eps = 0.01f) { return std::fabs(a - b) <= eps; }
}  // namespace

TEST(styles_parse_round_trip_and_default_to_slide) {
  for (int i = 0; i < kStyleCount; ++i) CHECK(Parse(Id(static_cast<Style>(i))) == static_cast<Style>(i));
  CHECK(Parse("game") == Style::Game);
  CHECK(Parse("off") == Style::Off);
  CHECK(Parse("") == Style::Slide);
  CHECK(Parse("zoom") == Style::Slide);
  CHECK(Parse(nullptr) == Style::Slide);
  CHECK(FromInt(3) == Style::Wipe);
  CHECK(FromInt(-1) == Style::Slide);
  CHECK(FromInt(99) == Style::Slide);
  static_assert(kDefaultStyle == Style::Slide);
}

TEST(reduce_animations_or_a_settled_mode_forces_off) {
  for (int i = 0; i < kStyleCount; ++i) {
    const Style s = static_cast<Style>(i);
    CHECK(Effective(s, true, false) == Style::Off);
    CHECK(Effective(s, false, true) == Style::Off);
    CHECK(Effective(s, false, false) == s);
  }
}

TEST(durations_are_subtle) {
  CHECK(TotalMs(Style::Off) == 0.0);
  CHECK(TotalMs(Style::Slide) >= 140.0 && TotalMs(Style::Slide) <= 200.0);
  CHECK(TotalMs(Style::Fade) >= 120.0 && TotalMs(Style::Fade) <= 160.0);
  CHECK(TotalMs(Style::Wipe) >= 180.0 && TotalMs(Style::Wipe) <= 240.0);
  static_assert(kGameExitMs >= 140.0 && kGameExitMs <= 160.0);
  static_assert(kGameEnterMs >= 180.0 && kGameEnterMs <= 240.0);
  CHECK(TotalMs(Style::Game) < 500.0);
}

TEST(slide_moves_28_px_follows_the_direction_and_fades) {
  const Frame a = Eval(Style::Slide, true, 0.0);
  CHECK(Near(a.newL.dx, kSlideDistance) && Near(a.newL.alpha, 0.0f));  // forward: the new page starts to the right, invisible
  CHECK(Near(a.oldL.dx, 0.0f) && Near(a.oldL.alpha, 1.0f));
  const Frame b = Eval(Style::Slide, false, 0.0);
  CHECK(Near(b.newL.dx, -kSlideDistance));  // back: from the left
  const Frame mid = Eval(Style::Slide, true, kSlideMs * 0.5);
  CHECK(mid.newL.dx > 0 && mid.newL.dx < kSlideDistance / 2);  // ease-out: past half way already
  CHECK(mid.oldL.dx < 0 && mid.oldL.alpha < 1.0f && mid.newL.alpha > 0.0f);
  const Frame end = Eval(Style::Slide, true, kSlideMs);
  CHECK(Near(end.newL.dx, 0.0f) && Near(end.newL.alpha, 1.0f) && Near(end.oldL.alpha, 0.0f));
}

TEST(fade_rise_lifts_the_new_page_by_ten_px) {
  const Frame a = Eval(Style::Fade, true, 0.0);
  CHECK(Near(a.newL.dy, kFadeRise) && Near(a.newL.alpha, 0.0f) && Near(a.newL.dx, 0.0f));
  const Frame end = Eval(Style::Fade, true, kFadeMs);
  CHECK(Near(end.newL.dy, 0.0f) && Near(end.newL.alpha, 1.0f) && Near(end.oldL.alpha, 0.0f));
  static_assert(kFadeRise >= 8.0f && kFadeRise <= 12.0f);
}

TEST(wipe_edge_is_slanted_and_covers_the_page_at_the_end) {
  CHECK(Eval(Style::Wipe, true, 0.0).wipe == 0.0f);
  CHECK(Near(Eval(Style::Wipe, true, kWipeMs).wipe, 1.0f));
  CHECK(Eval(Style::Slide, true, 0.0).wipe < 0.0f);  // (only Wipe uses it)
  const float w = 972, h = 492;
  CHECK(WipeEdgeX(0.0f, w, h, 0.0f) <= 0.0f && WipeEdgeX(0.0f, w, h, h) < 0.0f);  // nothing revealed at the start
  CHECK(WipeEdgeX(1.0f, w, h, h) >= w);                                         // everything revealed at the end, bottom row too
  CHECK(WipeEdgeX(0.5f, w, h, 0.0f) > WipeEdgeX(0.5f, w, h, h));                // the top leads: a slanted edge
}

TEST(game_style_clips_and_never_fades) {
  const float w = 972;
  for (double t = 0; t < TotalMs(Style::Game); t += 7.0)
    for (int row = 0; row < 6; ++row) {
      const Frame f = Eval(Style::Game, true, t, row, w);
      CHECK(f.oldL.alpha == 1.0f && f.newL.alpha == 1.0f);
      CHECK(f.oldL.dx >= 0.0f && f.oldL.dx <= w + 0.01f && f.newL.dx >= 0.0f && f.newL.dx <= w + 0.01f);  // only to the right of rest, within the panel width
      CHECK(f.oldL.dy == 0.0f && f.newL.dy == 0.0f);
      CHECK(!(f.oldL.draw && f.newL.draw));  // the old page leaves before the new one enters
    }
  const Frame start = Eval(Style::Game, true, 0.0, 0, w);
  CHECK(start.oldL.draw && Near(start.oldL.dx, 0.0f) && !start.newL.draw);
  const Frame done = Eval(Style::Game, true, TotalMs(Style::Game), 3, w);
  CHECK(done.newL.draw && done.newL.dx == 0.0f && !done.oldL.draw);
  // direction does not matter: the game's menus always come from the right
  CHECK(Eval(Style::Game, false, 200.0, 1, w).newL.dx == Eval(Style::Game, true, 200.0, 1, w).newL.dx);
}

TEST(game_rows_are_staggered_top_first_with_the_documented_lags) {
  const float w = 960;
  CHECK(Near(GameLagPx(0, w), 0.0f) && Near(GameLagPx(1, w), 35.0f) && Near(GameLagPx(3, w), 175.0f));
  CHECK(Near(GameLagPx(9, w), 175.0f));            // rows past the table lag like the last one
  CHECK(Near(GameLagPx(3, 1920.0f), 350.0f));      // follows the scale
  CHECK(GameDelayMs(0) == 0.0 && GameDelayMs(1) < GameDelayMs(2) && GameDelayMs(2) < GameDelayMs(3));
  // while the new page enters, a lower row is further from its place than the one above it (it lags)
  const double t = kGameExitMs + 60.0;
  float prev = -1.0f;
  for (int row = 0; row < 4; ++row) {
    const Frame f = Eval(Style::Game, true, t, row, w);
    const float dx = f.newL.draw ? f.newL.dx : w + 1.0f;  // (a row not entered yet is off the edge)
    CHECK(dx >= prev);
    prev = dx;
  }
  // the top row lands first, the lowest last
  double top = 0, low = 0;
  for (double tt = 0; tt <= TotalMs(Style::Game); tt += 1.0) {
    if (top == 0 && Eval(Style::Game, true, tt, 0, w).newL.draw && Eval(Style::Game, true, tt, 0, w).newL.dx == 0.0f) top = tt;
    if (low == 0 && Eval(Style::Game, true, tt, 3, w).newL.draw && Eval(Style::Game, true, tt, 3, w).newL.dx == 0.0f) low = tt;
  }
  CHECK(top > 0 && low > top);
}

TEST(engine_runs_for_its_duration_and_can_be_cancelled_or_restarted) {
  Engine e;
  CHECK(!e.Active(0.0));
  e.Start(Style::Slide, true, 1000.0);
  CHECK(e.Active(1000.0) && e.Active(1000.0 + kSlideMs - 1.0));
  CHECK(!e.Active(1000.0 + kSlideMs));
  CHECK(e.style() == Style::Slide && e.forward());
  e.Start(Style::Game, false, 2000.0);  // the user navigated again: a new transition replaces the running one
  CHECK(e.style() == Style::Game && !e.forward() && e.Active(2100.0));
  CHECK(Near(static_cast<float>(e.Elapsed(2100.0)), 100.0f));
  e.Cancel();
  CHECK(!e.Active(2100.0));
  e.Start(Style::Off, true, 3000.0);  // Off never runs
  CHECK(!e.Active(3000.0));
}

MINITEST_MAIN()
