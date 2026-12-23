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
#include <string>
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

MINITEST_MAIN()
