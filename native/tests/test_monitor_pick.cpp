// monitor_pick.h: which monitor a saved choice names (id, device + size, primary, never failing), the labels, the ini text.
#include "minitest.h"

#include <string>
#include <vector>

#include "monitor_pick.h"

using monpick::MonInfo;

namespace {
MonInfo Mon(const char* id, const char* dev, const char* name, int w, int h, double hz, bool primary) {
  MonInfo m;
  m.id = id;
  m.device = dev;
  m.name = name;
  m.w = w;
  m.h = h;
  m.hz = hz;
  m.primary = primary;
  return m;
}
std::vector<MonInfo> ThreeMonitors() {
  return {Mon("path-A", "\\\\.\\DISPLAY1", "ROG Pulsar", 2560, 1440, 360, true), Mon("path-B", "\\\\.\\DISPLAY2", "TUF", 2560, 1440, 240, false),
          Mon("path-C", "\\\\.\\DISPLAY3", "TCL TV", 3840, 2160, 144, false)};
}
}  // namespace

TEST(exact_id_wins_even_when_the_device_name_changed) {
  const auto mons = ThreeMonitors();
  CHECK_EQ(monpick::ChooseMonitor(mons, "path-C", "\\\\.\\DISPLAY9", 1, 1), 2);
  CHECK_EQ(monpick::ChooseMonitor(mons, "path-B", "", 0, 0), 1);
}

TEST(same_device_name_with_the_same_size_matches_when_the_id_is_gone) {
  const auto mons = ThreeMonitors();
  CHECK_EQ(monpick::ChooseMonitor(mons, "path-old", "\\\\.\\DISPLAY3", 3840, 2160), 2);
  CHECK_EQ(monpick::ChooseMonitor(mons, "", "\\\\.\\DISPLAY2", 0, 0), 1);  // no size hint: the device name is enough
}

TEST(same_device_name_with_another_size_falls_to_the_primary) {
  const auto mons = ThreeMonitors();
  CHECK_EQ(monpick::ChooseMonitor(mons, "path-old", "\\\\.\\DISPLAY3", 1920, 1080), 0);
  CHECK_EQ(monpick::FindSaved(mons, "path-old", "\\\\.\\DISPLAY3", 1920, 1080), -1);
}

TEST(a_vanished_monitor_uses_the_primary_and_auto_is_the_primary) {
  auto mons = ThreeMonitors();
  mons[0].primary = false;
  mons[1].primary = true;
  CHECK_EQ(monpick::ChooseMonitor(mons, "path-gone", "\\\\.\\DISPLAY7", 800, 600), 1);
  CHECK_EQ(monpick::ChooseMonitor(mons, "", "", 0, 0), 1);
}

TEST(no_primary_flag_uses_the_first_and_an_empty_list_is_the_os_default) {
  auto mons = ThreeMonitors();
  mons[0].primary = false;
  CHECK_EQ(monpick::ChooseMonitor(mons, "path-gone", "", 0, 0), 0);
  CHECK_EQ(monpick::ChooseMonitor({}, "path-A", "x", 1, 1), -1);
  CHECK_EQ(monpick::ChooseMonitor({}, "", "", 0, 0), -1);
}

TEST(duplicate_names_are_told_apart_by_id_and_the_index_is_not_the_identity) {
  std::vector<MonInfo> mons = {Mon("path-1", "\\\\.\\DISPLAY1", "Same Model", 1920, 1080, 60, true),
                               Mon("path-2", "\\\\.\\DISPLAY2", "Same Model", 1920, 1080, 60, false)};
  CHECK_EQ(monpick::ChooseMonitor(mons, "path-2", "", 0, 0), 1);
  // the same two monitors listed in the other order: the saved id still names the same monitor
  std::vector<MonInfo> swapped = {mons[1], mons[0]};
  CHECK_EQ(monpick::ChooseMonitor(swapped, "path-2", "", 0, 0), 0);
  CHECK_EQ(monpick::ChooseMonitor(swapped, "path-1", "", 0, 0), 1);
}

TEST(labels_are_numbered_from_one_with_size_and_rounded_refresh) {
  const auto mons = ThreeMonitors();
  CHECK_EQ(monpick::FormatLabel(1, mons[1]), std::string("Monitor 2: TUF 2560x1440 @240Hz"));
  CHECK_EQ(monpick::FormatLabel(0, Mon("i", "\\\\.\\DISPLAY1", "", 1920, 1080, 143.98, true)), std::string("Monitor 1: \\\\.\\DISPLAY1 1920x1080 @144Hz"));
  CHECK_EQ(monpick::FormatLabel(2, Mon("i", "d", "TV", 0, 0, 0, false)), std::string("Monitor 3: TV"));
}

TEST(ini_text_round_trips_and_ignores_other_sections) {
  monpick::Saved s;
  s.id = "\\\\?\\DISPLAY#AUS27A8#5&1a2b3c&0&UID4352#{e6f07b5f-ee97-4a90-b076-33f57bf4eaa7}";
  s.device = "\\\\.\\DISPLAY2";
  s.w = 2560;
  s.h = 1440;
  const monpick::Saved back = monpick::ParseIni("[graphics]\nmonitor=wrong\n" + monpick::SerializeIni(s) + "[other]\nmonitor_w=1\n");
  CHECK(back == s);
  const monpick::Saved none = monpick::ParseIni(monpick::SerializeIni(monpick::Saved{}));
  CHECK(none.Empty());
  CHECK(monpick::ParseIni("").Empty());
  CHECK(monpick::ParseIni("[Display]\r\nMONITOR = abc \r\n").id == "abc");
}

MINITEST_MAIN()
