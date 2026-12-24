// TEST-ONLY autopilot (ADR 0049): the line to drive, made from what the game itself has in RAM. Read-only: nothing here can
// write guest memory (the RAM is a const view).
//
// Two things are read:
//   - the road: the track's slice arrays (112-byte records: position, width at +24, distance along the array at +40). They hold
//     every road of the track, shortcuts and unused branches included, in no race order.
//   - the race's route: the chunk 0x00034149 the player's car points into (20-byte records x, y, -1, -1, distance), one point
//     every 40 to 100 m, in race order. It is for progress, not for driving: at a fork it runs between the two roads.
// MatchRoute puts the two together: for every route point the road points near it are candidates, and the chain of candidates
// whose road distances agree best with the route's own distances wins (map matching).
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace autopilot {

struct Vec {
  float x = 0, y = 0, z = 0;
};

struct Ram {
  const std::uint8_t* data = nullptr;
  std::size_t size = 0;
  template <class T>
  T Read(std::uint32_t address) const {  // 0 outside the RAM
    const std::size_t at = address & 0x1FFFFFFFu;
    T value{};
    if (data && at + sizeof(T) <= size) std::memcpy(&value, data + at, sizeof(T));
    return value;
  }
};

// The line, resampled: a point every kSpacing metres. closed: a lap (the last point leads back to the first).
inline constexpr float kSpacing = 4.0f;
struct Line {
  std::vector<Vec> p;
  bool closed = false;
  float Length() const { return static_cast<float>(p.size()) * kSpacing; }
};

struct Route {
  std::vector<Vec> points;  // z is not in the route
  bool closed = false;
};

// The player's car structure (world list, checked against the player's own position), or 0.
std::uint32_t PlayerCar(const Ram& ram);
std::vector<std::vector<Vec>> RoadArrays(const Ram& ram);
Route RaceRoute(const Ram& ram);
Line MatchRoute(const std::vector<std::vector<Vec>>& roads, const Route& route, std::string* report);
// All three; false with the reason in `report` when the game has no route or road to offer.
bool BuildLine(const Ram& ram, Line& line, std::string& report);

// Player 1's body in the running race.
inline constexpr std::uint32_t kPosition = 0x002D6570, kVelocity = 0x002D64C0, kSide = 0x002D6580;

}  // namespace autopilot
