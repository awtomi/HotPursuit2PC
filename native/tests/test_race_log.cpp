// race_log.h (C3): the race start and end lines, and the disc names of tracks and cars.
#include "minitest.h"

#include "race_log.h"

#include <string>

static bool Has(const std::string& line, const char* part) { return line.find(part) != std::string::npos; }

TEST(name_hash_matches_the_disc_directory) {
  CHECK_EQ(racelog::NameHash("TRACKS\\TRACKB11.LZC"), 0x5C3401D3u);
  CHECK_EQ(racelog::NameHash("CARS\\F50\\GEOMETRY.LZC"), 0x81524A8Eu);
}

TEST(a_finished_race_logs_start_and_end) {
  racelog::Tracker t;
  t.Screen("New Main Menu");
  t.Screen("Pause Menu");
  CHECK(t.Tick(4, 0, 100, 0, true).empty());
  t.File(false, "24");
  t.File(true, "F50");
  CHECK(t.Tick(6, 2, 200, 10, true).empty());
  const std::string start = t.Tick(6, 3, 300, 100, true);
  CHECK(Has(start, "track 24") && Has(start, "[F50]") && Has(start, "[New Main Menu]") && Has(start, "frame rate 60"));
  CHECK(t.Tick(6, 6, 301, 101, true).empty());  // paused
  CHECK(t.Tick(6, 7, 302, 102, true).empty());
  CHECK(Has(t.Tick(3, 0, 900, 700, true), ", finished;"));
  CHECK(t.Finish(901, 701).empty());
}

TEST(leaving_restarting_and_ending_the_run_are_told_apart) {
  racelog::Tracker t;
  t.Tick(6, 3, 10, 0, false);
  CHECK(Has(t.Tick(7, 0, 20, 5, false), "left before the finish"));
  t.Tick(6, 3, 30, 0, false);
  CHECK(Has(t.Tick(6, 1, 40, 5, false), "restarted"));
  t.Tick(6, 3, 50, 0, false);
  CHECK(Has(t.Finish(60, 5), "the run ended"));
}

MINITEST_MAIN()
