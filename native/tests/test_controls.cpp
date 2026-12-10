// Controls: which Modern-layout bindings are dropped while a race is running.
#include "minitest.h"

#include "../src/controls.h"
#include "../src/deadzone.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <cwchar>

TEST(cycle_hud_button_name_uses_its_own_untranslated_key) {
  CHECK(std::wcscmp(ctl::Ps2Button(ctl::kCycleHud), L"Select (button)") == 0);
}

TEST(modern_a_does_not_accelerate_in_a_race) {
  CHECK(ctl::DropWhileRacing(ctl::kModern, ctl::kAccelerate, ctl::kA, true));
}

TEST(modern_a_still_accepts_outside_a_race) {
  CHECK(!ctl::DropWhileRacing(ctl::kModern, ctl::kAccelerate, ctl::kA, false));
}

TEST(modern_triggers_and_other_actions_are_kept_in_a_race) {
  CHECK(!ctl::DropWhileRacing(ctl::kModern, ctl::kAccelerate, ctl::kRT, true));
  CHECK(!ctl::DropWhileRacing(ctl::kModern, ctl::kBrake, ctl::kLT, true));
  CHECK(!ctl::DropWhileRacing(ctl::kModern, ctl::kHandbrake, ctl::kB, true));
}

TEST(classic_and_custom_are_unchanged) {
  CHECK(!ctl::DropWhileRacing(ctl::kClassic, ctl::kAccelerate, ctl::kA, true));
  CHECK(!ctl::DropWhileRacing(ctl::kPadCustom, ctl::kAccelerate, ctl::kA, true));
}

TEST(modern_preset_has_a_on_accelerate_and_rt) {
  const auto& pad = ctl::ModernPad().pad;
  CHECK_EQ(static_cast<int>(pad[ctl::kAccelerate][0]), static_cast<int>(ctl::kRT));
  CHECK_EQ(static_cast<int>(pad[ctl::kAccelerate][1]), static_cast<int>(ctl::kA));
}

// ---- TranslatePad: context-aware Modern scheme (XInput bits: A 1000, B 2000, X 4000, Y 8000, LB 100, RB 200, Start 10, Back 20, LS 40, RS 80, D-pad 1/2/4/8) ----
namespace {
constexpr std::uint16_t kXA = 0x1000, kXB = 0x2000, kXX = 0x4000, kXY = 0x8000, kXLB = 0x0100, kXRB = 0x0200, kXStart = 0x0010, kXBack = 0x0020,
                        kXLS = 0x0040, kXRS = 0x0080;

ctl::PadState Buttons(std::uint16_t b, int lt = 0, int rt = 0, int lx = 0, int ly = 0) {
  ctl::PadState p;
  p.buttons = b;
  p.lt = static_cast<std::uint8_t>(lt);
  p.rt = static_cast<std::uint8_t>(rt);
  p.lx = static_cast<std::int16_t>(lx);
  p.ly = static_cast<std::int16_t>(ly);
  return p;
}
ctl::Config Modern(int confirm = 0, int sw = 1) {
  ctl::Config c;
  c.padLayout = ctl::kModern;
  c.modernMenuConfirm = confirm;
  c.modernContextSwitch = sw;
  return c;
}
ctl::PadFrame Run(const ctl::Config& c, const ctl::PadState& p, int ctx) {
  ctl::TranslatorState st;
  ctl::PadFrame f;
  ctl::TranslatePad(c, p, ctx, st, f);
  return f;
}
// The loop PadPoll ran before TranslatePad existed, written out independently.
ctl::PadFrame Legacy(const ctl::Config& c, const ctl::PadState& ps, bool racing) {
  ctl::PadFrame f;
  const auto pad = c.Pad();
  for (int a = 0; a < ctl::kActionCount; ++a)
    for (int k = 0; k < ctl::kBindings; ++k) {
      if (ctl::DropWhileRacing(c.padLayout, a, pad[a][k], racing)) continue;
      const int amount = pad[a][k] == ctl::kNone ? 0 : ctl::Amount(ps, pad[a][k]);
      if (amount > 40) {
        const std::uint16_t bit = ctl::Ps2Bit(a);
        f.pressed = static_cast<std::uint16_t>(f.pressed | bit);
        for (int b = 0; b < 16; ++b)
          if (bit == (1u << b)) f.pressure[b] = static_cast<std::uint8_t>(std::max<int>(f.pressure[b], amount));
      }
    }
  const int dz = ctl::Deadzone(), edge = deadzone::Threshold(dz);  // (the dead zone: the stick is rescaled past it, deadzone.h)
  auto axis = [dz](int v, bool invert) { int a = (deadzone::Rescale(v, dz) + 32768) >> 8; if (invert) a = 255 - a; return static_cast<std::uint8_t>(a < 0 ? 0 : a > 255 ? 255 : a); };
  if (std::abs(ps.lx) > edge) f.axes[2] = axis(ps.lx, false);
  if (std::abs(ps.ly) > edge) f.axes[3] = axis(ps.ly, true);
  if (std::abs(ps.rx) > edge) f.axes[0] = axis(ps.rx, false);
  if (std::abs(ps.ry) > edge) f.axes[1] = axis(ps.ry, true);
  return f;
}
bool Same(const ctl::PadFrame& a, const ctl::PadFrame& b) {
  return a.pressed == b.pressed && std::memcmp(a.pressure, b.pressure, sizeof a.pressure) == 0 && std::memcmp(a.axes, b.axes, sizeof a.axes) == 0;
}
int P(const ctl::PadFrame& f) { return f.pressed; }
}  // namespace

