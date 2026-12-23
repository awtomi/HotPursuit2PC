// What was played, for the log (C3): one line when a race starts and one when it ends. Pure logic; main.cpp feeds it the game's
// state (docs/research/2026-11-29-opus/screen-id.md: GAMEFLOW u32 @0x003305C4, RCSTATE u32 @[0x00330218]+0), the front-end screen
// names and the disc files the game reads. Not read from the game (no known address): player car, weather, players, position, and
// whether a finished race was an arrest.
#pragma once

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace racelog {

constexpr std::uint32_t kGameflowRacing = 6, kGameflowLoadingCommon = 4;
constexpr std::uint32_t kRcFlyby = 1, kRcPreRace = 2, kRcRacing = 3, kRcPostRace = 7;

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
  void Screen(const std::string& name) {  // the last four front-end screens before a race name the mode
    if (racing_ || name.empty() || name.starts_with("Pause") || (!screens_.empty() && screens_.back() == name)) return;
    screens_.push_back(name);
    if (screens_.size() > 4) screens_.erase(screens_.begin());
  }
  // Once per refresh. `frames`: frames the game has finished so far. Returns a log line, or an empty string.
  std::string Tick(std::uint32_t gameflow, std::uint32_t rc, std::uint64_t vblank, std::uint64_t frames, bool sixty) {
    if (gameflow == kGameflowLoadingCommon && lastFlow_ != kGameflowLoadingCommon) cars_.clear();  // (car previews of the menus)
    lastFlow_ = gameflow;
    if (!racing_) {
      if (gameflow != kGameflowRacing || rc != kRcRacing) return {};
      racing_ = true;
      finished_ = false;
      startVblank_ = vblank;
      startFrames_ = frames;
      driven_ = 0;
      std::string line = "race: start, track " + (track_.empty() ? std::string("?") : track_) + ", frame rate " + (sixty ? "60" : "30") +
                         ", cars loaded " + Join(cars_) + ", screens before " + Join(screens_) + Stamp(vblank);
      return line;
    }
    if (rc == kRcRacing) ++driven_;
    if (rc == kRcPostRace) finished_ = true;
    if (gameflow != kGameflowRacing) return End(finished_ ? "finished" : "left before the finish", vblank, frames);
    if (rc == kRcFlyby || rc == kRcPreRace) return End(finished_ ? "finished, then restarted" : "restarted", vblank, frames);
    return {};
  }
  // The run ends: the race that was on, if any.
  std::string Finish(std::uint64_t vblank, std::uint64_t frames) {
    return racing_ ? End(finished_ ? "finished" : "the run ended during the race", vblank, frames) : std::string();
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
  std::string End(const char* reason, std::uint64_t vblank, std::uint64_t frames) {
    racing_ = false;
    const double total = static_cast<double>(vblank - startVblank_) * 1001.0 / 60000.0;
    char text[200];
    std::snprintf(text, sizeof text, "race: end, track %s, %s; %.1f s of race time, %.1f s in all, %.1f frames per game second",
                  track_.empty() ? "?" : track_.c_str(), reason, static_cast<double>(driven_) * 1001.0 / 60000.0, total,
                  total > 0 ? static_cast<double>(frames - startFrames_) / total : 0.0);
    return text + Stamp(vblank);
  }

  std::string track_;
  std::set<std::string> cars_;
  std::vector<std::string> screens_;
  std::uint32_t lastFlow_ = 0;
  std::uint64_t startVblank_ = 0, startFrames_ = 0, driven_ = 0;
  bool racing_ = false, finished_ = false;
};

}  // namespace racelog
