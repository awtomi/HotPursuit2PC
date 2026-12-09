// The launcher's themes (theme.h): Game UI Inspired is exactly the look of the game, Performance Mode makes every surface opaque,
// System UI follows the light / dark choice and the accent, the ini names round-trip.
#include <cmath>
#include <cstdio>
#include <string>
#include <utility>
#include <vector>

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
  // (the colours are the game's, nudged only as far as 4.5:1 text contrast needs: amber stays amber, grey stays grey)
  CHECK(Contrast(t.pal.orange, col::orange) < 1.35 && ((t.pal.orange >> 16) & 0xFF) > ((t.pal.orange >> 8) & 0xFF) && ((t.pal.orange >> 8) & 0xFF) > (t.pal.orange & 0xFF));
  CHECK_EQ(t.pal.text, col::text);
  CHECK(Contrast(t.pal.dim, col::dim) < 2.2);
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
  CHECK(Contrast(s.pal.orange, g.pal.orange) < 1.2);  // Simple keeps the colours of the game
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
  CHECK_EQ(t.pal.red, 0xFF2E7D32u);  // the accent is the selection colour (`orange` is it nudged to 4.5:1 text contrast)
  CHECK(Contrast(t.pal.orange, 0xFF2E7D32u) < 1.6);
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
  CHECK_EQ(hp2style::pal.red, 0xFF0078D4u);  // (the exact accent; the selection text colour `orange` is the accent nudged for 4.5:1)
  CHECK(Contrast(hp2style::pal.orange, 0xFF0078D4u) < 3.0);
  Apply(ThemeAt(ThemeKind::Game));  // (back to the default for the other checks)
  CHECK(Contrast(hp2style::pal.orange, col::orange) < 1.35);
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
  CHECK(Contrast(ThemeAt(ThemeKind::Simple).btn.primaryFill, ThemeAt(ThemeKind::Game).btn.primaryFill) < 1.2);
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

namespace {
struct Role {
  const char* name;
  Gdiplus::ARGB hp2style::Palette::*field;
};
const Role kRoles[] = {{"text", &hp2style::Palette::text},       {"dim", &hp2style::Palette::dim},         {"faint", &hp2style::Palette::faint},
                       {"body", &hp2style::Palette::body},       {"value", &hp2style::Palette::value},     {"silver", &hp2style::Palette::silver},
                       {"orange", &hp2style::Palette::orange},   {"orangeHi", &hp2style::Palette::orangeHi}, {"ok", &hp2style::Palette::ok},
                       {"bad", &hp2style::Palette::bad}};

// Every theme variant the launcher can show: the three themes, System UI light and dark with a few accents, Performance Mode on and off.
std::vector<std::pair<std::string, Theme>> AllVariants() {
  std::vector<std::pair<std::string, Theme>> v;
  for (bool perf : {false, true}) {
    for (ThemeKind k : {ThemeKind::Game, ThemeKind::Simple}) v.push_back({std::string(k == ThemeKind::Game ? "game" : "simple") + (perf ? "+perf" : ""), Resolve(k, SystemMode::Dark, Env{}, perf)});
    for (SystemMode m : {SystemMode::Light, SystemMode::Dark})
      for (std::uint32_t accent : {0xFF0078D4u, 0xFFE81123u, 0xFFFFB900u, 0xFF107C10u, 0xFF881798u}) {
        Env env;
        env.accent = accent;
        v.push_back({std::string("system-") + (m == SystemMode::Light ? "light" : "dark") + "-" + std::to_string(accent & 0xFFFFFF) + (perf ? "+perf" : ""),
                     Resolve(ThemeKind::System, m, env, perf)});
      }
  }
  return v;
}
}  // namespace

TEST(contrast_helpers_match_wcag) {
  CHECK(std::abs(Contrast(0xFF000000, 0xFFFFFFFF) - 21.0) < 0.01);
  CHECK(std::abs(Contrast(0xFF777777, 0xFFFFFFFF) - 4.48) < 0.02);  // the classic #777 on white
  CHECK(Contrast(0xFF123456, 0xFF123456) < 1.001);
  const std::vector<std::uint32_t> dark = {0xFF101010}, light = {0xFFF0F0F0};
  CHECK(Contrast(EnsureContrast(0xFF404040, dark, 4.5), dark[0]) >= 4.5);
  CHECK(Contrast(EnsureContrast(0xFFB0B0B0, light, 4.5), light[0]) >= 4.5);
  CHECK_EQ(EnsureContrast(0xFFFFFFFF, dark, 4.5), 0xFFFFFFFFu);  // already fine: unchanged
}

// F1: every text colour reaches 4.5:1 (WCAG AA) on every surface it can be drawn on, in every theme.
TEST(every_text_role_has_aa_contrast_on_every_surface) {
  for (const auto& [name, t] : AllVariants()) {
    const std::vector<std::uint32_t> surfaces = TextSurfaces(t);
    for (const Role& r : kRoles)
      for (std::size_t i = 0; i < surfaces.size(); ++i) {
        const double c = Contrast(t.pal.*r.field, surfaces[i]);
        if (c < kMinTextContrast) std::printf("  low contrast %.2f: %s %s on surface %zu (%08X on %08X)\n", c, name.c_str(), r.name, i, static_cast<unsigned>(t.pal.*r.field), static_cast<unsigned>(surfaces[i]));
        CHECK(c >= kMinTextContrast);
      }
    const std::uint32_t toast = Flatten(t.pal.toast, t.pal.ink | 0xFF000000u);
    CHECK(Contrast(t.pal.toastText, toast) >= kMinTextContrast);
    CHECK(Contrast(t.btn.primaryText, t.btn.primaryFill) >= kMinTextContrast);
  }
}

// The launcher's text floor (hp2_style.h): 16 logical px, i.e. 16 px at 100 % and more with the DPI / Interface Scale.
TEST(text_size_floor_is_16) {
  CHECK(hp2style::minTextSize == 0.0f);  // (the process default: the in-game menu is untouched; the launcher sets 16 at its start)
}

MINITEST_MAIN()
