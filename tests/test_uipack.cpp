// UI Pack manifest validation (uipack.h, ADR 0027). Packs are built under the project's own scratch folder, never on the system drive.
#include "minitest.h"
#include <process.h>
#include "uipack.h"

#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <string>

namespace fs = std::filesystem;
using namespace uipack;

namespace {

const Version kGame{0, 4, 2}, kLauncher{0, 5, 0};
const std::string kBytes = "not really a png, just fixed test bytes";

// One folder per test process (pid), so parallel ctest runs never share files; removed when the process ends.
struct ScratchRoot {
  fs::path dir = fs::path(HP2_SOURCE_DIR) / ".cache" / "scratch" / "uipack-tests" / std::to_string(_getpid());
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

namespace {
// Manifest text with an arbitrary extra fragment spliced into the root, the compatibility object, the range or the art entry.
std::string Full(const std::string& root = "", const std::string& compat = "", const std::string& range = "", const std::string& art = "",
                 const std::string& artBody = "\"size\":10,\"scale\":2,") {
  return "{" + root + "\"format\":1,\"id\":\"t.pack\",\"name\":\"T\",\"version\":\"1.0.0\",\"author\":\"a\",\"license\":\"CC0-1.0\","
         "\"compatibility\":{" + compat + "\"game\":{" + range + "\"min\":\"0.4.0\"},\"launcher\":{\"min\":\"0.5.0\"}},"
         "\"art\":[{" + art + artBody + "\"path\":\"a/b.png\",\"sha256\":\"" + std::string(64, 'c') + "\"}]}";
}
}  // namespace

TEST(unknown_keys_rejected) {
  uipack::Manifest m;
  std::string err;
  CHECK(ParseManifest(Full(), m, err));
  CHECK(!ParseManifest(Full("\"extra\":1,"), m, err) && err.find("unknown key") != std::string::npos);
  CHECK(!ParseManifest(Full("", "\"extra\":1,"), m, err) && err.find("unknown key") != std::string::npos);
  CHECK(!ParseManifest(Full("", "", "\"extra\":\"1.0.0\","), m, err) && err.find("unknown key") != std::string::npos);
  CHECK(!ParseManifest(Full("", "", "", "\"extra\":1,"), m, err) && err.find("unknown key") != std::string::npos);
}

TEST(art_size_and_scale_validated) {
  uipack::Manifest m;
  std::string err;
  CHECK(!ParseManifest(Full("", "", "", "", "\"scale\":2,"), m, err) && err.find("size") != std::string::npos);  // missing size
  CHECK(!ParseManifest(Full("", "", "", "", "\"size\":10,"), m, err) && err.find("scale") != std::string::npos);  // missing scale
  CHECK(!ParseManifest(Full("", "", "", "", "\"size\":0,\"scale\":2,"), m, err));
  CHECK(!ParseManifest(Full("", "", "", "", "\"size\":67108865,\"scale\":2,"), m, err));
  CHECK(!ParseManifest(Full("", "", "", "", "\"size\":10,\"scale\":0,"), m, err) && err.find("scale") != std::string::npos);
  CHECK(!ParseManifest(Full("", "", "", "", "\"size\":10,\"scale\":17,"), m, err) && err.find("scale") != std::string::npos);
  CHECK(ParseManifest(Full("", "", "", "", "\"size\":10,\"scale\":16,"), m, err));
}

TEST(duplicate_art_paths_case_insensitive) {
  uipack::Manifest m;
  std::string err;
  const std::string e1 = "{\"path\":\"a/b.png\",\"sha256\":\"" + std::string(64, 'c') + "\",\"size\":10,\"scale\":2}";
  const std::string e2 = "{\"path\":\"A/B.PNG\",\"sha256\":\"" + std::string(64, 'd') + "\",\"size\":10,\"scale\":2}";
  const std::string head = Full();
  const std::string text = head.substr(0, head.find("\"art\":[")) + "\"art\":[" + e1 + "," + e2 + "]}";
  CHECK(!ParseManifest(text, m, err) && err.find("duplicate art path") != std::string::npos);
}

TEST(manifest_larger_than_max_rejected) {
  uipack::Manifest m;
  std::string err;
  CHECK(!ParseManifest(std::string(kMaxManifestBytes + 1, ' '), m, err) && err.find("too large") != std::string::npos);
  const fs::path d = Scratch("bigmanifest");
  Put(d / "manifest.json", std::string(kMaxManifestBytes + 1, ' '));
  CHECK(!Check(d, err));
  CHECK(err.find("too large") != std::string::npos);
}

TEST(reserved_device_names_rejected) {
  for (const char* p : {"con.png", "CON.png", "art/NUL.png", "nul", "art/com1.png", "COM9.dds", "lpt1.ttf", "a/Aux.b.png", "prn.png",
                        "art/con .png", "com\xC2\xB9.png", "LPT\xC2\xB2.png", "conin$.png", "con/x.png", "x/COM3/y.png"})
    CHECK(!PathIsSafe(p));
  CHECK(PathIsSafe("art/console.png") && PathIsSafe("art/com10.png") && PathIsSafe("art/lpt.png") && PathIsSafe("art/icon.png"));
  uipack::Manifest m;
  std::string err;
  const std::string sha(64, 'c');
  for (const char* p : {"con.png", "NUL.png", "COM1.png"}) {
    CHECK(!ParseManifest(Json(p, sha, 10), m, err));
    CHECK(err.find("unsafe art path") != std::string::npos);
  }
}

TEST(member_and_node_caps) {
  uipack::Manifest m;
  std::string err;
  std::string many = "{\"format\":1";
  for (std::size_t i = 0; i < kMaxObjectMembers + 1; ++i) many += ",\"k" + std::to_string(i) + "\":1";
  many += "}";
  CHECK(!ParseManifest(many, m, err) && err.find("too many members") != std::string::npos);
  // total node cap: nested arrays of arrays within the per-array limit
  std::string nodes = "{\"format\":1,\"x\":[";
  for (std::size_t i = 0; i < 20; ++i) {
    if (i) nodes += ",";
    nodes += "[";
    for (std::size_t j = 0; j < 2000; ++j) nodes += j ? ",1" : "1";
    nodes += "]";
  }
  nodes += "]}";
  CHECK(!ParseManifest(nodes, m, err) && err.find("too many JSON values") != std::string::npos);
}

TEST(symlink_or_junction_escape_rejected) {
  const fs::path d = Scratch("link");
  const fs::path outside = d.parent_path() / "link-outside";
  std::error_code ec;
  fs::remove_all(outside, ec);
  Put(outside / "hud.png", kBytes);
  const std::string sha = Sha(outside / "hud.png");
  bool made = false;
  fs::create_directory_symlink(outside, d / "art", ec);
  made = !ec;
  if (!made) {  // symlinks need a privilege: try a junction, which does not
    const std::string cmd = "mklink /J \"" + (d / "art").string() + "\" \"" + outside.string() + "\" >nul 2>&1";
    made = std::system(("\"" + cmd + "\"").c_str()) == 0 && fs::exists(d / "art" / "hud.png", ec);
  }
  if (!made) {
    std::printf("  note: cannot create a symlink or junction here, escape test skipped\n");
  } else {
    Put(d / "manifest.json", Json("art/hud.png", sha, kBytes.size()));
    std::string err;
    CHECK(!Check(d, err));
    CHECK(err.find("leaves the pack folder") != std::string::npos || err.find("plain file") != std::string::npos);
  }
  fs::remove(d / "art", ec);  // removes the link only, never the target
  fs::remove_all(outside, ec);
}

TEST(load_verified_checks_the_buffer) {
  const fs::path d = Scratch("loadv");
  Put(d / "a.png", kBytes);
  const std::string sha = Sha(d / "a.png");
  std::vector<std::uint8_t> bytes;
  std::string err;
  CHECK(LoadVerified(d / "a.png", kBytes.size(), sha, bytes, err) && bytes.size() == kBytes.size());
  CHECK(!LoadVerified(d / "a.png", kBytes.size(), std::string(64, 'a'), bytes, err) && bytes.empty());
  CHECK(!LoadVerified(d / "a.png", kBytes.size() - 1, sha, bytes, err));  // file is larger than declared
  CHECK(!LoadVerified(d / "a.png", kBytes.size() + 1, sha, bytes, err));  // file is smaller than declared
  CHECK(!LoadVerified(d / "nope.png", 5, sha, bytes, err));
}

MINITEST_MAIN()
