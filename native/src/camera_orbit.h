// Orbit camera (ADR 0041): pure logic, header only. The right stick moves an (yaw, pitch) offset with a dead zone, a response
// curve, a pitch clamp and a smooth return behind the car after an idle time; Orbit() turns the game's camera pose about its
// look-at target by that offset. The game is Z-up; angles are radians.
#pragma once
#include <algorithm>
#include <cmath>

namespace camorbit {

constexpr float kPi = 3.14159265358979f;
constexpr float kDeg = kPi / 180.0f;

struct Config {
  bool enabled = false;
  bool invertY = false;
  float yawSpeed = 140.0f * kDeg;     // rad/s at full deflection
  float pitchSpeed = 80.0f * kDeg;
  float deadzone = 0.15f;             // of the stick's travel
  float expo = 1.6f;                  // response: |v|^expo past the dead zone
  float pitchMin = -12.0f * kDeg;     // relative to the game's own pitch
  float pitchMax = 55.0f * kDeg;
  float minElevation = 3.0f * kDeg;   // absolute: the camera never goes below this angle over the target's horizontal plane
  float maxElevation = 80.0f * kDeg;
  float recenterDelay = 2.0f;         // s without stick input before the view eases back behind the car
  float recenterRate = 4.0f;          // 1/s of the exponential return
};

struct State {
  float yaw = 0, pitch = 0, idle = 0;
  bool active() const { return std::fabs(yaw) > 1e-4f || std::fabs(pitch) > 1e-4f; }
};

// One stick axis (-1..1) past the dead zone, rescaled to start at 0, with the response curve.
inline float Shape(float v, const Config& c) {
  const float a = std::fabs(v);
  if (a <= c.deadzone) return 0.0f;
  const float n = std::min(1.0f, (a - c.deadzone) / (1.0f - c.deadzone));
  return std::copysign(std::pow(n, c.expo), v);
}

inline float WrapPi(float a) {
  a = std::fmod(a + kPi, 2.0f * kPi);
  if (a < 0) a += 2.0f * kPi;
  return a - kPi;
}

// stickX: right = +1; stickY: up = +1 (raw, -1..1). recenter: jump back behind the car at once (a button).
inline void Step(State& s, const Config& c, float stickX, float stickY, float dt, bool recenter) {
  if (!c.enabled || recenter) {
    s = State{};
    return;
  }
  const float x = Shape(stickX, c), y = Shape(stickY, c);
  if (x != 0.0f || y != 0.0f) {
    s.idle = 0.0f;
    s.yaw = WrapPi(s.yaw - x * c.yawSpeed * dt);  // stick right turns the view right: the camera moves to the car's left
    s.pitch += (c.invertY ? y : -y) * c.pitchSpeed * dt;  // stick up looks up: the camera goes down (inverted: up)
    s.pitch = std::clamp(s.pitch, c.pitchMin, c.pitchMax);
    return;
  }
  s.idle += dt;
  if (s.idle >= c.recenterDelay && s.active()) {
    const float k = std::exp(-c.recenterRate * dt);
    s.yaw *= k;
    s.pitch *= k;
    if (std::fabs(s.yaw) < 0.002f && std::fabs(s.pitch) < 0.002f) s.yaw = s.pitch = 0.0f;
  }
}

struct Vec3 {
  float x = 0, y = 0, z = 0;
};
inline Vec3 operator+(Vec3 a, Vec3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline Vec3 operator-(Vec3 a, Vec3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline Vec3 operator*(Vec3 a, float k) { return {a.x * k, a.y * k, a.z * k}; }
inline float Dot(Vec3 a, Vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline Vec3 Cross(Vec3 a, Vec3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }

// Rodrigues: v turned about the unit axis by `a` (right-hand rule).
inline Vec3 Rot(Vec3 v, Vec3 axis, float a) {
  const float c = std::cos(a), s = std::sin(a);
  return v * c + Cross(axis, v) * s + axis * (Dot(axis, v) * (1.0f - c));
}

struct Pose {
  Vec3 pos, right, down, fwd, target;  // right, down, fwd: the camera axes in world space (the matrix's columns)
};

// The pose turned about its target: yaw about the world up axis, then pitch (+ = camera higher) about the horizontal axis
// perpendicular to the camera's offset. The result's elevation is kept within [minElevation, maxElevation].
inline Pose Orbit(const Pose& p, float yaw, float pitch, const Config& c) {
  const Vec3 up{0, 0, 1};
  Vec3 r = p.pos - p.target;
  const float len = std::sqrt(Dot(r, r));
  if (len < 1e-4f) return p;
  Pose o = p;
  auto turn = [&](float angle, Vec3 axis) {
    r = Rot(r, axis, angle);
    o.right = Rot(o.right, axis, angle);
    o.down = Rot(o.down, axis, angle);
    o.fwd = Rot(o.fwd, axis, angle);
  };
  if (yaw != 0.0f) turn(yaw, up);
  if (pitch != 0.0f) {
    Vec3 h = Cross(up, r);
    const float hl = std::sqrt(Dot(h, h));
    if (hl > 1e-4f) {
      h = h * (1.0f / hl);
      const float elev = std::asin(std::clamp(r.z / len, -1.0f, 1.0f));
      const float want = std::clamp(elev + pitch, c.minElevation, c.maxElevation);
      turn(-(want - elev), h);  // (right-hand rotation about h lowers the offset)
    }
  }
  o.pos = p.target + r;
  return o;
}

// The record's matrix rows: columns right, down, fwd; the translation row is -pos . column.
inline void MatrixRows(const Pose& p, float m[4][3]) {
  const Vec3 cols[3] = {p.right, p.down, p.fwd};
  for (int k = 0; k < 3; ++k) {
    m[0][k] = cols[k].x;
    m[1][k] = cols[k].y;
    m[2][k] = cols[k].z;
    m[3][k] = -Dot(p.pos, cols[k]);
  }
}

}  // namespace camorbit
