// race_log.h (C3): the race start and end lines, and the disc names of tracks and cars.
#include "minitest.h"

#include "race_log.h"

#include <string>

static bool Has(const std::string& line, const char* part) { return line.find(part) != std::string::npos; }

TEST(name_hash_matches_the_disc_directory) {
  CHECK_EQ(racelog::NameHash("TRACKS\\TRACKB11.LZC"), 0x5C3401D3u);
  CHECK_EQ(racelog::NameHash("CARS\\F50\\GEOMETRY.LZC"), 0x81524A8Eu);
}

TEST(a_race_logs_start_and_end_and_the_pause_menu_does_not_end_it) {
  racelog::Tracker t;
  CHECK(t.Tick(false, "New Main Menu", 100, 0, true).empty());
  t.File(false, "24");
  t.File(true, "F50");
  CHECK(t.Tick(false, "", 200, 10, true).empty());  // loading, countdown
  const std::string start = t.Tick(true, "", 300, 100, true);
  CHECK(Has(start, "track 24") && Has(start, "[F50]") && Has(start, "[New Main Menu]") && Has(start, "frame rate 60"));
  CHECK(t.Tick(false, "Pause Menu", 301, 101, true).empty());
  CHECK(t.Tick(false, "", 302, 102, true).empty());
  CHECK(t.Tick(true, "", 303, 103, true).empty());
  CHECK(Has(t.Tick(false, "Race Results", 900, 700, true), "ended on screen \"Race Results\""));
  CHECK(t.Finish(901, 701).empty());
  CHECK(Has(t.Tick(true, "", 1000, 800, false), "car files read []"));
  CHECK(Has(t.Finish(1060, 860), "the run ended during the race"));
}

MINITEST_MAIN()
