// Which screen the game is on, from its own front-end screen list in EE RAM: the current screen's name ("Select Car", "Pause
// Menu", ...). The renderer's 16:9 menu placement asks this first and falls back to its picture heuristics when the name says
// nothing. Verified at runtime: list u32 @0x003305A4 -> current = [list+0x19C] -> descriptor = [cur+0x10] -> name char* =
// [desc+0x08]. A change goes to the renderer in the GS command queue (gs::ScreenName), so it is in order with the drawing:
// at the refresh, from the next frame on, except where the game draws the new screen's first frame before it (DrawsAtOnce).
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace screenstate {

constexpr std::size_t kNameSize = 48;

struct Where { std::uint32_t list, cur; };  // (the chain's first two links, for the log)

// The name out of guest RAM (`size` bytes, addresses masked as the EE's are), "" when there is none; never reads outside it.
inline Where ReadName(const std::uint8_t* ram, std::uint32_t size, char (&name)[kNameSize]) {
  const auto at = [](std::uint32_t a) { return a & 0x1FFFFFFFu; };
  const auto ptr = [&](std::uint32_t a) -> std::uint32_t {
    std::uint32_t v = 0;
    if (a && at(a) + 4u <= size) std::memcpy(&v, ram + at(a), 4);
    return v;
  };
  const std::uint32_t list = ptr(0x003305A4), cur = list ? ptr(list + 0x19C) : 0, desc = cur ? ptr(cur + 0x10) : 0, namep = desc ? ptr(desc + 8) : 0;
  std::memset(name, 0, kNameSize);
  for (std::uint32_t i = 0; namep && i + 1 < kNameSize && at(namep + i) < size; ++i) {
    const char c = static_cast<char>(ram[at(namep + i)]);
    if (c == 0) break;
    name[i] = c >= 32 && c < 127 ? c : '?';
  }
  return {list, cur};
}

// The screen changes whose first new frame the game draws in the same refresh in which it changes screen (measured, report
// 101): their name is handed on at that drawing DMA. Every other change waits for the refresh, because there the game may
// still draw the old screen once more after changing (main menu -> Cops Off, Pre Race Stats -> loading).
inline bool DrawsAtOnce(const char* from, const char* to) { return std::strcmp(from, "Select Car") == 0 && std::strcmp(to, "Select Track") == 0; }

// The last name handed on. Take is true when `s` is to be handed on now (and remembers it): it differs from the last one and
// either this is the refresh or the change DrawsAtOnce. `drawing`: asked at a drawing DMA. Starts at "no screen".
struct LastName {
  char name[kNameSize] = {};
  bool Take(const char* s, bool drawing) {
    if (std::strncmp(name, s, kNameSize - 1) == 0 || (drawing && !DrawsAtOnce(name, s))) return false;
    std::strncpy(name, s, kNameSize - 1);
    return true;
  }
};

inline std::uint32_t Hash(const char* s) {  // FNV-1a; 0 for no screen
  if (!s || !*s) return 0;
  std::uint32_t h = 2166136261u;
  for (; *s; ++s) h = (h ^ static_cast<std::uint8_t>(*s)) * 16777619u;
  return h ? h : 1u;
}

// "Select Car2P" in a 16:9 picture: each half has its own column of colours and block of figures, and only parts of them reach a corner
// of the picture (the colours below row 100 moved out, those above it not), so the whole screen keeps the game's places. Its edges are
// black: no matched side bars either (they showed the cars' colours, mirrored, as a strip beside the black).
inline bool KeepsGamePlaces(std::uint32_t screen) { return screen == Hash("Select Car2P"); }

// The pause menu and its pages ("Pause Menu", "PauseOptions", ...): a menu over the frozen race.
inline bool IsPause(const char* s) { return s && std::strncmp(s, "Pause", 5) == 0; }

// The screens a finished event shows over its replay. They are menus with no panel the renderer could tell them by: taken
// for the race HUD, their pieces at the sides were pushed to the frame's edges ("Memo | ry Card", a points column cut off).
inline bool IsAfterRace(const char* s) {
  static const char* const kNames[] = {"Events Unlocked", "Reward menu", "Race Results", "Best Lap Times", "Best Total Times", "End Game Menu", "Autosave"};
  if (s)
    for (const char* name : kNames)
      if (std::strcmp(s, name) == 0) return true;
  return false;
}

}  // namespace screenstate
