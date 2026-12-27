// The test-only autopilot's pure parts (ADR 0049): steering (drive.h), the script (script.h) and the road from a made-up
// memory image (road.h).
#include <algorithm>
#include <cmath>
#include <cstring>
#include <string>
#include <vector>

#include "autopilot/drive.h"
#include "autopilot/road.h"
#include "autopilot/route_job.h"
#include "autopilot/script.h"
#include "minitest.h"

using namespace autopilot;

namespace {

// a circle of radius r, driven anticlockwise, starting at (r, 0)
Line Circle(float r) {
  Line line;
  line.closed = true;
  const int n = static_cast<int>(2 * 3.14159265f * r / kSpacing);
  for (int i = 0; i < n; ++i) {
    const float a = 2 * 3.14159265f * static_cast<float>(i) / static_cast<float>(n);
    line.p.push_back({r * std::cos(a), r * std::sin(a), 0});
  }
  return line;
}
Line Straight(int points) {
  Line line;
  for (int i = 0; i < points; ++i) line.p.push_back({static_cast<float>(i) * kSpacing, 0, 0});
  return line;
}
// a plain car: throttle and brake change the speed, the wheel turns the nose
struct Plant {
  float x = 0, y = 0, heading = 0, speed = 0;
  CarState State() const {
    CarState s;
    s.x = x;
    s.y = y;
    s.fx = std::cos(heading);
    s.fy = std::sin(heading);
    s.vx = s.fx * speed;
    s.vy = s.fy * speed;
    return s;
  }
  void Step(const Controls& c) {
    constexpr float dt = Driver::kStep;
    if (c.throttle) speed += (speed < 0 ? 15.0f : 6.0f) * dt;
    if (c.brake) speed -= (speed > 0 ? 15.0f : 5.0f) * dt;
    speed = std::max(-8.0f, std::min(speed, 80.0f));
    const float turn = std::min(1.2f, std::fabs(speed) / 8.0f);
    heading += c.left * turn * dt * (speed < 0 ? -1.0f : 1.0f);
    x += std::cos(heading) * speed * dt;
    y += std::sin(heading) * speed * dt;
  }
};

}  // namespace

TEST(stick_byte_and_angle) {
  CHECK_EQ(StickByte(0.0f), 0x7F);
  CHECK_EQ(StickByte(1.0f), 0);
  CHECK_EQ(StickByte(-1.0f), 254);
  CHECK_EQ(StickByte(5.0f), 0);
  CHECK(Angle(1, 0, 0, 1) > 1.5f);   // left
  CHECK(Angle(1, 0, 0, -1) < -1.5f);  // right
}

TEST(steers_towards_the_line) {
  const Line line = Straight(400);
  Driver d;
  CarState car;
  car.x = 100;
  car.y = -5;  // right of the line, so it must steer left
  car.vx = 30;
  Controls c = d.Step(line, car);
  CHECK(c.left > 0);
  CHECK(c.throttle);
  CHECK(!c.brake);
  d.Reset();
  car.y = 5;
  CHECK(d.Step(line, car).left < 0);
}

TEST(brakes_before_a_tight_bend_and_not_on_a_straight) {
  Line line = Straight(60);  // 240 m, then a right angle
  for (int i = 1; i < 60; ++i) line.p.push_back({59 * kSpacing, static_cast<float>(i) * kSpacing, 0});
  Driver d;
  CarState car;
  car.x = 180;
  car.vx = 60;
  const Controls c = d.Step(line, car);
  CHECK(c.brake);
  CHECK(!c.throttle);
  CHECK(d.Limit() < 45.0f);
  d.Reset();
  CHECK(d.Step(Straight(400), CarState{100, 0, 0, 1, 0, 60, 0}).throttle);
}

TEST(drives_a_lap_of_a_circle_and_counts_it) {
  const Line line = Circle(120);
  Driver d;
  Plant car;
  car.x = 120;
  car.heading = 1.5708f;
  float worst = 0;
  for (int i = 0; i < 60 * 60; ++i) {
    car.Step(d.Step(line, car.State()));
    worst = std::max(worst, d.Off());
  }
  CHECK(worst < 8.0f);
  CHECK(d.Laps() >= 1);
  CHECK_EQ(d.Stucks(), 0);
}

