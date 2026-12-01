// UI Pack manifest validation (uipack.h, ADR 0027). Packs are built under the project's own scratch folder, never on the system drive.
#include "minitest.h"
#include "uipack.h"

#include <fstream>
#include <string>

namespace fs = std::filesystem;
using namespace uipack;

namespace {

const Version kGame{0, 4, 2}, kLauncher{0, 5, 0};
const std::string kBytes = "not really a png, just fixed test bytes";

fs::path Scratch(const char* name) {
  const fs::path p = fs::path(HP2_SOURCE_DIR) / ".cache" / "scratch" / "uipack-tests" / name;
  std::error_code ec;
  fs::remove_all(p, ec);
  fs::create_directories(p, ec);
  return p;
}
void Put(const fs::path& file, const std::string& text) {
  std::error_code ec;
  fs::create_directories(file.parent_path(), ec);
  std::ofstream(file, std::ios::binary) << text;
}
std::string Json(const std::string& path, const std::string& sha, std::uint64_t size, const std::string& gameMin = "0.4.0") {
  return "{\"format\":1,\"id\":\"t.pack\",\"name\":\"T\",\"version\":\"1.0.0\",\"author\":\"a\",\"license\":\"CC0-1.0\","
         "\"compatibility\":{\"game\":{\"min\":\"" + gameMin + "\"},\"launcher\":{\"min\":\"0.5.0\"}},"
         "\"art\":[{\"path\":\"" + path + "\",\"sha256\":\"" + sha + "\",\"size\":" + std::to_string(size) + ",\"scale\":2}]}";
}
std::string Sha(const fs::path& f) {
  std::string h;
  CHECK(Sha256File(f, h));
  return h;
}
bool Check(const fs::path& dir, std::string& err) {
  uipack::Manifest m;
  const bool ok = Validate(dir, kGame, kLauncher, m, err);
  CHECK(ok == !m.art.empty());  // a rejected pack leaves nothing behind
  return ok;
}

}  // namespace

TEST(sha256_known_vector) {
  const fs::path d = Scratch("sha");
  Put(d / "abc.bin", "abc");
  CHECK(Sha(d / "abc.bin") == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
}

TEST(valid_manifest) {
  const fs::path d = Scratch("valid");
  Put(d / "art" / "hud.png", kBytes);
  Put(d / "manifest.json", Json("art/hud.png", Sha(d / "art" / "hud.png"), kBytes.size()));
  std::string err;
  uipack::Manifest m;
  CHECK(Validate(d, kGame, kLauncher, m, err));
  CHECK(m.id == "t.pack" && m.art.size() == 1 && m.art[0].scale == 2);
}

TEST(path_traversal_rejected) {
  const fs::path d = Scratch("trav");
  Put(d / "art" / "hud.png", kBytes);
  Put(d.parent_path() / "outside.png", kBytes);
  const std::string sha = Sha(d / "art" / "hud.png");
  std::string err;
  for (const char* p : {"../outside.png", "art/../../outside.png", "art/./hud.png", "art\\\\hud.png", "art//hud.png"}) {
    Put(d / "manifest.json", Json(p, sha, kBytes.size()));
    CHECK(!Check(d, err));
    CHECK(err.find("unsafe art path") != std::string::npos);
  }
  CHECK(!PathIsSafe("..") && !PathIsSafe("a/../b.png") && PathIsSafe("a/b.png") && !PathIsSafe("a/b.exe"));
}

TEST(absolute_path_rejected) {
  const fs::path d = Scratch("abs");
  Put(d / "art" / "hud.png", kBytes);
  const std::string sha = Sha(d / "art" / "hud.png");
  std::string err;
  for (const char* p : {"C:/Windows/x.png", "/etc/x.png", "\\\\\\\\server\\\\share\\\\x.png", "C:x.png"}) {
    Put(d / "manifest.json", Json(p, sha, kBytes.size()));
    CHECK(!Check(d, err));
    CHECK(err.find("unsafe art path") != std::string::npos);
  }
}

TEST(wrong_sha256_rejected) {
  const fs::path d = Scratch("sha-bad");
  Put(d / "art" / "hud.png", kBytes);
  Put(d / "manifest.json", Json("art/hud.png", std::string(64, 'a'), kBytes.size()));
  std::string err;
  CHECK(!Check(d, err));
  CHECK(err.find("SHA-256") != std::string::npos);
  Put(d / "manifest.json", Json("art/hud.png", Sha(d / "art" / "hud.png"), kBytes.size() + 1));  // wrong size
  CHECK(!Check(d, err));
  CHECK(err.find("size") != std::string::npos);
}

TEST(incompatible_version_rejected) {
  const fs::path d = Scratch("ver");
  Put(d / "art" / "hud.png", kBytes);
  Put(d / "manifest.json", Json("art/hud.png", Sha(d / "art" / "hud.png"), kBytes.size(), "9.0.0"));
  std::string err;
  CHECK(!Check(d, err));
  CHECK(err.find("game version") != std::string::npos);
  Version v;
  CHECK(ParseVersion("1.2.3", v) && !ParseVersion("1.2", v) && !ParseVersion("1.2.x", v) && Compare({1, 2, 3}, {1, 10, 0}) < 0);
}

TEST(missing_file_rejected) {
  const fs::path d = Scratch("missing");
  Put(d / "manifest.json", Json("art/nothing.png", std::string(64, 'b'), 10));
  std::string err;
  CHECK(!Check(d, err));
  CHECK(err.find("missing file") != std::string::npos);
  CHECK(!Check(Scratch("no-manifest"), err));
}

TEST(malformed_manifest_rejected) {
  uipack::Manifest m;
  std::string err;
  CHECK(!ParseManifest("{\"format\":1,", m, err));
  CHECK(!ParseManifest("{\"format\":1} trailing", m, err));
  CHECK(!ParseManifest("{\"format\":1,\"format\":1}", m, err));
  CHECK(!ParseManifest("[]", m, err));
}

MINITEST_MAIN()
