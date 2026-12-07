// The launcher's themes (theme.h): Game UI Inspired is exactly the look of the game, Performance Mode makes every surface opaque,
// System UI follows the light / dark choice and the accent, the ini names round-trip.
#include "minitest.h"
#include "theme.h"

using namespace ui;
namespace col = hp2style::col;

namespace {
bool Opaque(std::uint32_t c) { return (c >> 24) == 0xFF; }
}  // namespace

TEST(game_theme_is_the_look_of_the_game) {
  const Theme& t = ThemeAt(ThemeKind::Game);
  CHECK(t.look.kind == hp2style::LookKind::Game);
  CHECK(!t.look.flat);
  CHECK(!t.look.performance);
  CHECK(t.look.outline);
  CHECK(t.echo);
  CHECK_EQ(t.pal.ink, col::ink);
  CHECK_EQ(t.pal.orange, col::orange);
  CHECK_EQ(t.pal.text, col::text);
  CHECK_EQ(t.pal.dim, col::dim);
  CHECK_EQ(t.pal.steelHi, col::steelHi);
  CHECK_EQ(t.pal.red, col::red);
  // the process starts with the same look in force (what the in-game menu always uses)
  CHECK_EQ(hp2style::pal.orange, col::orange);
  CHECK(hp2style::look.kind == hp2style::LookKind::Game && !hp2style::look.flat);
}

TEST(three_themes_with_distinct_looks) {
  CHECK_EQ(kThemeCount, 3);
  const Theme& g = ThemeAt(ThemeKind::Game);
  const Theme& s = ThemeAt(ThemeKind::Simple);
  const Theme& y = ThemeAt(ThemeKind::System);
  CHECK(g.look.kind != s.look.kind && s.look.kind != y.look.kind);
  CHECK(s.look.flat && y.look.flat);
  CHECK(s.look.outline && !y.look.outline);  // System UI has no outlined lettering
  CHECK(s.look.radius < y.look.radius);
  CHECK_EQ(y.look.radius, 6.0f);
  CHECK(s.echo && !y.echo);
  CHECK_EQ(s.pal.orange, g.pal.orange);  // Simple keeps the colours of the game
}

TEST(performance_mode_makes_surfaces_opaque_and_turns_effects_off) {
  const Env env;
  for (int k = 0; k < kThemeCount; ++k) {
    for (int m = 0; m < kModeCount; ++m) {
      const Theme t = Resolve(static_cast<ThemeKind>(k), static_cast<SystemMode>(m), env, true);
      CHECK(t.look.performance);
      CHECK(t.look.flat);
      CHECK(!t.echo);
      CHECK(Opaque(t.look.panelFill));
      CHECK(Opaque(t.look.rowFill));
      CHECK(Opaque(t.look.rowSel));
      CHECK(Opaque(t.look.cellFill));
      CHECK(Opaque(t.look.cellSel));
      CHECK(Opaque(t.look.strip));
      CHECK(Opaque(t.look.popup));
      CHECK(Opaque(t.pal.titleBar));
      CHECK(Opaque(t.pal.toast));
      const Theme n = Resolve(static_cast<ThemeKind>(k), static_cast<SystemMode>(m), env, false);
      CHECK(!n.look.performance);
    }
  }
  // Normal mode of System UI keeps its translucent surfaces (the Mica-like look)
  CHECK(!Opaque(Resolve(ThemeKind::System, SystemMode::Dark, env, false).look.panelFill));
}

TEST(the_open_dropdown_list_is_opaque_in_every_theme) {
  // rows underneath must not show through the list, in Normal mode too (not only in Performance Mode)
  Env env;
  for (int k = 0; k < kThemeCount; ++k)
    for (int m = 0; m < kModeCount; ++m)
      for (bool perf : {false, true}) CHECK(Opaque(Resolve(static_cast<ThemeKind>(k), static_cast<SystemMode>(m), env, perf).look.popup));
  CHECK(Opaque(hp2style::Look{}.popup));  // and the default look
}