TEST(a_car_off_the_road_comes_back) {
  const Line line = Straight(1000);
  Driver d;
  Plant car;
  car.x = 40;
  car.y = 40;
  car.speed = 20;
  for (int i = 0; i < 60 * 15; ++i) car.Step(d.Step(line, car.State()));
  CHECK(d.Off() < 5.0f);
  CHECK(d.OffRoads() >= 1);
}

TEST(a_spun_car_turns_round) {
  const Line line = Straight(1000);
  Driver d;
  Plant car;
  car.x = 500;
  car.heading = 3.1f;  // facing back
  for (int i = 0; i < 60 * 20; ++i) car.Step(d.Step(line, car.State()));
  CHECK(std::cos(car.heading) > 0.9f);
  CHECK(car.x > 500);
  CHECK(d.Spins() >= 1);
}

TEST(a_stuck_car_reverses) {
  const Line line = Straight(1000);
  Driver d;
  CarState car;
  car.x = 100;  // standing, whatever it does (against a wall)
  int reversing = 0, first = 0;
  for (int i = 1; i <= Driver::kStartGrace + Driver::kStuckSteps + 60; ++i) {
    const Controls c = d.Step(line, car);
    if (c.mode == Mode::Reverse) {
      ++reversing;
      if (!first) first = i;
      CHECK(c.brake);
      CHECK(!c.throttle);
    }
  }
  CHECK(reversing > 0);
  CHECK(first > Driver::kStartGrace);  // not at the start line
  CHECK_EQ(d.Stucks(), 1);
}

TEST(standing_on_purpose_is_not_being_stuck) {
  const Line line = Straight(1000);
  Driver d;
  CarState car;
  car.x = 100;
  for (int i = 0; i < 2000; ++i) {
    d.Step(line, car);
    d.Rest();
  }
  CHECK_EQ(d.Stucks(), 0);
}

TEST(a_point_to_point_line_goes_straight_on_past_its_end) {
  const Line line = Straight(100);
  Driver d;
  CarState car{390, 0, 0, 1, 0, 30, 0};
  const Controls c = d.Step(line, car);
  CHECK(std::fabs(c.left) < 0.05f);
  CHECK(c.throttle);
}

TEST(script_parses_and_rejects) {
  std::vector<Command> c;
  std::string error;
  CHECK(ParseScript("# x\npress cross+right until screen \"Pause Menu\" timeout 5\nwait until time 2\nbegin dust\nend dust\nquit\n", c, error));
  CHECK_EQ(c.size(), 5u);
  CHECK_EQ(c[0].buttons, 0x4020);
  CHECK(c[0].until == Until::Screen);
  CHECK(c[0].text == "Pause Menu");
  CHECK(ParseScript("drive until menu timeout 9\n", c, error));
  CHECK(c[0].until == Until::Menu);
  CHECK_EQ(c[0].timeout, 9.0);
  CHECK(ParseScript("dump p.bin 2FC050 70880\n", c, error));
  CHECK_EQ(c[0].address, 0x2FC050u);
  CHECK_EQ(c[0].bytes, 70880u);
  CHECK(!ParseScript("fly\n", c, error));
  CHECK(!ParseScript("press crosss\n", c, error));
  CHECK(!ParseScript("wait\n", c, error));
  CHECK(!ParseScript("drive until race sideways\n", c, error));
}

