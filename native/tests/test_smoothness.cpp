// smoothness.h: perfect / jittery / stutter inputs, the grade scale, the window, and debug-run environment detection.
#include "smoothness.h"

#include <cstdio>
#include <cstring>

static int g_fail = 0;
#define CHECK(cond)                                                    \
  do {                                                                 \
    if (!(cond)) {                                                     \
      std::printf("%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
      ++g_fail;                                                        \
    }                                                                  \
  } while (0)

constexpr double kT = 1001.0 / 60.0 / 2.0;  // 120 fps target interval (ms)

// Feeds `seconds` of presents whose intervals come from gap(i) (ms); every other present is a sim tick; returns the stats.
template <class F>
static smooth::Stats Run(double seconds, F gap, smooth::Tracker& t, unsigned lostEvery = 0) {
  double now = 100.0;
  t.Push(now, true);
  int i = 0;
  while (now < 100.0 + seconds) {
    now += gap(i) / 1000.0;
    t.Push(now, i % 2 == 1, lostEvery && i % lostEvery == 0 ? 1u : 0u);
    ++i;
  }
  return t.Evaluate(now, kT);
}

int main() {
  {  // perfect 120 fps
    static smooth::Tracker t;
    const smooth::Stats s = Run(6.0, [](int) { return kT; }, t);
    CHECK(s.n > 550 && s.n < 650);
    CHECK(std::fabs(s.fps - 119.88) < 0.5);
    CHECK(std::fabs(s.simHz - 59.94) < 0.5);
    CHECK(std::fabs(s.avgMs - kT) < 0.01 && std::fabs(s.maxMs - kT) < 0.01);
    CHECK(s.score >= 90 && s.grade == 'A');
    CHECK(s.over15 == 0 && s.over20 == 0 && s.lost == 0);
  }
  {  // uneven pacing: 6.7 / 10 ms alternation, same average rate
    static smooth::Tracker t;
    const smooth::Stats s = Run(6.0, [](int i) { return i % 2 ? kT * 0.8 : kT * 1.2; }, t);
    CHECK(std::fabs(s.fps - 119.88) < 1.0);
    CHECK(s.score < 90 && s.score >= 55);
    CHECK(s.grade != 'A');
  }
  {  // stutter: a 40 ms hitch every 60 frames, plus lost ticks
    static smooth::Tracker t;
    const smooth::Stats s = Run(6.0, [](int i) { return i % 60 == 59 ? 40.0 : kT; }, t, 120);
    CHECK(s.over15 > 5 && s.over20 == s.over15);
    CHECK(s.maxMs > 39.0 && s.low1Ms > 30.0);
    CHECK(s.lost >= 3);
    CHECK(s.score < 70 && (s.grade == 'D' || s.grade == 'F' || s.grade == 'C'));
  }
  {  // one 550 ms hitch in an otherwise perfect window: noticeable, not a failing grade
    static smooth::Tracker t;
    const smooth::Stats s = Run(4.0, [](int i) { return i == 240 ? 550.0 : kT; }, t);
    CHECK(s.score >= 60 && s.score <= 79);
  }
  {  // repeated 300 ms stalls for 2 s saturate to F
    static smooth::Tracker t;
    const smooth::Stats s = Run(2.0, [](int i) { return i % 3 == 0 ? 300.0 : kT; }, t);
    CHECK(s.grade == 'F');
  }
  {  // ordering: perfect > jittery > stutter
    static smooth::Tracker a, b, c;
    const int sa = Run(6.0, [](int) { return kT; }, a).score;
    const int sb = Run(6.0, [](int i) { return i % 2 ? kT * 0.8 : kT * 1.2; }, b).score;
    const int sc = Run(6.0, [](int i) { return i % 60 == 59 ? 40.0 : kT; }, c, 120).score;
    CHECK(sa > sb && sb > sc);
  }
  {  // far too slow: 30 fps while 120 is wanted
    static smooth::Tracker t;
    const smooth::Stats s = Run(6.0, [](int) { return 33.3; }, t);
    CHECK(s.score < 60);
  }
  {  // the window forgets old samples: a hitch at the start is gone 6 s later
    static smooth::Tracker t;
    double now = 10.0;
    t.Push(now, true);
    now += 0.2;
    t.Push(now, true);  // one 200 ms gap
    for (int i = 0; i < 800; ++i) {
      now += kT / 1000.0;
      t.Push(now, i % 2 == 1);
    }
    const smooth::Stats s = t.Evaluate(now, kT);
    CHECK(s.over20 == 0 && s.maxMs < 10.0 && s.grade == 'A');
  }
  {  // empty / one sample: neutral
    smooth::Tracker t;
    const smooth::Stats s = t.Evaluate(1.0, kT);
    CHECK(s.n == 0 && s.score == 100);
    t.Push(1.0, true);
    CHECK(t.Evaluate(1.0, kT).n == 0);
  }
  // grades and colours
  CHECK(smooth::GradeOf(100) == 'A' && smooth::GradeOf(90) == 'A' && smooth::GradeOf(89) == 'B' && smooth::GradeOf(80) == 'B');
  CHECK(smooth::GradeOf(79) == 'C' && smooth::GradeOf(65) == 'C' && smooth::GradeOf(64) == 'D' && smooth::GradeOf(50) == 'D');
  CHECK(smooth::GradeOf(49) == 'F' && smooth::GradeOf(0) == 'F');
  const std::uint32_t good = smooth::GradeColor(100), bad = smooth::GradeColor(0);
  CHECK((good >> 24) == 0xFF && ((good >> 8) & 0xFF) > ((good >> 16) & 0xFF));  // green dominates
  CHECK(((bad >> 16) & 0xFF) > ((bad >> 8) & 0xFF) && ((bad >> 16) & 0xFF) > (bad & 0xFF));  // red dominates

  // debug-run detection
  CHECK(smooth::IsDebugEnvName("HP2_TEST_DISPLAY") && smooth::IsDebugEnvName("HP2_DEV_RUN") && smooth::IsDebugEnvName("HP2_FRAMETIMES"));
  CHECK(smooth::IsDebugEnvName("HP2_BUSTED_LOG") && smooth::IsDebugEnvName("HP2_READBACK_LOG") && smooth::IsDebugEnvName("HP2_STREAMER_LOG"));
  CHECK(!smooth::IsDebugEnvName("HP2_RES") && !smooth::IsDebugEnvName("HP2_FPS") && !smooth::IsDebugEnvName("HP2_ASPECT"));
  CHECK(!smooth::IsDebugEnvName("PATH") && !smooth::IsDebugEnvName("HP2_") && !smooth::IsDebugEnvName("XHP2_TEST_A"));
  {
    static const char plain[] = "=C:=C:\\x\0PATH=a\0HP2_RES=5\0HP2_FPS=60\0";
    static const char dbg[] = "=C:=C:\\x\0PATH=a\0HP2_FRAMETIMES=1\0";
    CHECK(!smooth::AnyDebugEnv(plain));
    CHECK(smooth::AnyDebugEnv(dbg));
    CHECK(!smooth::AnyDebugEnv("") && !smooth::AnyDebugEnv(nullptr));
  }
  if (g_fail == 0) std::printf("test_smoothness: all passed\n");
  return g_fail == 0 ? 0 : 1;
}