TEST(classic_and_custom_translate_like_the_old_loop_in_every_context) {
  ctl::Config classic, custom;
  classic.padLayout = ctl::kClassic;
  custom.padLayout = ctl::kPadCustom;
  custom.customPad = ctl::ModernPad();  // some non-trivial custom layout
  const ctl::PadState states[] = {Buttons(0), Buttons(kXA | kXB | kXStart), Buttons(kXX | kXLB | kXRS, 60, 200, -20000, 15000),
                                  Buttons(kXY | kXRB | kXBack | kXLS, 255, 30, 9000, -32768), Buttons(0x000F, 41, 40, 32767, 32767)};
  for (const ctl::PadState& s : states)
    for (int ctx = ctl::kFrontendMenu; ctx <= ctl::kMovie; ++ctx) {
      CHECK(Same(Run(classic, s, ctx), Legacy(classic, s, ctx == ctl::kRace)));
      CHECK(Same(Run(custom, s, ctx), Legacy(custom, s, ctx == ctl::kRace)));
    }
}

TEST(modern_race_table_is_the_preset) {
  const auto race = [](const ctl::PadState& s) { return Run(Modern(), s, ctl::kRace); };
  CHECK_EQ(P(race(Buttons(0, 0, 255))), 0x4000);  // RT: accelerate (Cross), pressure follows the travel
  CHECK_EQ(static_cast<int>(race(Buttons(0, 0, 200)).pressure[14]), 200);
  CHECK_EQ(P(race(Buttons(0, 128))), 0x8000);      // LT: brake (Square)
  CHECK_EQ(P(race(Buttons(kXA))), 0);              // A is dropped in a race
  CHECK_EQ(P(race(Buttons(kXB))), 0x0800);         // handbrake R1
  CHECK_EQ(P(race(Buttons(kXX))), 0x0004);         // boost R3
  CHECK_EQ(P(race(Buttons(kXY))), 0x1000);         // view Triangle
  CHECK_EQ(P(race(Buttons(kXRB))), 0x0200);        // shift up R2
  CHECK_EQ(P(race(Buttons(kXLB))), 0x0100);        // shift down L2
  CHECK_EQ(P(race(Buttons(kXLS))), 0x2000);        // horn Circle
  CHECK_EQ(P(race(Buttons(kXRS))), 0x0400);        // look back L1
  CHECK_EQ(P(race(Buttons(kXStart | kXBack))), 0x0009);
  CHECK_EQ(P(Run(Modern(), Buttons(kXA), ctl::kPreRace)), 0x4000);  // before the race A still accepts (as before)
  for (int ctx : {ctl::kRace, ctl::kPreRace})  // the race table is today's: same as the old loop
    CHECK(Same(Run(Modern(), Buttons(kXB | kXRB | kXA, 90, 255, -20000, 100), ctx), Legacy(Modern(), Buttons(kXB | kXRB | kXA, 90, 255, -20000, 100), ctx == ctl::kRace)));
}

