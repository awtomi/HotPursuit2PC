// TEST-ONLY autopilot (ADR 0049): steering logic. Pure: a line and the car's state in, pad controls out. Stepped once per
// refresh (59.94 per second of game time).
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

#include "road.h"

namespace autopilot {

struct CarState {
  float x = 0, y = 0, z = 0;
  float fx = 1, fy = 0;  // where the nose points (unit)
  float vx = 0, vy = 0;  // m/s
};

enum class Mode { Follow, Rejoin, Turn, Reverse };

struct Controls {
  bool throttle = false, brake = false;  // brake held at a standstill is reverse
  float left = 0;                        // steering: +1 full left, -1 full right
  Mode mode = Mode::Follow;
};

// stick byte: 0 full left, 0x7F centre, 0xFF full right
inline std::uint8_t StickByte(float left) { return static_cast<std::uint8_t>(std::clamp(127.0f - left * 127.0f, 0.0f, 255.0f)); }

// Signed angle from a to b, positive to the left.
inline float Angle(float ax, float ay, float bx, float by) { return std::atan2(ax * by - ay * bx, ax * bx + ay * by); }

class Driver {
 public:
  static constexpr float kStep = 1001.0f / 60000.0f;
  static constexpr float kTopSpeed = 90.0f, kLateral = 15.0f, kBraking = 11.0f;  // m/s, m/s2
  static constexpr float kOffRoad = 14.0f;                                        // metres from the line
  static constexpr int kStuckSteps = 90, kStartGrace = 300, kReverseSteps = 90;

  void Reset() { *this = Driver(); }

  // the car is meant to stand (parked, paused, an arrest's camera): standing is not being stuck
  void Rest() { slow_ = idle_ = reverse_ = 0; }
  float Off() const { return off_; }
  float Along() const { return static_cast<float>(at_) * kSpacing; }
  int Stucks() const { return stucks_; }
  int Spins() const { return spins_; }
  int OffRoads() const { return offRoads_; }
  int Laps() const { return laps_; }
  float Limit() const { return limit_; }

  Controls Step(const Line& line, const CarState& car) {
    Controls out;
    if (line.p.size() < 2) return out;
    Locate(line, car);
    const float speed = std::hypot(car.vx, car.vy);
    const float forward = car.vx * car.fx + car.vy * car.fy;
    ++age_;

    const bool offRoad = off_ > kOffRoad;
    if (offRoad && !wasOff_) ++offRoads_;
    wasOff_ = offRoad ? true : (off_ < kOffRoad * 0.7f ? false : wasOff_);

    // what to aim at: further on the faster; back to the line soon when off it
    const float look = offRoad ? 14.0f : std::clamp(9.0f + speed * 0.5f, 9.0f, 55.0f);
    const Vec target = Point(line, static_cast<int>(look / kSpacing));
    const float error = Angle(car.fx, car.fy, target.x - car.x, target.y - car.y);
    const float steer = std::clamp(error * 2.5f, -1.0f, 1.0f);

    limit_ = SpeedLimit(line, speed);
    if (offRoad) limit_ = std::min(limit_, 20.0f);

    // stuck: (nearly) standing although it is being driven
    const bool racingLongEnough = age_ > kStartGrace;
    slow_ = speed < 2.0f && reverse_ == 0 && racingLongEnough ? slow_ + 1 : 0;
    // no way forward along the line for a long time (circling, or pinned while still rolling)
    if (Along() > best_ + 20.0f || Along() + 200.0f < best_) {
      best_ = Along();
      idle_ = 0;
    } else if (racingLongEnough && reverse_ == 0) {
      ++idle_;
    }
    if (slow_ > kStuckSteps || idle_ > 60 * 12) {
      ++stucks_;
      // the second time at the same place: back further, and the third time with the wheel the other way
      repeat_ = std::fabs(Along() - stuckAt_) < 30.0f ? repeat_ + 1 : 0;
      stuckAt_ = Along();
      reverse_ = kReverseSteps + 45 * std::min(repeat_, 3);
      reverseSide_ = repeat_ % 3 == 2 ? -1.0f : 1.0f;
      slow_ = 0;
      idle_ = 0;
    }

    const bool wrongWay = std::fabs(error) > 2.0f;
    if (wrongWay && !wasWrong_) ++spins_;
    wasWrong_ = wrongWay ? true : (std::fabs(error) < 1.0f ? false : wasWrong_);

    if (reverse_ > 0) {
      --reverse_;
      out.mode = Mode::Reverse;
      out.brake = true;
      // backwards the wheel turns the nose the other way; so the opposite lock brings the nose to the target
      out.left = std::clamp(-steer * reverseSide_, -1.0f, 1.0f);
      return out;
    }
    if (wrongWay) {  // spun: stop, then turn round on the throttle (a wall on the way shows as stuck: reverse)
      out.mode = Mode::Turn;
      out.left = error > 0 ? 1.0f : -1.0f;
      if (forward > 9.0f)
        out.brake = true;
      else
        out.throttle = true;
      return out;
    }
    out.mode = offRoad ? Mode::Rejoin : Mode::Follow;
    out.left = steer;
    // sliding or rolling backwards with the throttle down only digs in: brake first
    if (forward < -3.0f) {
      out.throttle = true;
    } else if (speed > limit_ + 2.0f || (std::fabs(error) > 1.0f && speed > 15.0f)) {
      out.brake = true;
    } else {
      out.throttle = true;
    }
    return out;
  }

