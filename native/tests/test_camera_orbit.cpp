// Orbit camera logic (camera_orbit.h): dead zone, clamps, recentring, the pose turn about the target, the matrix rows.
#include "minitest.h"
#include "camera_orbit.h"

#include <cmath>

using namespace camorbit;

static Config On() {
  Config c;
  c.enabled = true;
  return c;
}
static bool Near(float a, float b, float e = 1e-3f) { return std::fabs(a - b) <= e; }

TEST(inside_the_dead_zone_nothing_moves) {
  State s;
  Step(s, On(), 0.1f, -0.14f, 0.1f, false);
  CHECK(!s.active());
}

TEST(full_stick_turns_at_the_configured_speed) {
  State s;
  const Config c = On();
  Step(s, c, 1.0f, 0.0f, 0.5f, false);
  CHECK(Near(s.yaw, -c.yawSpeed * 0.5f));  // stick right: negative yaw (camera to the car's left)
  Step(s, c, 0.0f, 1.0f, 0.1f, false);
  CHECK(Near(s.pitch, -c.pitchSpeed * 0.1f));  // up: the camera goes down
  State t;
  Config inv = c;
  inv.invertY = true;
  Step(t, inv, 0.0f, 1.0f, 0.1f, false);
  CHECK(Near(t.pitch, inv.pitchSpeed * 0.1f));
}

TEST(pitch_is_clamped_and_yaw_wraps) {
  State s;
  const Config c = On();
  for (int i = 0; i < 100; ++i) Step(s, c, 0.0f, -1.0f, 0.1f, false);
  CHECK(Near(s.pitch, c.pitchMax));
  for (int i = 0; i < 100; ++i) Step(s, c, 0.0f, 1.0f, 0.1f, false);
  CHECK(Near(s.pitch, c.pitchMin));
  State w;
  for (int i = 0; i < 200; ++i) Step(w, c, -1.0f, 0.0f, 0.1f, false);  // many turns: always within (-pi, pi]
  CHECK(w.yaw <= kPi + 1e-4f && w.yaw >= -kPi - 1e-4f);
}

TEST(returns_behind_the_car_after_the_idle_time) {
  State s;
  const Config c = On();
  Step(s, c, 1.0f, 0.0f, 0.5f, false);
  const float y0 = s.yaw;
  for (int i = 0; i < 10; ++i) Step(s, c, 0.0f, 0.0f, 0.1f, false);  // 1 s: still waiting
  CHECK(Near(s.yaw, y0));
  for (int i = 0; i < 300; ++i) Step(s, c, 0.0f, 0.0f, 0.1f, false);
  CHECK(!s.active());
  Step(s, c, 1.0f, 0.0f, 0.1f, false);
  Step(s, c, 0.0f, 0.0f, 0.1f, true);  // the recentre button
  CHECK(!s.active());
}

TEST(disabled_keeps_the_view_untouched) {
  State s;
  Config c;  // enabled = false
  Step(s, c, 1.0f, 1.0f, 1.0f, false);
  CHECK(!s.active());
}

static Pose Chase() {  // behind a target at the origin, 8 up and 10 back, looking at it (Z up)
  Pose p;
  p.target = {0, 0, 0};
  p.pos = {-10, 0, 8};
  const float l = std::sqrt(10.f * 10.f + 8.f * 8.f);
  p.fwd = {10 / l, 0, -8 / l};
  p.right = {0, -1, 0};  // (forward x up)
  p.down = Cross(p.fwd, p.right);
  return p;
}

TEST(zero_offset_is_the_identity) {
  const Pose p = Chase(), o = Orbit(p, 0, 0, On());
  CHECK(Near(o.pos.x, p.pos.x) && Near(o.pos.y, p.pos.y) && Near(o.pos.z, p.pos.z));
  CHECK(Near(o.fwd.x, p.fwd.x) && Near(o.fwd.z, p.fwd.z));
}

TEST(a_quarter_turn_puts_the_camera_at_the_side_still_looking_at_the_target) {
  const Pose o = Orbit(Chase(), kPi / 2, 0, On());
  CHECK(Near(std::sqrt(o.pos.x * o.pos.x + o.pos.y * o.pos.y), 10.0f));
  CHECK(Near(o.pos.z, 8.0f));
  CHECK(Near(o.pos.x, 0.0f, 1e-2f));
  const Vec3 to = o.target - o.pos;
  const float l = std::sqrt(Dot(to, to));
  CHECK(Near(Dot(o.fwd, to * (1.0f / l)), 1.0f));  // forward still points at the target
  CHECK(Near(Dot(o.right, o.fwd), 0.0f) && Near(Dot(o.right, o.down), 0.0f));
}

TEST(pitch_raises_the_camera_and_the_elevation_is_clamped) {
  Config c = On();
  const Pose up = Orbit(Chase(), 0, 20.0f * kDeg, c);
  CHECK(up.pos.z > 8.0f);
  const Pose low = Orbit(Chase(), 0, -80.0f * kDeg, c);
  CHECK(low.pos.z >= std::sin(c.minElevation) * std::sqrt(10.f * 10.f + 8.f * 8.f) - 1e-3f);
  const Pose top = Orbit(Chase(), 0, 80.0f * kDeg, c);
  CHECK(top.pos.z <= std::sin(c.maxElevation) * std::sqrt(10.f * 10.f + 8.f * 8.f) + 1e-3f);
}

TEST(matrix_rows_map_the_position_to_the_origin) {
  const Pose o = Orbit(Chase(), 0.7f, 0.2f, On());
  float m[4][3];
  MatrixRows(o, m);
  for (int k = 0; k < 3; ++k) {  // view-space position of the camera itself is 0
    const float v = o.pos.x * m[0][k] + o.pos.y * m[1][k] + o.pos.z * m[2][k] + m[3][k];
    CHECK(Near(v, 0.0f));
  }
  const Vec3 c3[3] = {o.right, o.down, o.fwd};
  for (int k = 0; k < 3; ++k) CHECK(Near(m[0][k], c3[k].x) && Near(m[2][k], c3[k].z));
}

MINITEST_MAIN()