TEST(script_presses_waits_and_times_out) {
  std::vector<Command> c;
  std::string error;
  CHECK(ParseScript("wait until screen \"Menu\"\nbegin a\npress down\npress cross until screen \"Next\" timeout 9\nend a\nbegin b\nwait until race on timeout 3\nquit\n", c, error));
  Script s(c);
  std::vector<std::string> events;
  const auto event = [&](const Command& e) { events.push_back(e.name); };
  double t = 0;
  const auto run = [&](const char* screen, double seconds, int& downs, int& crosses) {
    bool wasDown = false, wasCross = false;
    for (const double end = t + seconds; t < end; t += 1.0 / 60) {
      const ScriptOut o = s.Tick(t, screen, false, event);
      const bool d = (o.buttons & 0x0040) != 0, x = (o.buttons & 0x4000) != 0;
      downs += d && !wasDown;
      crosses += x && !wasCross;
      wasDown = d;
      wasCross = x;
    }
  };
  int downs = 0, crosses = 0;
  run("Title", 1, downs, crosses);
  CHECK_EQ(downs, 0);
  run("Menu", 6, downs, crosses);
  CHECK_EQ(downs, 1);
  CHECK_EQ(crosses, 2);  // again after 4 s without the next screen
  run("Next", 10, downs, crosses);
  CHECK_EQ(crosses, 2);
  CHECK(s.Done());
  CHECK(s.Failed());
  CHECK(s.Step() == "b");
}

TEST(script_hands_the_pad_to_the_driver) {
  std::vector<Command> c;
  std::string error;
  CHECK(ParseScript("drive until race off timeout 100\npark until time 1\nhold cross until time 1\n", c, error));
  Script s(c);
  const auto event = [](const Command&) {};
  CHECK(s.Tick(0, "", true, event).who == Who::Driver);
  CHECK(s.Tick(1, "", false, event).who == Who::Park);
  CHECK(s.Tick(2.5, "", false, event).buttons == 0x4000);
  s.Tick(5, "", false, event);
  CHECK(s.Done());
  CHECK(!s.Failed());
}

// an arrest's camera stops the race for a while without any screen: the event is not over until one shows
TEST(menu_means_a_screen_that_is_not_the_pause_menu) {
  std::vector<Command> c;
  std::string error;
  CHECK(ParseScript("arrest timeout 300\n", c, error));
  {
    Script a(c);
    const auto event = [](const Command&) {};
    CHECK(a.Tick(0, "", true, event).who == Who::Park);
    CHECK(a.Tick(29, "", true, event).who == Who::Park);
    CHECK(a.Tick(31, "", true, event).who == Who::Driver);
    CHECK(a.Tick(61, "", true, event).who == Who::Park);
    a.Tick(62, "", false, event);
    CHECK(a.Done());
    CHECK(!a.Failed());
  }
  CHECK(ParseScript("park until menu timeout 100\n", c, error));
  Script s(c);
  const auto event = [](const Command&) {};
  CHECK(s.Tick(0, "", true, event).who == Who::Park);
  s.Tick(1, "", false, event);
  s.Tick(2, "Pause Menu", false, event);
  CHECK(!s.Done());
  s.Tick(3, "Race Results", false, event);
  s.Tick(4, "Race Results", false, event);
  CHECK(s.Done());
  CHECK(!s.Failed());
}

// A memory image as the game has it: a ring road in slice arrays, the race's route over it (with a dead-end branch beside it)
// and the player's car pointing into the route.
constexpr float kRing = 300;
constexpr std::uint32_t kRingPoints = 24, kRingCar = 0x00281000;
std::vector<std::uint8_t> RingImage() {
  std::vector<std::uint8_t> ram(4 << 20);
  const auto word = [&](std::uint32_t a, std::uint32_t v) { std::memcpy(&ram[a], &v, 4); };
  const auto real = [&](std::uint32_t a, float v) { std::memcpy(&ram[a], &v, 4); };
  constexpr float r = kRing, pi = 3.14159265f;
  std::uint32_t at = 0x00200000;
  const auto slice = [&](float x, float y, float s) {
    real(at, x);
    real(at + 4, y);
    real(at + 24, 12);
    real(at + 40, s);
    at += 112;
  };
  for (int half = 0; half < 2; ++half) {  // the ring as two arrays
    for (int i = 0; i <= 94; ++i) {
      const float a = pi * (static_cast<float>(half) + static_cast<float>(i) / 94.0f);
      slice(r * std::cos(a), r * std::sin(a), r * a);
    }
    at += 0x1000;
  }
  for (int i = 0; i < 30; ++i) slice(r + static_cast<float>(i) * 10, 0, static_cast<float>(i) * 10);  // the branch
  constexpr std::uint32_t chunk = 0x00300000, count = kRingPoints, world = 0x00280000, car = kRingCar;
  word(chunk, 0x00034149);
  word(chunk + 4, count * 20);
  for (std::uint32_t i = 0; i < count; ++i) {
    const float a = 2 * pi * static_cast<float>(i) / count;
    real(chunk + 8 + i * 20, (r - 4) * std::cos(a));
    real(chunk + 8 + i * 20 + 4, (r - 4) * std::sin(a));
    word(chunk + 8 + i * 20 + 8, 0xFFFF0000);
    word(chunk + 8 + i * 20 + 12, 0xFFFFFFFF);
  }
  word(0x00330288, world);
  word(world + 44, car);
  real(car + 96, r);
  real(kPosition, r);
  word(car + 2024, chunk + 8 + 3 * 20);
  return ram;
}