 private:
  Vec Point(const Line& line, int ahead) const {
    const int n = static_cast<int>(line.p.size());
    int i = at_ + ahead;
    i = line.closed ? ((i % n) + n) % n : std::clamp(i, 0, n - 1);
    if (!line.closed && at_ + ahead >= n) {  // past the end of a point-to-point line: straight on
      const Vec &a = line.p[static_cast<std::size_t>(n - 6 > 0 ? n - 6 : 0)], &b = line.p[static_cast<std::size_t>(n - 1)];
      const float len = std::max(0.001f, std::hypot(b.x - a.x, b.y - a.y)), more = static_cast<float>(at_ + ahead - n + 1) * kSpacing;
      return {b.x + (b.x - a.x) / len * more, b.y + (b.y - a.y) / len * more, b.z};
    }
    return line.p[static_cast<std::size_t>(i)];
  }

  // The nearest point of the line: near the last one (so a crossing does not switch roads), anywhere if that is far away.
  void Locate(const Line& line, const CarState& car) {
    const int n = static_cast<int>(line.p.size());
    const auto distance = [&](int i) {
      const Vec& p = line.p[static_cast<std::size_t>(i)];
      const float dz = (p.z - car.z) * 3.0f;
      return (p.x - car.x) * (p.x - car.x) + (p.y - car.y) * (p.y - car.y) + dz * dz;
    };
    int best = -1;
    float bestD = 1e30f;
    if (at_ >= 0) {
      for (int k = -8; k <= 40; ++k) {
        const int i = line.closed ? ((at_ + k) % n + n) % n : std::clamp(at_ + k, 0, n - 1);
        if (const float d = distance(i); d < bestD) {
          bestD = d;
          best = i;
        }
      }
    }
    if (best < 0 || bestD > 45.0f * 45.0f) {
      for (int i = 0; i < n; ++i)
        if (const float d = distance(i); d < bestD) {
          bestD = d;
          best = i;
        }
    }
    if (line.closed && at_ > n * 3 / 4 && best < n / 4) ++laps_;
    at_ = best;
    const Vec& p = line.p[static_cast<std::size_t>(at_)];
    off_ = std::hypot(p.x - car.x, p.y - car.y);
  }

  // The bends within braking distance, each as the speed still allowed here.
  float SpeedLimit(const Line& line, float speed) const {
    constexpr int kChord = static_cast<int>(20.0f / kSpacing);
    float limit = kTopSpeed;
    const int far = static_cast<int>((40.0f + speed * speed / (2.0f * kBraking) * 1.2f) / kSpacing);
    for (int i = 0; i < far; i += 2) {
      const Vec a = Point(line, i), b = Point(line, i + kChord), c = Point(line, i + 2 * kChord);
      const float bend = std::fabs(Angle(b.x - a.x, b.y - a.y, c.x - b.x, c.y - b.y));
      if (bend < 0.03f) continue;
      const float corner = std::sqrt(kLateral * 20.0f / bend);
      limit = std::min(limit, std::sqrt(corner * corner + 2.0f * kBraking * static_cast<float>(i) * kSpacing));
    }
    return limit;
  }

  int at_ = -1, age_ = 0, slow_ = 0, idle_ = 0, reverse_ = 0, repeat_ = 0, stucks_ = 0, spins_ = 0, offRoads_ = 0, laps_ = 0;
  float off_ = 0, limit_ = kTopSpeed, best_ = 0, stuckAt_ = -1000, reverseSide_ = 1;
  bool wasOff_ = false, wasWrong_ = false;
};

}  // namespace autopilot