TEST(system_theme_follows_the_mode_and_the_accent) {
  Env env;
  env.accent = 0xFF2E7D32;
  env.systemLight = true;
  Theme t = Resolve(ThemeKind::System, SystemMode::Auto, env, false);
  CHECK(!t.dark);
  CHECK_EQ(t.pal.orange, 0xFF2E7D32u);  // the accent is the selection colour
  CHECK_EQ(t.pal.ink, 0xFFF3F3F3u);
  env.systemLight = false;
  t = Resolve(ThemeKind::System, SystemMode::Auto, env, false);
  CHECK(t.dark);
  CHECK_EQ(t.pal.ink, 0xFF202020u);
  t = Resolve(ThemeKind::System, SystemMode::Light, env, false);  // an explicit choice wins over what Windows says
  CHECK(!t.dark);
  env.systemLight = true;
  t = Resolve(ThemeKind::System, SystemMode::Dark, env, false);
  CHECK(t.dark);
  // the mode does not touch the other themes
  CHECK(Resolve(ThemeKind::Game, SystemMode::Light, env, false).dark);
  CHECK(Resolve(ThemeKind::Simple, SystemMode::Light, env, false).dark);
  // dark text on light, light on dark
  CHECK((Resolve(ThemeKind::System, SystemMode::Light, env, false).pal.text & 0xFF) < 0x80);
  CHECK((Resolve(ThemeKind::System, SystemMode::Dark, env, false).pal.text & 0xFF) > 0x80);
}

TEST(apply_writes_the_live_palette_and_look) {
  const Env env;
  Apply(Resolve(ThemeKind::System, SystemMode::Dark, env, true));
  CHECK(hp2style::look.kind == hp2style::LookKind::System);
  CHECK(hp2style::look.performance);
  CHECK_EQ(hp2style::pal.orange, 0xFF0078D4u);
  Apply(ThemeAt(ThemeKind::Game));  // (back to the default for the other checks)
  CHECK_EQ(hp2style::pal.orange, col::orange);
  CHECK(!hp2style::look.flat);
}

TEST(button_weights_have_distinct_valid_colours_in_every_theme) {
  const Env env;
  for (int k = 0; k < kThemeCount; ++k)
    for (int m = 0; m < kModeCount; ++m)
      for (bool perf : {false, true}) {
        const ButtonColors& b = Resolve(static_cast<ThemeKind>(k), static_cast<SystemMode>(m), env, perf).btn;
        CHECK(Opaque(b.primaryFill) && Opaque(b.primaryEdge) && Opaque(b.primaryText));
        CHECK(Opaque(b.dangerFill) && Opaque(b.dangerEdge));
        CHECK(b.secondaryFill != 0 && b.secondaryEdge != 0);
        CHECK(b.primaryFill != b.secondaryFill && b.primaryFill != b.dangerFill && b.secondaryFill != b.dangerFill);
        CHECK(b.primaryEdge != b.secondaryEdge && b.dangerEdge != b.secondaryEdge && b.dangerEdge != b.primaryEdge);
        CHECK(b.primaryFill != b.primaryText);
        if (perf) CHECK(Opaque(b.secondaryFill) && Opaque(b.secondaryEdge));
      }
  // Simple copies the colours of Game
  CHECK_EQ(ThemeAt(ThemeKind::Simple).btn.primaryFill, ThemeAt(ThemeKind::Game).btn.primaryFill);
  CHECK(ThemeAt(ThemeKind::System).btn.primaryFill != ThemeAt(ThemeKind::Game).btn.primaryFill);
}

TEST(flatten_and_mix) {
  CHECK_EQ(Flatten(0xFF123456, 0xFF000000), 0xFF123456u);
  CHECK_EQ(Flatten(0x00123456, 0xFF204060), 0xFF204060u);
  CHECK_EQ(Flatten(0x80FFFFFF, 0xFF000000), 0xFF808080u);
  CHECK_EQ(Mix(0xFF000000, 0xFFFFFFFF, 0.0f), 0xFF000000u);
  CHECK_EQ(Mix(0xFF000000, 0xFFFFFFFF, 1.0f), 0xFFFFFFFFu);
}

TEST(ini_names_round_trip) {
  for (int k = 0; k < kThemeCount; ++k) {
    ThemeKind out = ThemeKind::Game;
    CHECK(ParseTheme(ThemeKey(static_cast<ThemeKind>(k)), out));
    CHECK_EQ(static_cast<int>(out), k);
    CHECK(std::wstring(ThemeAt(static_cast<ThemeKind>(k)).key) == ThemeKey(static_cast<ThemeKind>(k)));
  }
  for (int m = 0; m < kModeCount; ++m) {
    SystemMode out = SystemMode::Auto;
    CHECK(ParseMode(ModeKey(static_cast<SystemMode>(m)), out));
    CHECK_EQ(static_cast<int>(out), m);
  }
  ThemeKind k;
  SystemMode m;
  CHECK(!ParseTheme(L"neon", k));
  CHECK(!ParseMode(L"", m));
}

MINITEST_MAIN()
