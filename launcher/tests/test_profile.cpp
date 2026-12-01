// The profiles (profile.h): the PS2 values, what stays the player's, and that switching loses nothing.
#include "minitest.h"
#include "profile.h"

using namespace profiles;

namespace {
Values Mine() {
  Values v;
  v.set.resolution = 4;
  v.set.frameRate = 1;
  v.set.filter = 0;
  v.set.aspect = 0;
  v.set.sideBars = 1;
  v.set.hudEdges = 1;
  v.set.letterboxWide = 1;
  v.set.aniso = 4;
  v.set.sharpen = 2;
  v.set.scanlines = 1;
  v.set.antialias = 1;
  v.set.language = 3;
  v.set.padLayout = 1;
  v.set.fullscreen = 0;
  v.set.vsync = 0;
  v.set.renderer = 1;
  v.set.mouseMenus = 0;
  v.hdTextures = 1;
  v.textSharp = 1;
  return v;
}
}  // namespace

TEST(ps2_profile_values) {
  const Values p = Ps2(Mine());
  CHECK_EQ(p.set.aspect, 1);       // 4:3
  CHECK_EQ(p.set.resolution, 0);   // 1x
  CHECK_EQ(p.set.frameRate, 0);    // 30 fps
  CHECK_EQ(p.set.filter, 1);       // bilinear
  CHECK_EQ(p.set.sharpen, 0);
  CHECK_EQ(p.set.scanlines, 0);
  CHECK_EQ(p.set.antialias, 0);
  CHECK_EQ(p.set.aniso, 0);
  CHECK_EQ(p.set.sideBars, 0);
  CHECK_EQ(p.set.hudEdges, 0);
  CHECK_EQ(p.set.letterboxWide, 0);
  CHECK_EQ(p.hdTextures, 0);
  CHECK_EQ(p.textSharp, 0);
}

TEST(ps2_profile_keeps_the_players_language_controls_display_and_vsync) {
  const Values m = Mine(), p = Ps2(m);
  CHECK_EQ(p.set.language, m.set.language);
  CHECK_EQ(p.set.padLayout, m.set.padLayout);
  CHECK_EQ(p.set.fullscreen, m.set.fullscreen);
  CHECK_EQ(p.set.vsync, m.set.vsync);
  CHECK_EQ(p.set.renderer, m.set.renderer);
  CHECK_EQ(p.set.mouseMenus, m.set.mouseMenus);
}

TEST(locked_rows_are_exactly_the_controlled_fields) {
  CHECK(Controlled(&ui::Settings::resolution));
  CHECK(Controlled(&ui::Settings::aspect));
  CHECK(Controlled(&ui::Settings::frameRate));
  CHECK(Controlled(&ui::Settings::antialias));
  CHECK(!Controlled(&ui::Settings::language));
  CHECK(!Controlled(&ui::Settings::padLayout));
  CHECK(!Controlled(&ui::Settings::fullscreen));
  CHECK(!Controlled(&ui::Settings::vsync));
  // and nothing else changes: the fields outside the list are identical after Ps2()
  const Values m = Mine(), p = Ps2(m);
  int ui::Settings::* const others[] = {&ui::Settings::renderer,  &ui::Settings::fullscreen, &ui::Settings::vsync,     &ui::Settings::language,
                                         &ui::Settings::padLayout, &ui::Settings::hdFilter,   &ui::Settings::autoResolution, &ui::Settings::mouseMenus};
  for (int ui::Settings::* f : others) {
    CHECK(!Controlled(f));
    CHECK_EQ(m.set.*f, p.set.*f);
  }
}

TEST(switching_to_ps2_and_back_loses_nothing) {
  const Values mine = Mine();
  Values live = mine;
  const Values saved = live;               // leaving Enhanced keeps the settings (launcher.ini [profile_enhanced])
  live = With(live, Ps2(live));            // PS2 in force
  CHECK(SameControlled(live, Ps2(mine)));
  live.set.vsync = 1;                      // the player changes an unlocked option while PS2 is on
  live.set.language = 2;
  live = With(live, saved);                // back to Enhanced
  CHECK(SameControlled(live, mine));       // every picture option is as it was
  CHECK_EQ(live.set.vsync, 1);             // what is not part of a profile follows the player
  CHECK_EQ(live.set.language, 2);
  CHECK_EQ(live.set.resolution, 4);
  CHECK_EQ(live.hdTextures, 1);
  CHECK(!SameControlled(Ps2(mine), mine));
}

MINITEST_MAIN()