TEST(the_line_comes_from_the_games_route_and_road) {
  const std::vector<std::uint8_t> ram = RingImage();
  constexpr float r = kRing, pi = 3.14159265f;
  constexpr std::uint32_t count = kRingPoints, car = kRingCar;
  const Ram view{ram.data(), ram.size()};
  CHECK_EQ(PlayerCar(view), car);
  CHECK_EQ(RoadArrays(view).size(), 3u);
  const Route route = RaceRoute(view);
  CHECK_EQ(route.points.size(), count);
  CHECK(route.closed);
  Line line;
  std::string report;
  CHECK(BuildLine(view, line, report));
  CHECK(line.closed);
  CHECK(std::fabs(line.Length() - 2 * pi * r) < 60);
  float worst = 0;
  for (const Vec& p : line.p) worst = std::max(worst, std::fabs(std::hypot(p.x, p.y) - r));
  CHECK(worst < 6);  // on the ring, never out along the branch
}

TEST(no_route_is_reported) {
  std::vector<std::uint8_t> ram(4 << 20);
  Line line;
  std::string report;
  CHECK(!BuildLine(Ram{ram.data(), ram.size()}, line, report));
  CHECK(!report.empty());
  const Ram view{ram.data(), ram.size()};
  CHECK_EQ(view.Read<std::uint32_t>(0x01FFFFFF), 0u);
}

// route_job.h: the line a worker built from a copy is the line a build on the spot gives, whatever the RAM does afterwards,
// and it is handed over a fixed number of refreshes after the copy.
TEST(the_workers_line_is_the_line_of_the_copied_refresh) {
  std::vector<std::uint8_t> ram = RingImage();
  Line now;
  std::string report;
  CHECK(BuildLine(Ram{ram.data(), ram.size()}, now, report));
  LineJob job;
  CHECK(!job.Started() && !job.Waiting() && !job.Due(1000));
  job.Reserve(ram.size());
  job.Start(Ram{ram.data(), ram.size()}, 100);
  std::fill(ram.begin(), ram.end(), std::uint8_t{0});  // the game goes on writing
  CHECK(job.Started() && job.Waiting());
  CHECK(!job.Due(100 + LineJob::kReadyAfter - 1));
  CHECK(job.Due(100 + LineJob::kReadyAfter));
  const BuiltLine built = job.Take();
  CHECK(built.ok);
  CHECK(SameLine(built.line, now));
  CHECK(!job.Waiting() && job.Started() && !job.Due(1000));
  Line other = now;
  other.p.back().x += 1;
  CHECK(!SameLine(other, now));
}

TEST(the_worker_builds_in_the_callers_float_mode) {
  const std::vector<std::uint8_t> ram(4 << 20);
  const unsigned own = _mm_getcsr();
  _mm_setcsr(own | 0x6000u | 0x8040u);  // the game's thread: toward zero, FTZ, DAZ
  LineJob job;
  job.Start(Ram{ram.data(), ram.size()}, 1);
  const BuiltLine built = job.Take();
  _mm_setcsr(own);
  CHECK((built.csr & 0xE040u) == 0xE040u);
}

TEST(a_job_without_a_route_says_so) {
  const std::vector<std::uint8_t> ram(4 << 20);
  LineJob job;
  job.Start(Ram{ram.data(), ram.size()}, 1);
  const BuiltLine built = job.Take();
  CHECK(!built.ok);
  CHECK(!built.report.empty());
}

MINITEST_MAIN()
