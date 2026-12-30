// The cache cleaner (cache_clean.h): sizes, and that only the two regenerable folders are ever touched.
#include <fstream>

#include "cache_clean.h"
#include "minitest.h"

using namespace cacheclean;

namespace {
// Routine runs delete permanently inside .cache/scratch: nothing reaches the real Recycle Bin (see test_storage for the gated real test).
[[maybe_unused]] const bool kTestMode = (hp2recycle::SetTestMode(true), true);
fs::path Scratch(const char* name) {
  fs::path p = fs::path(HP2_SOURCE_DIR) / ".cache" / "scratch" / (std::string("test-cache-") + name);
  std::error_code ec;
  fs::remove_all(p, ec);  // (the test's own temp folder)
  fs::create_directories(p);
  return p;
}
void Put(const fs::path& f, std::size_t n) {
  fs::create_directories(f.parent_path());
  std::ofstream(f, std::ios::binary) << std::string(n, 'x');
}
}  // namespace

TEST(cache_scan_and_clean_only_regenerable) {
  const fs::path r = Scratch("a");
  Put(r / L"cache" / L"shaders" / L"a.bin", 100);
  Put(r / L"cache" / L"shaders" / L"b.bin", 50);
  Put(r / L"cache" / L"shaders" / L"notes.txt", 7);  // not a cache file: stays
  Put(r / L"updates" / L"downloads" / L"x-setup.exe", 1000);
  Put(r / L"updates" / L"downloads" / L"HotPursuit2Launcher.exe", 60);  // an update unzipped here: the player's copy
  Put(r / L"saves" / L"mc0" / L"slot.bin", 999);  // never listed
  Put(r / L"launcher.ini", 10);
  Put(r / L"hp2native.ini", 10);
  Put(r / L"textures" / L"replace" / L"t.png", 10);
  const auto e = Scan(r);
  CHECK_EQ(e.size(), static_cast<std::size_t>(2));
  CHECK_EQ(Total(e), static_cast<std::uint64_t>(1150));
  int failed = -1;
  CHECK_EQ(Clean(r, e, &failed), static_cast<std::uint64_t>(1150));
  CHECK_EQ(failed, 0);
  CHECK(!fs::exists(r / L"cache" / L"shaders" / L"a.bin"));
  CHECK(fs::exists(r / L"cache" / L"shaders" / L"notes.txt"));
  CHECK(fs::exists(r / L"updates" / L"downloads" / L"HotPursuit2Launcher.exe"));
  CHECK(fs::exists(r / L"saves" / L"mc0" / L"slot.bin"));
  CHECK(fs::exists(r / L"launcher.ini"));
  CHECK(fs::exists(r / L"hp2native.ini"));
  CHECK(fs::exists(r / L"textures" / L"replace" / L"t.png"));
  CHECK(Scan(r).empty());
  std::error_code ec;
  fs::remove_all(r, ec);
}

TEST(cache_clean_refuses_foreign_paths) {
  const fs::path r = Scratch("b");
  Put(r / L"saves" / L"mc0" / L"slot.bin", 40);
  Entry bad;  // a hand-made list that points at the memory card
  bad.folder = r / L"saves" / L"mc0";
  bad.files = {r / L"saves" / L"mc0" / L"slot.bin"};
  Entry sneaky;  // the right folder, a file from outside it
  sneaky.folder = r / L"cache" / L"shaders";
  sneaky.files = {r / L"saves" / L"mc0" / L"slot.bin"};
  int failed = 0;
  CHECK_EQ(Clean(r, {bad, sneaky}, &failed), static_cast<std::uint64_t>(0));
  CHECK_EQ(failed, 2);
  CHECK(fs::exists(r / L"saves" / L"mc0" / L"slot.bin"));
  std::error_code ec;
  fs::remove_all(r, ec);
}

TEST(cache_folder_size) {
  const fs::path r = Scratch("c");
  Put(r / L"a" / L"x", 10);
  Put(r / L"a" / L"b" / L"y", 20);
  CHECK_EQ(FolderSize(r / L"a"), static_cast<std::uint64_t>(30));
  CHECK_EQ(FolderSize(r / L"missing"), static_cast<std::uint64_t>(0));
  std::error_code ec;
  fs::remove_all(r, ec);
}

MINITEST_MAIN()
