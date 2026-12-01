// The two profiles of the launcher (Home): "Enhanced" is the player's own settings, "PlayStation 2 Native Edition" is a fixed set that
// plays the game as the console showed it (4:3, 480p-like 1x, 30 fps, no HD textures, no filters). The profile switch never loses
// the player's settings: leaving Enhanced keeps them in launcher.ini [profile_enhanced], entering it again brings them back.
// What is not part of a profile and so always follows the player: language, controls, display mode, v-sync, speed units (and
// the renderer, the mouse menus, the launcher's own look).
#pragma once
#include "overlay.h"

namespace profiles {

enum class Kind { Enhanced = 0, Ps2 = 1 };

// What a profile decides: the picture options of ui::Settings and two ini keys of their own.
struct Values {
  ui::Settings set;
  int hdTextures = 1;  // [textures] replace: the HD texture pack is used
  int textSharp = 1;   // [graphics] text_sharp: the sharpened glyph path of the text and UI art
};

// The settings a profile fixes; the pointer-to-member list is the single place that says which rows the PS2 profile locks.
inline constexpr int ui::Settings::* kControlled[] = {
    &ui::Settings::resolution, &ui::Settings::frameRate, &ui::Settings::filter,        &ui::Settings::aspect,   &ui::Settings::sideBars,
    &ui::Settings::hudEdges,   &ui::Settings::aniso,     &ui::Settings::letterboxWide, &ui::Settings::sharpen,  &ui::Settings::scanlines,
    &ui::Settings::antialias};

inline bool Controlled(int ui::Settings::* field) {
  for (int ui::Settings::* f : kControlled)
    if (f == field) return true;
  return false;
}

// The PS2 profile's values over `base` (everything that is not part of a profile is taken from `base`).
inline Values Ps2(const Values& base) {
  Values v = base;
  v.set.aspect = 1;        // 4:3: the game's widescreen patches off, pillarboxed on a wide display
  v.set.resolution = 0;    // 1x, the PS2's own 640x448
  v.set.frameRate = 0;     // 30 frames per second, the original
  v.set.filter = 1;        // bilinear: the closest to a PS2 on a TV
  v.set.sideBars = 0;      // movies and menus keep their original framing (plain black bars)
  v.set.hudEdges = 0;
  v.set.letterboxWide = 0;
  v.set.aniso = 0;
  v.set.sharpen = 0;
  v.set.scanlines = 0;
  v.set.antialias = 0;
  v.hdTextures = 0;
  v.textSharp = 0;
  return v;
}

// `live` with the controlled values of `profile` (what switching to that profile does to the settings in force).
inline Values With(const Values& live, const Values& profile) {
  Values v = live;
  for (int ui::Settings::* f : kControlled) v.set.*f = profile.set.*f;
  v.hdTextures = profile.hdTextures;
  v.textSharp = profile.textSharp;
  return v;
}

inline bool SameControlled(const Values& a, const Values& b) {
  for (int ui::Settings::* f : kControlled)
    if (a.set.*f != b.set.*f) return false;
  return a.hdTextures == b.hdTextures && a.textSharp == b.textSharp;
}

}  // namespace profiles
