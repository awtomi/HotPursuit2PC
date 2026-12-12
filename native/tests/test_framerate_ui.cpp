// The 120 FPS (Experimental) UI pieces: [graphics] framerate round-trip (0 / 1 / 2, clamped) and the F1 tab underline's eased slide,
// which snaps with reduce_motion. Pure code: no window, no drawing.
#include "minitest.h"
#include <process.h>

#include <cmath>
#include <filesystem>

#include "frame_rate.h"
#include "tab_slide.h"

namespace fs = std::filesystem;

TEST(framerate_round_trips_0_1_2_and_clamps_unknown_values) {
  const fs::path dir = fs::path(HP2_SOURCE_DIR) / ".cache" / "scratch" / "framerate-ui-tests" / std::to_string(_getpid());
  std::error_code ec;
  fs::create_directories(dir, ec);
  const std::wstring ini = (dir / L"hp2native.ini").wstring();
  CHECK_EQ(framerate::LoadFile(ini, 1), 1);  // no file: the fallback
  for (int v = 0; v < 3; ++v) {
    framerate::SaveFile(ini, v);
    CHECK_EQ(framerate::LoadFile(ini, 1), v);
  }
  WritePrivateProfileStringW(L"graphics", L"framerate", L"9", ini.c_str());
  CHECK_EQ(framerate::LoadFile(ini, 1), 2);
  WritePrivateProfileStringW(L"graphics", L"framerate", L"-4", ini.c_str());
  CHECK_EQ(framerate::LoadFile(ini, 1), 0);
  CHECK(std::wstring(framerate::FpsText(0)) == L"30" && std::wstring(framerate::FpsText(1)) == L"60" && std::wstring(framerate::FpsText(2)) == L"120");
}

TEST(underline_starts_in_place_slides_eased_and_ends_on_the_target) {
  tabslide::Underline u;
  CHECK(u.Pos(100, 0, false) == 100.0f);  // first use: no slide
  CHECK(u.Pos(100, 50, false) == 100.0f);
  const float a = u.Pos(300, 1000, false);  // new tab: starts at the old place
  CHECK(std::fabs(a - 100.0f) < 1e-3f && u.Moving(1000));
  float prev = a;
  for (double t = 1000; t <= 1000 + tabslide::kSlideMs; t += 8) {
    const float p = u.Pos(300, t, false);
    CHECK(p >= prev - 1e-4f && p <= 300.0f);
    prev = p;
  }
  CHECK(u.Pos(300, 1000 + tabslide::kSlideMs + 5, false) == 300.0f && !u.Moving(1000 + tabslide::kSlideMs + 5));
}

TEST(a_change_mid_slide_continues_from_where_the_underline_is) {
  tabslide::Underline u;
  u.Pos(0, 0, false);
  u.Pos(400, 100, false);
  const float mid = u.Pos(400, 180, false);
  CHECK(mid > 0.0f && mid < 400.0f);
  const float back = u.Pos(0, 180, false);
  CHECK(std::fabs(back - mid) < 1e-3f);  // no jump
}

TEST(reduce_motion_snaps_at_once_and_reset_snaps_the_next_use) {
  tabslide::Underline u;
  u.Pos(0, 0, true);
  CHECK(u.Pos(500, 10, true) == 500.0f && !u.Moving(10));
  CHECK(u.Pos(120, 20, true) == 120.0f);
  tabslide::Underline v;
  v.Pos(0, 0, false);
  v.Pos(300, 5, false);
  CHECK(v.Pos(300, 6, true) == 300.0f);  // reduce_motion switched on mid-slide
  v.Reset();
  CHECK(v.Pos(10, 7, false) == 10.0f);
}

MINITEST_MAIN()
