// Space checks of the launcher's large writes and the HD textures decision (disk_need.h).
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <process.h>
#include <string>

#include "disk_need.h"
#include "minitest.h"

using namespace diskneed;

static fs::path Scratch(const char* name) {
  const fs::path p = fs::path(HP2_SOURCE_DIR) / ".cache" / "scratch" / ("test-disk-" + std::string(name) + "-" + std::to_string(_getpid()));
  std::error_code ec;
  fs::remove_all(p, ec);
  fs::create_directories(p);
  return p;
}

static HdAsk Ready() {
  HdAsk a;
  a.hasDisc = a.hasTool = true;
  a.freeBytes = 100 * kGB;
  return a;
}

TEST(hd_textures_are_never_made_inside_the_setup_but_offered_there) {
  HdAsk a = Ready();
  CHECK(DecideHd(a) == Hd::Make);
  a.inSetup = true;
  CHECK(DecideHd(a) == Hd::No);
  CHECK(OfferHd(a) == Hd::Make);
}

TEST(no_hd_textures_when_they_would_not_be_used) {
  HdAsk a = Ready();
  a.packUsed = false;  // Minimum preset, 1x
  CHECK(DecideHd(a) == Hd::No && OfferHd(a) == Hd::No);
  a = Ready();
  a.realtimeOnly = true;
  CHECK(DecideHd(a) == Hd::No);
  a = Ready();
  a.generated = true;
  CHECK(DecideHd(a) == Hd::No);
  a = Ready();
  a.playAfter = true;
  CHECK(DecideHd(a) == Hd::No);
}

TEST(hd_textures_need_the_room_of_their_scale) {
  HdAsk a = Ready();
  a.freeBytes = 3 * kGB;
  CHECK(DecideHd(a) == Hd::NoSpace);
  a.scale = 2;
  CHECK(DecideHd(a) == Hd::Make);
  a.scale = 8;
  a.freeBytes = 16 * kGB;
  CHECK(OfferHd(a) == Hd::NoSpace);
  a.freeBytes = kUnknownFree;
  CHECK(DecideHd(a) == Hd::Make);
  CHECK(HdStillNeeded(4, 3 * kGB) == 1 * kGB);
  CHECK(HdStillNeeded(4, 9 * kGB) < kGB);
  CHECK(!Fits(0, 1));  // a full drive is full, not unknown
}

TEST(folder_sizes_free_space_and_same_files) {
  const fs::path dir = Scratch("files");
  std::ofstream(dir / "a", std::ios::binary) << "12345";
  std::ofstream(dir / "b", std::ios::binary) << "12345";
  std::ofstream(dir / "c", std::ios::binary) << "12346";
  CHECK(BytesIn(dir) == 15);
  CHECK(BytesIn(dir / "none") == 0);
  CHECK(SameBytes(dir / "a", dir / "b"));
  CHECK(!SameBytes(dir / "a", dir / "c"));
  CHECK(!SameBytes(dir / "a", dir / "none"));
  CHECK(FreeAt(dir / "not" / "there" / "yet") != kUnknownFree);
}

MINITEST_MAIN()
