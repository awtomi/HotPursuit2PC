// The copy made before one build gives way to another (switch_backup.h): the card and the two settings files, nothing moved.
#include <filesystem>
#include <fstream>
#include <string>

#include "minitest.h"
#include "switch_backup.h"

namespace fs = std::filesystem;

namespace {
fs::path Fresh(const char* name) {
  // a folder of its own under .cache\scratch, numbered so that no earlier run's files are in it
  const fs::path base = fs::path(HP2_SOURCE_DIR) / ".cache" / "scratch" / "switch-backup";
  std::error_code ec;
  fs::path p = base / name;
  for (int n = 2; fs::exists(p, ec); ++n) p = base / (std::string(name) + std::to_string(n));
  fs::create_directories(p);
  return p;
}
void Put(const fs::path& f, const std::string& text) {
  fs::create_directories(f.parent_path());
  std::ofstream(f, std::ios::binary) << text;
}
std::string Read(const fs::path& f) {
  std::ifstream in(f, std::ios::binary);
  return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}
}  // namespace

TEST(card_and_settings_are_copied) {
  const fs::path root = Fresh("full");
  Put(root / L"saves" / L"mc0" / L"BASLUS" / L"data", "progress");
  Put(root / L"launcher.ini", "[updates]\nchannel=nightly\n");
  Put(root / L"hp2native.ini", "[graphics]\n");
  fs::path made;
  std::wstring error;
  CHECK(switchbackup::Make(root, made, error));
  CHECK(made.parent_path() == root / L"saves" / L"backups");
  CHECK_EQ(Read(made / L"mc0" / L"BASLUS" / L"data"), std::string("progress"));
  CHECK_EQ(Read(made / L"launcher.ini"), std::string("[updates]\nchannel=nightly\n"));
  CHECK_EQ(Read(made / L"hp2native.ini"), std::string("[graphics]\n"));
  CHECK_EQ(Read(root / L"saves" / L"mc0" / L"BASLUS" / L"data"), std::string("progress"));  // the original stays

  fs::path second;  // a second one does not overwrite the first
  CHECK(switchbackup::Make(root, second, error));
  CHECK(second != made);
  // and the card restores from it
  Put(root / L"saves" / L"mc0" / L"BASLUS" / L"data", "changed");
  std::wstring kept;
  CHECK(userdata::RestoreCard(root / L"saves", made, kept, error));
  CHECK_EQ(Read(root / L"saves" / L"mc0" / L"BASLUS" / L"data"), std::string("progress"));
}

TEST(without_a_card_only_the_settings) {
  const fs::path root = Fresh("settings");
  Put(root / L"launcher.ini", "x");
  fs::path made;
  std::wstring error;
  CHECK(switchbackup::Make(root, made, error));
  CHECK(made.parent_path() == root / L"saves" / L"settings-backups");
  CHECK_EQ(Read(made / L"launcher.ini"), std::string("x"));
  CHECK(!fs::exists(root / L"saves" / L"backups"));
}

TEST(nothing_to_keep) {
  const fs::path root = Fresh("empty");
  fs::path made;
  std::wstring error;
  CHECK(switchbackup::Make(root, made, error));
  CHECK(made.empty());
  CHECK(!fs::exists(root / L"saves"));
}

MINITEST_MAIN()