TEST(modern_menu_table_xbox_confirm) {
  const auto menu = [](const ctl::PadState& s) { return Run(Modern(0), s, ctl::kFrontendMenu); };
  CHECK_EQ(P(menu(Buttons(kXA))), 0x4000);   // accept = Cross
  CHECK_EQ(P(menu(Buttons(kXB))), 0x1000);   // back = Triangle
  CHECK_EQ(P(menu(Buttons(kXY))), 0x2000);   // Circle
  CHECK_EQ(P(menu(Buttons(kXX))), 0x8000);   // Square
  CHECK_EQ(P(menu(Buttons(kXLB))), 0x0400);  // L1
  CHECK_EQ(P(menu(Buttons(kXRB))), 0x0800);  // R1
  CHECK_EQ(P(menu(Buttons(0, 255))), 0x0100);  // L2
  CHECK_EQ(static_cast<int>(menu(Buttons(0, 0, 180)).pressure[9]), 180);  // R2 with its travel
  CHECK_EQ(P(menu(Buttons(0, 0, 180))), 0x0200);
  CHECK_EQ(P(menu(Buttons(kXLS))), 0x0002);  // L3
  CHECK_EQ(P(menu(Buttons(kXRS))), 0x0004);  // R3
  CHECK_EQ(P(menu(Buttons(kXBack))), 0x0001);
  CHECK_EQ(P(menu(Buttons(kXStart))), 0x0008);
  CHECK_EQ(P(menu(Buttons(0x0001))), 0x0010);  // D-pad up / down / left / right
  CHECK_EQ(P(menu(Buttons(0x0002))), 0x0040);
  CHECK_EQ(P(menu(Buttons(0x0004))), 0x0080);
  CHECK_EQ(P(menu(Buttons(0x0008))), 0x0020);
  for (int ctx : {ctl::kCarSelect, ctl::kPauseMenu, ctl::kMovie}) CHECK(Same(Run(Modern(0), Buttons(kXB | kXA), ctx), menu(Buttons(kXB | kXA))));
}

TEST(modern_menu_table_ps2_confirm) {
  const auto menu = [](const ctl::PadState& s) { return Run(Modern(1), s, ctl::kPauseMenu); };
  CHECK_EQ(P(menu(Buttons(kXA))), 0x4000);
  CHECK_EQ(P(menu(Buttons(kXY))), 0x1000);  // back = Triangle on Y
  CHECK_EQ(P(menu(Buttons(kXB))), 0x2000);  // B = Circle
}

TEST(left_stick_moves_the_menus_only) {
  const ctl::PadState left = Buttons(0, 0, 0, -20000, 0), up = Buttons(0, 0, 0, 0, 20000), weak = Buttons(0, 0, 0, 0, 15000);
  CHECK_EQ(P(Run(Modern(), left, ctl::kFrontendMenu)), 0x0080);
  CHECK_EQ(P(Run(Modern(), up, ctl::kCarSelect)), 0x0010);
  CHECK_EQ(P(Run(Modern(), weak, ctl::kFrontendMenu)), 0);
  CHECK_EQ(P(Run(Modern(), left, ctl::kRace)), 0);
  CHECK_EQ(P(Run(Modern(), left, ctl::kPreRace)), 0);
  CHECK_EQ(static_cast<int>(Run(Modern(), left, ctl::kFrontendMenu).axes[2]), 63);  // the axes pass through everywhere
  CHECK_EQ(static_cast<int>(Run(Modern(), left, ctl::kRace).axes[2]), 63);
  CHECK_EQ(static_cast<int>(Run(Modern(), up, ctl::kRace).axes[3]), 63);
  CHECK_EQ(P(Run(ctl::Config(), left, ctl::kFrontendMenu)), 0);  // Classic: the stick never moves the menus
}

