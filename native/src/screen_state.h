// Which screen the game is on, from its own front-end screen list in EE RAM (read once per refresh by main.cpp): the current
// screen's name ("Select Car", "Pause Menu", ...). The renderer's 16:9 menu placement asks this first and falls back to its
// picture heuristics when the name says nothing. Verified at runtime: list u32 @0x003305A4 -> current = [list+0x19C] ->
// descriptor = [cur+0x10] -> name char* = [desc+0x08].
#pragma once

#include <cstdint>
#include <cstring>

namespace screenstate {

inline std::uint32_t Hash(const char* s) {  // FNV-1a; 0 for no screen
  if (!s || !*s) return 0;
  std::uint32_t h = 2166136261u;
  for (; *s; ++s) h = (h ^ static_cast<std::uint8_t>(*s)) * 16777619u;
  return h ? h : 1u;
}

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
