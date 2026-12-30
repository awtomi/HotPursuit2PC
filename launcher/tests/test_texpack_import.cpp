// The texture pack import (texpack_import.h): names, PNG sizes, zip-slip, disk space, the swap that keeps the earlier import, cancel
// and the running game. Made-up files (PNG headers only) under a per-pid scratch folder.
#include <process.h>

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <string>
#include <utility>
#include <vector>

#include "minitest.h"
#include "texpack_import.h"
#include "userdata.h"

namespace fs = std::filesystem;
using hp2texpack::Status;

namespace {
fs::path Scratch(const char* tag) {
  const fs::path p = fs::path(HP2_SOURCE_DIR) / ".cache" / "scratch" / (std::string("test-texpack-") + tag + "-" + std::to_string(_getpid()));
  std::error_code ec;
  fs::remove_all(p, ec);
  fs::create_directories(p);
  return p;
}
void Drop(const fs::path& p) {
  std::error_code ec;
  fs::remove_all(p, ec);
}
std::string Png(unsigned w, unsigned h) {
  std::string s("\x89PNG\r\n\x1a\n\0\0\0\x0dIHDR", 16);
  for (const unsigned v : {w, h})
    for (int shift = 24; shift >= 0; shift -= 8) s += static_cast<char>((v >> shift) & 0xFF);
  return s;
}
void Put(const fs::path& f, const std::string& bytes) {
  fs::create_directories(f.parent_path());
  std::ofstream(f, std::ios::binary) << bytes;
}
// A stored zip of (entry name, bytes).
fs::path Zip(const fs::path& dir, const char* name, const std::vector<std::pair<std::string, std::string>>& entries) {
  std::vector<userdata::ZipSource> files;
  int i = 0;
  for (const auto& e : entries) {
    const fs::path src = dir / "src" / (std::string(name) + "-" + std::to_string(i++));
    Put(src, e.second);
    files.push_back({e.first, src});
  }
  std::wstring error;
  const fs::path zip = dir / name;
  CHECK(userdata::WriteZip(zip, files, error));
  return zip;
}
const std::string kA = "0123456789ABCDEF-16x8.png", kB = "FEDCBA9876543210-32x32.png";
}  // namespace

TEST(names) {
  unsigned w = 0, h = 0;
  CHECK(hp2texpack::ParseName(kA, &w, &h) && w == 16 && h == 8);
  CHECK(hp2texpack::ParseName("0123456789abcdef-4096x1.PNG"));
  for (const char* bad : {"0123456789ABCDE-16x8.png", "0123456789ABCDEG-16x8.png", "0123456789ABCDEF-0x8.png", "0123456789ABCDEF-16x8.jpg",
                          "0123456789ABCDEF-16.png", "0123456789ABCDEF-5000x8.png", "manifest.csv", "0123456789ABCDEF-16x8.png.exe"})
    CHECK(!hp2texpack::ParseName(bad));
}

TEST(imports_keeps_the_earlier_one_and_flattens_one_folder) {
  const fs::path d = Scratch("ok"), tex = d / "textures";
  Put(tex / "replace" / "disc" / kA, "the generated pack");
  hp2texpack::Options o;
  o.textures = tex;
  o.zip = Zip(d, "one.zip", {{kA, Png(64, 32)}, {"pack/" + kB, Png(32, 32)}});
  hp2texpack::Result r = hp2texpack::Import(o);
  CHECK(r.status == Status::Ok && r.files == 2 && r.previous.empty());
  CHECK(fs::exists(tex / "replace" / "best" / kA) && fs::exists(tex / "replace" / "best" / kB));
  CHECK(fs::exists(tex / "replace" / "disc" / kA) && !fs::exists(tex / ".import-staging"));
  o.zip = Zip(d, "two.zip", {{kB, Png(64, 64)}});
  r = hp2texpack::Import(o);
  CHECK(r.status == Status::Ok && r.files == 1);
  CHECK(!r.previous.empty() && fs::exists(r.previous / kA) && fs::exists(r.previous / kB));
  CHECK(r.previous.parent_path() == tex / "_to_delete");
  CHECK(!fs::exists(tex / "replace" / "best" / kA) && fs::exists(tex / "replace" / "best" / kB));
  Drop(d);
}

