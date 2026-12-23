// The memory card server (memcard.h), driven as the game drives it: two full saves in a row, folder handles, safe writes.
// Everything happens under the project's own scratch folder (.cache\scratch\memcard-tests) - never on a real save folder.
#include "minitest.h"
#include <process.h>
#include "autosave_default.h"
#include "memcard.h"

#include <algorithm>
#include <cstring>
#include <fstream>
#include <iterator>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace fs = std::filesystem;

namespace {

struct ScratchRoot {  // one folder per test process; removed when the process ends
  fs::path dir = fs::path(HP2_SOURCE_DIR) / ".cache" / "scratch" / "memcard-tests" / std::to_string(_getpid());
  ~ScratchRoot() {
    std::error_code ec;
    fs::remove_all(dir, ec);
  }
};
const ScratchRoot g_scratchRoot;

fs::path Scratch(const char* name) {
  const fs::path p = g_scratchRoot.dir / name;
  std::error_code ec;
  fs::remove_all(p, ec);
  fs::create_directories(p, ec);
  return p;
}
std::string Get(const fs::path& file) {
  std::ifstream f(file, std::ios::binary);
  return std::string(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
}

constexpr std::uint32_t kBuffer = 0x1000;  // guest address of the data buffer
std::vector<std::uint8_t> g_guest(0x40000);

std::int32_t Call(std::uint32_t fn, const std::vector<std::uint32_t>& send) {
  std::uint32_t recv[4] = {};
  REQUIRE(mc::Service(fn, send.data(), static_cast<std::uint32_t>(send.size() * 4), recv, sizeof recv, g_guest.data(),
                      static_cast<std::uint32_t>(g_guest.size())));
  return static_cast<std::int32_t>(recv[0]);
}
std::int32_t ByName(std::uint32_t fn, const std::string& name, std::uint32_t flags) {
  std::vector<std::uint32_t> send(261);
  send[2] = flags;
  std::memcpy(reinterpret_cast<char*>(send.data()) + 20, name.c_str(), name.size() + 1);
  return Call(fn, send);
}
std::int32_t Open(const std::string& name, std::uint32_t flags) { return ByName(0x02, name, flags); }
std::int32_t Delete(const std::string& name) { return ByName(0x0F, name, 0); }
std::int32_t FileCmd(std::uint32_t fn, std::int32_t handle, std::uint32_t size = 0, std::uint32_t buffer = 0) {
  std::vector<std::uint32_t> send(12);
  send[0] = static_cast<std::uint32_t>(handle);
  send[3] = size;
  send[6] = buffer;
  return Call(fn, send);
}
std::int32_t Close(std::int32_t h) { return FileCmd(0x03, h); }
std::int32_t Write(std::int32_t h, const std::string& data) {
  std::memcpy(g_guest.data() + kBuffer, data.data(), data.size());
  return FileCmd(0x06, h, static_cast<std::uint32_t>(data.size()), kBuffer);
}

const std::string kFolder = "/BASLUS-20362HP2";
const std::string kRecord = kFolder + "/BASLUS-20362HP2";

void WriteFile(const std::string& name, const std::string& data) {
  const std::int32_t h = Open(name, 0x203);
  REQUIRE(h >= 0);
  CHECK_EQ(Write(h, data), static_cast<std::int32_t>(data.size()));
  CHECK_EQ(Close(h), 0);
}

// One save in the game's own order: look at the folder (flags 1), make it or drop its icon.sys, then the three files.
void Save(const std::string& record) {
  const std::int32_t folder = Open(kFolder, 1);
  if (folder == -4) {
    CHECK_EQ(Open(kFolder, 0x40), 0);
  } else {
    REQUIRE(folder >= 0);  // anything else makes the game abort the save
    CHECK_EQ(Close(folder), 0);
    CHECK_EQ(Delete(kFolder + "/icon.sys"), 0);
  }
  WriteFile(kRecord, record);
  WriteFile(kFolder + "/icon.sys", "icon");
  WriteFile(kFolder + "/nfs6.ico", "ico");
}

}  // namespace

TEST(a_second_save_over_the_first_works) {
  const fs::path saves = Scratch("twice");
  mc::SetRoot(saves);
  const fs::path file = saves / "mc0" / "BASLUS-20362HP2" / "BASLUS-20362HP2";
  Save(std::string(70880, 'a'));
  CHECK(Get(file) == std::string(70880, 'a'));
  Save(std::string(70880, 'b'));
  CHECK(Get(file) == std::string(70880, 'b'));
}

TEST(a_folder_handle_only_closes) {
  mc::SetRoot(Scratch("folder"));
  CHECK_EQ(Open(kFolder, 1), -4);
  CHECK_EQ(Open(kFolder, 0x40), 0);
  CHECK_EQ(Open(kFolder, 0x40), -4);  // making it again is refused
  CHECK_EQ(Open(kFolder, 0x203), -5);
  const std::int32_t h = Open(kFolder, 1);
  REQUIRE(h >= 0);
  CHECK(FileCmd(0x05, h, 4, kBuffer) < 0);  // read
  CHECK(FileCmd(0x06, h, 4, kBuffer) < 0);  // write
  CHECK(FileCmd(0x04, h) < 0);              // seek
  CHECK(FileCmd(0x0A, h) < 0);              // flush
  CHECK_EQ(Close(h), 0);
  CHECK(Close(h) < 0);
}

TEST(an_interrupted_write_keeps_the_save) {
  const fs::path saves = Scratch("cut");
  mc::SetRoot(saves);
  const fs::path dir = saves / "mc0" / "BASLUS-20362HP2", file = dir / "BASLUS-20362HP2";
  Save("first");
  const std::int32_t h = Open(kRecord, 0x203);
  REQUIRE(h >= 0);
  CHECK_EQ(Write(h, "XX"), 2);
  CHECK(Get(file) == "first");  // not touched before Close
  mc::SetRoot(saves);           // the run ends here: the handle is never closed
  CHECK(Get(file) == "first");
  for (const auto& e : fs::directory_iterator(dir)) CHECK(e.path().extension() != ".hp2tmp");
  // a run that was killed leaves its temporary file: the next start drops it
  std::ofstream(dir / "BASLUS-20362HP2.7.hp2tmp") << "half";
  mc::SetRoot(saves);
  CHECK(!fs::exists(dir / "BASLUS-20362HP2.7.hp2tmp"));
  CHECK(Get(file) == "first");
}

TEST(a_failed_write_keeps_the_save) {
  const fs::path saves = Scratch("fail");
  mc::SetRoot(saves);
  const fs::path file = saves / "mc0" / "BASLUS-20362HP2" / "BASLUS-20362HP2";
  Save("first");
  const std::int32_t h = Open(kRecord, 0x203);
  REQUIRE(h >= 0);
  FileCmd(0x06, h, 64, static_cast<std::uint32_t>(g_guest.size()));  // a buffer outside the guest's memory
  CHECK(Close(h) < 0);
  CHECK(Get(file) == "first");
}

TEST(the_previous_save_is_kept) {
  const fs::path saves = Scratch("previous");
  mc::SetRoot(saves);
  const fs::path kept = saves / "_previous" / "BASLUS-20362HP2" / "BASLUS-20362HP2";
  Save("first");
  CHECK(!fs::exists(kept));  // nothing before the first save
  Save("second");
  CHECK(Get(kept) == "first");
  Save("second");  // the same bytes again: the older save stays
  CHECK(Get(kept) == "first");
  Save("third");
  CHECK(Get(kept) == "second");
}

// The names of the files below a folder.
std::vector<std::string> Files(const fs::path& dir) {
  std::vector<std::string> out;
  std::error_code ec;
  for (const auto& e : fs::recursive_directory_iterator(dir, ec))
    if (e.is_regular_file()) out.push_back(e.path().filename().string());
  std::sort(out.begin(), out.end());
  return out;
}

TEST(overwriting_does_not_pile_up_deleted_folders) {
  const fs::path saves = Scratch("growth");
  mc::SetRoot(saves);
  for (const char* record : {"a", "b", "c", "d", "e"}) Save(record);
  CHECK(!fs::exists(saves / "_deleted"));
  CHECK(Get(saves / "_previous" / "BASLUS-20362HP2" / "icon.sys") == "icon");
  CHECK(Get(saves / "mc0" / "BASLUS-20362HP2" / "icon.sys") == "icon");
}

TEST(a_save_the_player_deletes_is_recovered_whole) {
  // icon.sys first or last: either way it ends in _deleted with the other files
  for (const bool iconFirst : {true, false}) {
    const fs::path saves = Scratch(iconFirst ? "del-first" : "del-last");
    mc::SetRoot(saves);
    Save("career");
    Save("career 2");  // (an overwrite before it)
    if (iconFirst) CHECK_EQ(Delete(kFolder + "/icon.sys"), 0);
    CHECK_EQ(Delete(kRecord), 0);
    CHECK_EQ(Delete(kFolder + "/nfs6.ico"), 0);
    if (!iconFirst) CHECK_EQ(Delete(kFolder + "/icon.sys"), 0);
    CHECK_EQ(Delete(kFolder), 0);
    CHECK(!fs::exists(saves / "mc0" / "BASLUS-20362HP2"));
    const std::vector<std::string> expected = {"BASLUS-20362HP2", "icon.sys", "nfs6.ico"};
    CHECK(Files(saves / "_deleted") == expected);
  }
}

// The "(before saving)" folders under <saves>\backups, oldest first.
std::vector<fs::path> RunBackups(const fs::path& saves) {
  std::vector<fs::path> out;
  std::error_code ec;
  for (const auto& e : fs::directory_iterator(saves / "backups", ec))
    if (e.path().filename().wstring().ends_with(L" (before saving)")) out.push_back(e.path());
  std::sort(out.begin(), out.end());
  return out;
}

TEST(one_backup_of_the_card_per_run_holds_it_as_the_run_found_it) {
  const fs::path saves = Scratch("run-backup");
  mc::SetRoot(saves);
  Save("run1 save");  // (records of one length: an open without truncation keeps a longer tail)
  // on an empty card: nothing to keep
  CHECK(RunBackups(saves).empty());
  CHECK(mc::TakeBackupReport().empty());
  mc::SetRoot(saves);  // the next run
  Save("run2 save");
  Save("run2 more");
  REQUIRE(RunBackups(saves).size() == 1);
  const fs::path kept = RunBackups(saves)[0] / "mc0" / "BASLUS-20362HP2";
  CHECK(Get(kept / "BASLUS-20362HP2") == "run1 save");
  CHECK(Get(kept / "icon.sys") == "icon");  // taken before the game deletes it
  CHECK(Get(kept / "nfs6.ico") == "ico");
  CHECK(mc::TakeBackupReport().find("(before saving)") != std::string::npos);
  CHECK(mc::TakeBackupReport().empty());  // once
  mc::SetRoot(saves);
  Save("run3 save");
  REQUIRE(RunBackups(saves).size() == 2);
  CHECK(Get(RunBackups(saves)[1] / "mc0" / "BASLUS-20362HP2" / "BASLUS-20362HP2") == "run2 more");
}

TEST(opening_the_record_for_writing_also_takes_the_backup) {
  const fs::path saves = Scratch("open-backup");
  mc::SetRoot(saves);
  Save("first");
  mc::SetRoot(saves);
  const std::int32_t h = Open(kRecord, 1);  // reading changes nothing
  REQUIRE(h >= 0);
  Close(h);
  CHECK(RunBackups(saves).empty());
  WriteFile(kRecord, "second");
  REQUIRE(RunBackups(saves).size() == 1);
  CHECK(Get(RunBackups(saves)[0] / "mc0" / "BASLUS-20362HP2" / "BASLUS-20362HP2") == "first");
}

TEST(a_failed_backup_does_not_stop_the_save) {
  const fs::path saves = Scratch("backup-fails");
  mc::SetRoot(saves);
  Save("first");
  std::ofstream(saves / "backups") << "a file where the folder should be";
  mc::SetRoot(saves);
  Save("second");
  CHECK(Get(saves / "mc0" / "BASLUS-20362HP2" / "BASLUS-20362HP2") == "second");
  CHECK(Get(saves / "_previous" / "BASLUS-20362HP2" / "BASLUS-20362HP2") == "first");
  CHECK(mc::TakeBackupReport().find("failed") != std::string::npos);
}

TEST(the_backups_of_the_runs_rotate_apart_from_those_of_restores) {
  const fs::path saves = Scratch("rotate");
  mc::SetRoot(saves);
  Save("first");
  for (int d = 1; d <= 10; ++d) {
    char day[32];
    std::snprintf(day, sizeof day, "2026-01-%02d 10-00-00", d);
    for (const char* tag : {" (before saving)", " (before restoring)"}) {
      fs::create_directories(saves / "backups" / (std::string(day) + tag) / "mc0");
    }
  }
  mc::SetRoot(saves);
  Save("second");
  CHECK_EQ(RunBackups(saves).size(), 10u);  // the eleventh removed the oldest of its own kind
  CHECK(!fs::exists(saves / "backups" / "2026-01-01 10-00-00 (before saving)"));
  CHECK(fs::exists(saves / "backups" / "2026-01-02 10-00-00 (before saving)"));
  for (int d = 1; d <= 10; ++d) {
    char name[64];
    std::snprintf(name, sizeof name, "2026-01-%02d 10-00-00 (before restoring)", d);
    CHECK(fs::exists(saves / "backups" / name));
  }
}

TEST(autosave_is_turned_on_only_when_there_is_no_save) {
  const auto look = [](autosave::FirstLook& first, const std::string& name, std::int32_t result) {
    std::vector<std::uint32_t> send(261);
    send[2] = 1;
    std::memcpy(send.data() + 5, name.c_str(), name.size() + 1);
    return first.NoSave(0x02, send.data(), send.size(), result);
  };
  autosave::FirstLook empty;
  CHECK(!look(empty, kFolder, -4));  // not the record
  CHECK(look(empty, kRecord, -4));
  CHECK(!look(empty, kRecord, -4));  // once per run: switching it off before the first save stays off
  autosave::FirstLook saved;
  CHECK(!look(saved, kRecord, 3));
  CHECK(!look(saved, kRecord, -4));
  CHECK(autosave::Allowed(nullptr, L""));
  CHECK(autosave::Allowed("1", L"enhanced"));
  CHECK(!autosave::Allowed("0", L""));
  CHECK(!autosave::Allowed(nullptr, L"ps2"));
}

namespace {
// The game's words the two autosave rules read, as a map: the Autosave screen open, its saver just done with the card check.
constexpr std::uint32_t kObject = 0x00500000, kCard = 0x00600000;
struct Game {
  std::map<std::uint32_t, std::uint32_t> words;
  Game() {
    words[autosave::kScreen] = kObject;
    words[kObject + 60] = 1;              // the saver runs
    words[kObject + 24] = 2;              // state: card check done
    words[kObject + 28] = 1;              // mark
    words[kObject + 12] = kObject + 32;   // its wrapper
    words[kObject + 32] = kCard;          // the card object
    words[kCard + 376] = autosave::kCardVtable;
    words[kCard + 1460] = 1;              // a save exists
  }
  bool Skip(std::uint32_t fn = 0x03) {
    return autosave::SkipOverwriteQuestion(
        fn, [this](std::uint32_t a) { return words.count(a) ? words[a] : 0u; }, [this](std::uint32_t a, std::uint32_t v) { words[a] = v; },
        [](std::uint32_t a, std::uint32_t n) { return static_cast<std::uint64_t>(a) + n <= 0x02000000; });
  }
  autosave::Question Question() {
    return autosave::QuestionShown([this](std::uint32_t a) { return words.count(a) ? words[a] : 0u; },
                                   [](std::uint32_t a, std::uint32_t n) { return static_cast<std::uint64_t>(a) + n <= 0x02000000; });
  }
};
}  // namespace

TEST(autosave_overwrites_without_the_question) {
  for (const std::uint32_t fn : {0x03u, 0x72u}) {
    Game g;
    CHECK(g.Skip(fn));
    CHECK_EQ(g.words[kCard + 1460], 0u);
  }
}

TEST(the_question_stays_unless_every_check_holds) {
  const std::pair<std::uint32_t, std::uint32_t> changes[] = {
      {autosave::kScreen, 0},          {autosave::kScreen, 0x02000000}, {autosave::kScreen, kObject + 2},
      {kObject + 24, 1},               {kObject + 24, 6},               {kObject + 24, 7},
      {kObject + 24, 15},              {kObject + 60, 0},               {kObject + 28, 0},
      {kObject + 12, kObject + 36},    {kObject + 32, 0},               {kObject + 32, 0x01FFFF00},
      {kObject + 32, kCard + 2},       {kCard + 376, 0x002AD5A0},       {kCard + 1460, 0},
  };
  for (const auto& [address, value] : changes) {
    Game g;
    g.words[address] = value;
    const auto before = g.words[kCard + 1460];
    CHECK(!g.Skip());
    CHECK_EQ(g.words[kCard + 1460], before);
  }
  for (const std::uint32_t fn : {0x02u, 0x05u, 0x0Fu}) {
    Game g;
    CHECK(!g.Skip(fn));
    CHECK_EQ(g.words[kCard + 1460], 1u);
  }
}

TEST(saving_by_hand_is_never_touched_and_still_asks) {
  Game g;  // Options > Save/Load > Save: the other screen's object, the same state, mark and save
  g.words[autosave::kScreen] = 0;
  g.words[autosave::kManualScreen] = kObject;
  g.words[kObject + 20] = 2;
  CHECK(!g.Skip());
  CHECK_EQ(g.words[kCard + 1460], 1u);
  CHECK(g.Question() == autosave::Question::None);
  g.words[kObject + 20] = 7;
  CHECK(g.Question() == autosave::Question::Manual);
  Game a;
  a.words[kObject + 24] = 7;
  CHECK(a.Question() == autosave::Question::Autosave);
}

TEST(when_the_autosave_still_asks) {
  CHECK(!autosave::AsksBeforeOverwrite(nullptr, L""));  // the default: it does not
  CHECK(!autosave::AsksBeforeOverwrite("0", L"enhanced"));
  CHECK(autosave::AsksBeforeOverwrite("1", L""));
  CHECK(autosave::AsksBeforeOverwrite(nullptr, L"ps2"));  // PlayStation 2 Native Edition: as the console
}

MINITEST_MAIN()
