// Older installed versions (versions.h): names, discovery next to the running one, the archive move (never a delete).
#include <fstream>

#include "minitest.h"
#include "versions.h"

using namespace versions;

namespace {
fs::path Scratch(const char* name) {
  fs::path p = fs::path(HP2_SOURCE_DIR) / ".cache" / "scratch" / (std::string("test-ver-") + name);
  std::error_code ec;
  fs::remove_all(p, ec);  // (the test's own temp folder)
  fs::create_directories(p);
  return p;
}
void Install(const fs::path& dir, std::size_t extra = 0) {
  fs::create_directories(dir);
  std::ofstream(dir / L"HotPursuit2Launcher.exe", std::ios::binary) << "MZ";
  if (extra) std::ofstream(dir / L"payload.bin", std::ios::binary) << std::string(extra, 'x');
}
}  // namespace

TEST(version_of_name) {
  CHECK_EQ(VersionOfName(L"HotPursuit2PC-v0.4.2-win64"), std::string("0.4.2"));
  CHECK_EQ(VersionOfName(L"HotPursuit2PC 0.5.0"), std::string("0.5.0"));
  CHECK_EQ(VersionOfName(L"0.3.1"), std::string("0.3.1"));
  CHECK_EQ(VersionOfName(L"HotPursuit2PC"), std::string());
}

TEST(finds_only_older_installs) {
  const fs::path r = Scratch("a");
  const fs::path cur = r / L"HotPursuit2PC-v0.5.0-win64";
  Install(cur);
  Install(r / L"HotPursuit2PC-v0.4.2-win64", 100);
  Install(r / L"HotPursuit2PC-v0.3.0-win64", 50);
  Install(r / L"HotPursuit2PC-v0.6.0-win64");                 // newer: not listed
  fs::create_directories(r / L"HotPursuit2PC-v0.2.0-win64");  // no launcher inside: not an install
  Install(cur / L"versions" / L"0.4.0", 10);
  fs::create_directories(r / L"HotPursuit2PC-v0.3.0-win64" / L"saves" / L"mc0");
  const auto v = FindOlder(cur, "0.5.0");
  REQUIRE(v.size() == 3);
  CHECK_EQ(v[0].version, std::string("0.3.0"));  // oldest first
  CHECK_EQ(v[1].version, std::string("0.4.0"));
  CHECK_EQ(v[2].version, std::string("0.4.2"));
  CHECK(v[0].hasSaves);
  CHECK(!v[2].hasSaves);
  CHECK_EQ(TotalBytes(v), v[0].bytes + v[1].bytes + v[2].bytes);
  CHECK(v[2].bytes >= 102);
  CHECK(FreeSpace(r) > 0);
  std::error_code ec;
  fs::remove_all(r, ec);
}

TEST(archive_moves_never_deletes) {
  const fs::path r = Scratch("b");
  const fs::path cur = r / L"HotPursuit2PC-v0.5.0-win64";
  Install(cur);
  Install(r / L"HotPursuit2PC-v0.4.2-win64", 10);
  fs::create_directories(r / L"HotPursuit2PC-v0.4.2-win64" / L"saves" / L"mc0");
  std::ofstream(r / L"HotPursuit2PC-v0.4.2-win64" / L"saves" / L"mc0" / L"s.bin") << "save";
  const auto v = FindOlder(cur, "0.5.0");
  CHECK_EQ(v.size(), static_cast<std::size_t>(1));
  std::wstring msg;
  CHECK_EQ(Archive(cur, v, msg), 1);
  CHECK(msg.empty());
  CHECK(!fs::exists(r / L"HotPursuit2PC-v0.4.2-win64"));
  CHECK(fs::exists(ArchiveRoot(cur) / L"HotPursuit2PC-v0.4.2-win64" / L"saves" / L"mc0" / L"s.bin"));
  CHECK(fs::exists(cur / L"HotPursuit2Launcher.exe"));
  CHECK(FindOlder(cur, "0.5.0").empty());
  // the running folder is never moved, even when listed by mistake
  Installed self;
  self.folder = cur;
  CHECK_EQ(Archive(cur, {self}, msg), 0);
  CHECK(fs::exists(cur / L"HotPursuit2Launcher.exe"));
  std::error_code ec;
  fs::remove_all(r, ec);
}

MINITEST_MAIN()