TEST(refuses_whole_and_changes_nothing) {
  const fs::path d = Scratch("bad"), tex = d / "textures";
  Put(tex / "replace" / "best" / kA, "earlier");
  hp2texpack::Options o;
  o.textures = tex;
  const auto run = [&](const std::vector<std::pair<std::string, std::string>>& entries) {
    o.zip = Zip(d, "bad.zip", entries);
    return hp2texpack::Import(o);
  };
  CHECK(run({{kA, Png(64, 32)}, {"readme.txt", "x"}}).status == Status::BadName);
  CHECK(run({{"a/b/" + kA, Png(64, 32)}}).status == Status::BadName);
  CHECK(run({{kA, Png(64, 32)}, {"x/" + kA, Png(64, 32)}}).status == Status::BadName);  // one name twice
  CHECK(run({{"../" + kA, Png(64, 32)}}).status == Status::Unsafe);
  CHECK(run({{"C:/" + kA, Png(64, 32)}}).status == Status::Unsafe);
  CHECK(run({{kA, "not a png, but long enough to read"}}).status == Status::BadImage);
  CHECK(run({{kA, Png(64, 40)}}).status == Status::BadImage);    // not the same multiple on both sides
  CHECK(run({{kA, Png(144, 72)}}).status == Status::BadImage);   // 9x
  CHECK(run({}).status == Status::Empty);
  o.zip = d / "missing.zip";
  CHECK(hp2texpack::Import(o).status == Status::OpenFailed);
  Put(d / "junk.zip", "this is not a zip file at all, only text");
  o.zip = d / "junk.zip";
  CHECK(hp2texpack::Import(o).status == Status::Corrupt);
  CHECK(fs::exists(tex / "replace" / "best" / kA) && !fs::exists(tex / "_to_delete") && !fs::exists(tex / ".import-staging"));
  CHECK(!fs::exists(d / kA));
  Drop(d);
}

TEST(disk_space_cancel_and_running_game) {
  const fs::path d = Scratch("stop"), tex = d / "textures";
  hp2texpack::Options o;
  o.textures = tex;
  o.zip = Zip(d, "one.zip", {{kA, Png(64, 32)}, {kB, Png(64, 64)}});
  o.freeBytes = 1;
  hp2texpack::Result r = hp2texpack::Import(o);
  CHECK(r.status == Status::NoSpace && r.need > hp2texpack::kSpareBytes);
  o.freeBytes = hp2texpack::kAskDisk;
  std::atomic<bool> cancel{false};
  o.cancel = &cancel;
  o.progress = [&](double, const std::wstring&) { cancel = true; };  // after the first file started
  CHECK(hp2texpack::Import(o).status == Status::Cancelled);
  cancel = false;
  o.progress = nullptr;
  o.gameRunning = [] { return true; };
  CHECK(hp2texpack::Import(o).status == Status::GameRunning);
  int asked = 0;
  o.gameRunning = [&] { return ++asked > 1; };  // started while the files were unpacked
  CHECK(hp2texpack::Import(o).status == Status::GameRunning);
  CHECK(!fs::exists(tex / "replace" / "best") && !fs::exists(tex / ".import-staging"));
  Drop(d);
}

MINITEST_MAIN()

// End to end with a real pack, only when asked: HP2_TEXPACK_E2E_ZIP = the .zip, HP2_TEXPACK_E2E_DIR = a throwaway textures folder.
TEST(end_to_end_with_a_given_pack) {
  const char* zip = std::getenv("HP2_TEXPACK_E2E_ZIP");
  const char* dir = std::getenv("HP2_TEXPACK_E2E_DIR");
  if (!zip || !dir) return;
  hp2texpack::Options o;
  o.zip = zip;
  o.textures = dir;
  const hp2texpack::Result r = hp2texpack::Import(o);
  CHECK(r.status == Status::Ok);
  unsigned n = 0;
  for (const auto& e : fs::directory_iterator(o.textures / "replace" / "best")) n += e.is_regular_file() ? 1u : 0u;
  CHECK(n == r.files);
  std::printf("end to end: %u textures imported\n", r.files);
}
