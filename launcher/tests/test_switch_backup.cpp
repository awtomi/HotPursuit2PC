// The copy made before one build gives way to another (switch_backup.h): the card and the two settings files, nothing moved.
#include <windows.h>

#include <filesystem>
#include <fstream>
#include <iterator>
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

TEST(a_failed_copy_is_an_error_and_leaves_nothing) {
  const fs::path root = Fresh("fails");
  Put(root / L"saves" / L"mc0" / L"BASLUS" / L"data", "progress");
  Put(root / L"launcher.ini", "x");
  const auto held = [](const fs::path& f) { return CreateFileW(f.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr); };  // (shared with nobody)
  for (const fs::path& f : {root / L"saves" / L"mc0" / L"BASLUS" / L"data", root / L"launcher.ini"}) {  // the card, then the settings
    const HANDLE h = held(f);
    REQUIRE(h != INVALID_HANDLE_VALUE);
    fs::path made;
    std::wstring error;
    CHECK(!switchbackup::Make(root, made, error));
    CHECK(!error.empty());
    CHECK(made.empty());
    CHECK(fs::is_empty(root / L"saves" / L"backups"));
    switchbackup::Marker m;
    CHECK(switchbackup::AtStart(root, L"0.6.1", L"0.6.2", m, error) == switchbackup::Start::Failed);
    CHECK(m.version.empty());
    CloseHandle(h);
  }
  switchbackup::Marker m;  // the next start tries again
  std::wstring error;
  CHECK(switchbackup::AtStart(root, L"0.6.1", L"0.6.2", m, error) == switchbackup::Start::Made);
}

TEST(a_card_that_cannot_be_read_is_not_an_empty_card) {
  const fs::path root = Fresh("unreadable");
  Put(root / L"saves" / L"mc0", "a file where the folder should be");
  Put(root / L"launcher.ini", "x");
  fs::path made;
  std::wstring error;
  CHECK(!switchbackup::Make(root, made, error));
  CHECK(!error.empty());
}

TEST(the_marker_counts_once_and_only_for_the_card_it_holds) {
  using switchbackup::Start;
  const fs::path root = Fresh("marker");
  const fs::path data = root / L"saves" / L"mc0" / L"BASLUS" / L"data";
  Put(data, "progress");
  switchbackup::Marker m;
  std::wstring error;
  const auto count = [&] { return std::distance(fs::directory_iterator(root / L"saves" / L"backups"), fs::directory_iterator()); };
  CHECK(switchbackup::AtStart(root, L"0.6.1", L"0.6.2", m, error) == Start::Made);
  CHECK(m.version == L"0.6.2");
  CHECK(fs::is_directory(root / L"saves" / m.name));
  const switchbackup::Marker kept = m;
  CHECK(switchbackup::AtStart(root, L"0.6.1", L"0.6.2", m, error) == Start::AlreadyKept);
  CHECK_EQ(count(), 1);
  // the update did not happen: the old version starts again and the marker ends
  CHECK(switchbackup::AtStart(root, L"0.6.1", L"0.6.1", m, error) == Start::SameVersion);
  CHECK(m.version.empty() && m.name.empty());
  // the game saved after the backup, without the launcher (same size, other bytes)
  m = kept;
  Put(data, "PROGRESS");
  CHECK(switchbackup::AtStart(root, L"0.6.1", L"0.6.2", m, error) == Start::Made);
  CHECK(m.name != kept.name);
  CHECK_EQ(count(), 2);
  // for another version; written by 0.6.1 (no name); its backup is gone
  switchbackup::Marker other = m;
  CHECK(switchbackup::AtStart(root, L"0.6.1", L"0.6.3", other, error) == Start::Made);
  switchbackup::Marker old{L"0.6.2", L""};
  CHECK(switchbackup::AtStart(root, L"0.6.1", L"0.6.2", old, error) == Start::Made);
  switchbackup::Marker gone{L"0.6.2", L"backups\\none"};
  CHECK(switchbackup::AtStart(root, L"0.6.1", L"0.6.2", gone, error) == Start::Made);
}

TEST(a_first_run_keeps_only_a_card_that_is_there) {
  using switchbackup::Start;
  const fs::path fresh = Fresh("first");
  Put(fresh / L"launcher.ini", "x");
  switchbackup::Marker m;
  std::wstring error;
  CHECK(switchbackup::AtStart(fresh, L"", L"0.6.2", m, error) == Start::FirstRun);
  CHECK(!fs::exists(fresh / L"saves"));
  Put(fresh / L"saves" / L"mc0" / L"BASLUS" / L"data", "from a version that kept no number");
  CHECK(switchbackup::AtStart(fresh, L"", L"0.6.2", m, error) == Start::Made);
}

TEST(the_launcher_backs_up_first_and_says_when_it_failed) {
  const std::string main = Read(fs::path(HP2_SOURCE_DIR) / "launcher" / "src" / "main.cpp");
  const auto start = main.find("int WINAPI wWinMain"), backup = main.find("BackupAtVersionChange();", start);
  CHECK(start != std::string::npos && backup != std::string::npos);
  CHECK(backup < main.find("EnforceProfile();", start));  // before anything of the settings is written
  const auto check = main.find("void CheckVersionChange()"), failed = main.find("if (!g.backupProblem.empty())", check);
  CHECK(failed < main.find("g.cfg.lastVersion = kShownVersion;", check));  // not counted as started: the next start tries again
}

MINITEST_MAIN()
