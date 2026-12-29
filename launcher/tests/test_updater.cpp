// The updater's pure parts (updater.h): version compare, the release JSON (canned answers), the SHA-256 check. No network.
#include <cctype>
#include <fstream>

#include "minitest.h"
#include "updater.h"

using namespace update;

namespace {
const char* kHex = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";
std::string Canned(const std::string& tag, bool withSetup, const std::string& digest, const std::string& notes) {
  const std::string base = "https://github.com/awtomi/HotPursuit2PC/releases/download/" + tag + "/HotPursuit2PC-" + tag;
  std::string j = "{\"tag_name\":\"" + tag + "\",\"draft\":false,\"prerelease\":false,\"body\":\"" + notes + "\",\"assets\":[";
  j += "{\"name\":\"HotPursuit2PC-" + tag + "-win64.zip\",\"size\":12345,\"browser_download_url\":\"" + base + "-win64.zip\"}";
  if (withSetup)
    j += ",{\"name\":\"HotPursuit2PC-" + tag + "-setup.exe\",\"size\":999,\"digest\":\"" + digest + "\",\"browser_download_url\":\"" + base + "-setup.exe\"}";
  return j + "]}";
}
}  // namespace

TEST(version_parse_and_compare) {
  Version a, b;
  CHECK(ParseVersion("v0.5.1", a));
  CHECK_EQ(a.major, 0);
  CHECK_EQ(a.minor, 5);
  CHECK_EQ(a.patch, 1);
  CHECK(!a.pre);
  CHECK(ParseVersion("1.2", b));
  CHECK_EQ(b.patch, 0);
  CHECK(!ParseVersion("latest", b));
  CHECK(IsNewer("v0.5.1", "0.5.0"));
  CHECK(IsNewer("0.10.0", "0.9.9"));  // numeric, not text
  CHECK(IsNewer("v0.5.10", "0.5.9"));
  CHECK(!IsNewer("v0.5.9", "0.5.10"));
  CHECK(!IsNewer("v0.5.0", "0.5.0"));
  CHECK(!IsNewer("v0.4.9", "0.5.0"));
  CHECK(IsNewer("1.0.0", "1.0.0-rc1"));  // a release is newer than its candidate
  CHECK(!IsNewer("1.0.0-rc1", "1.0.0"));
  CHECK(!IsNewer("garbage", "0.5.0"));
}

TEST(release_parse_prefers_setup_and_reads_digest) {
  Release r;
  std::string err;
  CHECK(ParseRelease(Canned("v0.6.0", true, std::string("sha256:") + kHex, "notes"), r, err));
  CHECK_EQ(r.tag, std::string("v0.6.0"));
  CHECK_EQ(r.name, std::string("HotPursuit2PC-v0.6.0-setup.exe"));
  CHECK_EQ(r.sha256, std::string(kHex));
  CHECK_EQ(r.size, static_cast<std::uint64_t>(999));
  CHECK(r.url.rfind("https://", 0) == 0);
}

TEST(a_portable_copy_updates_with_the_zip) {
  Release r;
  std::string err;
  CHECK(ParseRelease(Canned("v0.6.0", true, "", ""), r, err, false));
  CHECK_EQ(r.name, std::string("HotPursuit2PC-v0.6.0-win64.zip"));
  CHECK(ParseRelease(Canned("v0.6.0", true, "", ""), r, err, true));
  CHECK_EQ(r.name, std::string("HotPursuit2PC-v0.6.0-setup.exe"));
}

TEST(release_parse_zip_with_notes_hash) {
  const std::string notes = "Changes\\n\\nSHA-256 (`HotPursuit2PC-v0.6.0-win64.zip`): `" + std::string(kHex) + "`";
  Release r;
  std::string err;
  CHECK(ParseRelease(Canned("v0.6.0", false, "", notes), r, err));
  CHECK_EQ(r.name, std::string("HotPursuit2PC-v0.6.0-win64.zip"));
  CHECK_EQ(r.sha256, std::string(kHex));
  CHECK(r.notes.find('\n') != std::string::npos);  // the \n escape is decoded
  // no stated hash: empty (the launcher then refuses to install)
  CHECK(ParseRelease(Canned("v0.6.0", false, "", "no hash here"), r, err));
  CHECK(r.sha256.empty());
}

TEST(release_parse_rejects_bad_answers) {
  Release r;
  std::string err;
  CHECK(!ParseRelease("not json", r, err));
  CHECK(!ParseRelease("{\"tag_name\":\"v1.0.0\",\"assets\":[]}", r, err));
  CHECK(!ParseRelease("{\"tag_name\":\"nightly\",\"assets\":[]}", r, err));
  CHECK(!ParseRelease("{\"tag_name\":\"v1.0.0\",\"draft\":true,\"assets\":[{\"name\":\"a-setup.exe\",\"browser_download_url\":\"https://x/a\"}]}", r, err));
  CHECK(!ParseRelease("{\"tag_name\":\"v1.0.0\",\"assets\":[{\"name\":\"a-setup.exe\",\"browser_download_url\":\"http://x/a\"}]}", r, err));
  CHECK(!ParseRelease("{\"tag_name\":\"v1.0.0\",\"assets\":[{\"name\":\"a-setup.exe\",\"browser_download_url\":\"https://x/a\"}", r, err));  // truncated
}

TEST(offer_rules) {
  Release r;
  std::string err;
  CHECK(ParseRelease(Canned("v0.6.0", true, "", ""), r, err));
  CHECK(ShouldOffer(r, "0.5.0", ""));
  CHECK(!ShouldOffer(r, "0.6.0", ""));
  CHECK(!ShouldOffer(r, "0.5.0", "v0.6.0"));  // skipped: not reminded again
  CHECK(ShouldOffer(r, "0.5.0", "v0.5.5"));   // an older skip does not hide a newer release
  r.prerelease = true;
  CHECK(!ShouldOffer(r, "0.5.0", ""));
}

// Nightly builds (tag v0.6.1-nightly.N, published as a GitHub pre-release): no release player is offered one, and a nightly is not
// offered the older release.
TEST(nightly_versions) {
  Release r;
  std::string err;
  CHECK(ParseRelease(Canned("v0.6.1-nightly.1", true, "", ""), r, err));
  r.prerelease = true;
  CHECK(!ShouldOffer(r, "0.6.0", ""));
  CHECK(!IsNewer("v0.6.0", "0.6.1-nightly.1"));
  CHECK(IsNewer("v0.6.1", "0.6.1-nightly.1"));
  CHECK(!IsNewer("v0.6.1-nightly.2", "0.6.1-nightly.1"));
}

TEST(sha256_file_check) {
  const std::filesystem::path f = std::filesystem::path(HP2_SOURCE_DIR) / ".cache" / "scratch" / "test-sha.bin";
  std::filesystem::create_directories(f.parent_path());
  { std::ofstream(f, std::ios::binary) << "abc"; }
  const std::string abc = "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad";
  std::string got;
  CHECK(Sha256File(f, got));
  CHECK_EQ(got, abc);
  CHECK(VerifySha256(f, abc));
  std::string upper = abc;
  for (char& c : upper) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
  CHECK(VerifySha256(f, upper));
  CHECK(!VerifySha256(f, kHex));
  CHECK(!VerifySha256(f, ""));
  CHECK(!VerifySha256(f, "ba78"));
  CHECK(!VerifySha256(f.string() + ".missing", abc));
  std::error_code ec;
  std::filesystem::remove(f, ec);
}

MINITEST_MAIN()