TEST(held_source_is_latched_across_a_menu_to_race_flip) {
  const ctl::Config c = Modern();
  ctl::TranslatorState st;
  ctl::PadFrame f;
  ctl::TranslatePad(c, Buttons(kXB), ctl::kFrontendMenu, st, f);
  CHECK_EQ(P(f), 0x1000);  // back in the menu
  f = ctl::PadFrame();
  ctl::TranslatePad(c, Buttons(kXB), ctl::kRace, st, f);
  CHECK_EQ(P(f), 0);  // B still held when the race starts: not the handbrake
  f = ctl::PadFrame();
  ctl::TranslatePad(c, Buttons(0), ctl::kRace, st, f);
  ctl::PadFrame g;
  ctl::TranslatePad(c, Buttons(kXB), ctl::kRace, st, g);
  CHECK_EQ(P(g), 0x0800);  // released and pressed again: the handbrake
  f = ctl::PadFrame();  // and back to the menu: B held now is latched the other way
  ctl::TranslatePad(c, Buttons(kXB), ctl::kPauseMenu, st, f);
  CHECK_EQ(P(f), 0);
}

TEST(pre_race_to_race_does_not_latch) {
  const ctl::Config c = Modern();
  ctl::TranslatorState st;
  ctl::PadFrame f;
  ctl::TranslatePad(c, Buttons(kXB, 0, 255), ctl::kPreRace, st, f);
  CHECK_EQ(P(f), 0x4800);
  f = ctl::PadFrame();
  ctl::TranslatePad(c, Buttons(kXB, 0, 255), ctl::kRace, st, f);
  CHECK_EQ(P(f), 0x4800);  // the throttle and the handbrake held through the countdown keep working
}

TEST(classic_never_latches) {
  ctl::Config c;
  ctl::TranslatorState st;
  ctl::PadFrame f;
  ctl::TranslatePad(c, Buttons(kXB), ctl::kFrontendMenu, st, f);
  f = ctl::PadFrame();
  ctl::TranslatePad(c, Buttons(kXB), ctl::kRace, st, f);
  CHECK_EQ(P(f), 0x2000);  // Classic B = Circle in every context
}

TEST(modern_without_context_switch_is_the_old_behaviour) {
  const ctl::Config c = Modern(0, 0);
  const ctl::PadState s = Buttons(kXA | kXB | kXX, 100, 255);
  for (int ctx = ctl::kFrontendMenu; ctx <= ctl::kMovie; ++ctx) CHECK(Same(Run(c, s, ctx), Legacy(c, s, ctx == ctl::kRace)));
  CHECK_EQ(P(Run(c, Buttons(kXB), ctl::kFrontendMenu)), 0x0800);  // B stays the handbrake in the menus
  CHECK_EQ(P(Run(c, Buttons(kXA), ctl::kRace)), 0);
  CHECK_EQ(P(Run(c, Buttons(kXA), ctl::kPauseMenu)), 0x4000);
}

// Select Car's narrator button: PS2 Square. Modern's X must reach the game as Square there (and in the front end), never as R3 (the
// race table's speed boost, which Select Car would take as a camera / car change); Classic's X is Square in every context.
TEST(square_reaches_the_game_in_select_car_in_both_schemes) {
  for (int confirm = 0; confirm <= 1; ++confirm) {
    CHECK_EQ(P(Run(Modern(confirm), Buttons(kXX), ctl::kCarSelect)), 0x8000);
    CHECK_EQ(P(Run(Modern(confirm), Buttons(kXX), ctl::kFrontendMenu)), 0x8000);
  }
  CHECK_EQ(P(Run(ctl::Config(), Buttons(kXX), ctl::kCarSelect)), 0x8000);  // Classic
  CHECK_EQ(P(Run(Modern(0, 0), Buttons(kXX), ctl::kCarSelect)), 0x0004);   // Modern without the context switch: the old R3 (documented)
}

TEST(square_is_not_swallowed_by_the_first_press_in_select_car) {
  const ctl::Config c = Modern();
  ctl::TranslatorState st;
  ctl::PadFrame f;
  ctl::TranslatePad(c, Buttons(0), ctl::kCarSelect, st, f);
  f = ctl::PadFrame();
  ctl::TranslatePad(c, Buttons(kXX), ctl::kCarSelect, st, f);
  CHECK_EQ(P(f), 0x8000);  // pressed after the context was settled: not latched
  f = ctl::PadFrame();
  ctl::TranslatePad(c, Buttons(0), ctl::kCarSelect, st, f);
  f = ctl::PadFrame();
  ctl::TranslatePad(c, Buttons(kXX), ctl::kCarSelect, st, f);
  CHECK_EQ(P(f), 0x8000);  // and again: every press arrives (narrator phrases chain)
}

MINITEST_MAIN()
