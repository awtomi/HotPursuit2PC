// The memory card server (memcard.h), driven as the game drives it: two full saves in a row, folder handles, safe writes.
// Everything happens under the project's own scratch folder (.cache\scratch\memcard-tests) - never on a real save folder.
#include "minitest.h"
#include <process.h>
#include "memcard.h"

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

MINITEST_MAIN()
