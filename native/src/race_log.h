// What was played, for the log (C3): one line when a race starts and one when it ends. Pure logic; main.cpp feeds it the race flag
// (RaceInputActive: 1 only while driving), the front-end screen names and the disc files the game reads. A race starts when the flag
// first rises and ends when a front-end screen other than the pause menu shows up; that screen's name says how it ended. A restart
// from the pause menu without such a screen stays the same race. Not read from the game (no known address): player car, weather,
// players, position.
#pragma once

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace racelog {

// The Z fileset's name hash (docs/dump-analysis.md 3.2): the path upper case, with '\' separators.
constexpr std::uint32_t NameHash(std::string_view path) {
  std::uint32_t h = 0xFFFFFFFFu;
  for (const char c : path) h = h * 33u + static_cast<std::uint8_t>(c);
  return h;
}

// The car folders under CARS\ on the disc.
inline constexpr const char* kCars[] = {
    "4DR_SEDAN",   "4DR_SEDAN02", "911TURBO",  "AMBULANCE", "BARCHETTA", "BMWM5",    "BMWM5COP",  "BMWZ8",      "BUS",        "CARRERAGT",
    "CHALLENGE",   "CL55AMG",     "CLK_GTR",   "CORVETTE",  "CORVETTECOP", "COUPE",  "CROWNVIC",  "DIABLO",     "ELISE",      "F50",
    "FIRETRUCK",   "HATCHBACK",   "HATCHBACK02", "HOLDEN",  "JAGUAR",    "LAMBOCOP", "MCLAREN",   "MCLARENLM",  "MINIVAN",    "MURCIELAGO"};

struct Named {
  std::uint32_t hash = 0;
  bool car = false;
  std::string name;  // track number, or car folder
};

// Every disc file that names a track or a car.
inline std::vector<Named> NamedFiles() {
  std::vector<Named> out;
  for (int n = 0; n < 100; ++n)
    for (const char* ext : {"LZC", "BUN"}) {
      char path[48], number[8];
      std::snprintf(path, sizeof path, "TRACKS\\TRACKB%02d.%s", n, ext);
      std::snprintf(number, sizeof number, "%02d", n);
      out.push_back({NameHash(path), false, number});
    }
  for (const char* car : kCars)
    for (const char* ext : {"LZC", "BIN"}) out.push_back({NameHash(std::string("CARS\\") + car + "\\GEOMETRY." + ext), true, car});
  return out;
}

class Tracker {
 public:
  void File(bool car, const std::string& name) {
    if (car) cars_.insert(name);
    else track_ = name;
  }
  // Once per refresh. `screen`: the front-end screen's name ("" none); `frames`: frames the game has finished so far. Returns a log
  // line, or an empty string.
  std::string Tick(bool racing, std::string_view screen, std::uint64_t vblank, std::uint64_t frames, bool sixty) {
    const bool menu = !screen.empty() && !screen.starts_with("Pause");
    if (racing_) {
      if (racing) ++driven_;
      else if (menu) return End("ended on screen \"" + std::string(screen) + "\"", vblank, frames);
      return {};
    }
    if (menu && (screens_.empty() || screens_.back() != screen)) {  // the last four screens before a race name the mode
      screens_.emplace_back(screen);
      if (screens_.size() > 4) screens_.erase(screens_.begin());
    }
    if (!racing) return {};
    racing_ = true;
    startVblank_ = vblank;
    startFrames_ = frames;
    driven_ = 0;
    return "race: start, track " + (track_.empty() ? std::string("?") : track_) + ", frame rate " + (sixty ? "60" : "30") +
           ", car files read " + Join(cars_) + ", screens before " + Join(screens_) + Stamp(vblank);
  }
  // The run ends: the race that was on, if any.
  std::string Finish(std::uint64_t vblank, std::uint64_t frames) {
    return racing_ ? End("the run ended during the race", vblank, frames) : std::string();
  }

 private:
  template <class C>
  static std::string Join(const C& items) {
    std::string s;
    for (const std::string& i : items) s += (s.empty() ? "" : ", ") + i;
    return "[" + s + "]";
  }
  static std::string Stamp(std::uint64_t vblank) {
    char text[48];
    std::snprintf(text, sizeof text, " (game second %.1f)", static_cast<double>(vblank) * 1001.0 / 60000.0);
    return text;
  }
  std::string End(const std::string& reason, std::uint64_t vblank, std::uint64_t frames) {
    racing_ = false;
    cars_.clear();
    screens_.clear();
    const double total = static_cast<double>(vblank - startVblank_) * 1001.0 / 60000.0;
    char text[240];
    std::snprintf(text, sizeof text, "race: end, track %s, %s; %.1f s of driving, %.1f s in all, %.1f frames per game second",
                  track_.empty() ? "?" : track_.c_str(), reason.c_str(), static_cast<double>(driven_) * 1001.0 / 60000.0, total,
                  total > 0 ? static_cast<double>(frames - startFrames_) / total : 0.0);
    return text + Stamp(vblank);
  }

  std::string track_;
  std::set<std::string> cars_;
  std::vector<std::string> screens_;
  std::uint64_t startVblank_ = 0, startFrames_ = 0, driven_ = 0;
  bool racing_ = false;
};

}  // namespace racelog
