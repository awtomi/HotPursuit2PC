// The updater's pure parts (updater.h): version compare, the release JSON (canned answers), the SHA-256 check. No network.
#include <process.h>

#include <cctype>
#include <filesystem>
#include <fstream>
#include <iterator>

#include "minitest.h"
#include "update_handoff.h"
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

namespace {
// A releases answer as GitHub gives it: tags with their pre-release / draft marks.
struct Fake {
  const char* tag;
  bool pre = false, draft = false;
};
std::vector<Release> Fakes(std::initializer_list<Fake> list) {
  std::string j = "[";
  for (const Fake& f : list) {
    std::string one = Canned(f.tag, true, "", "");
    const std::string marks = std::string("\"draft\":") + (f.draft ? "true" : "false") + ",\"prerelease\":" + (f.pre ? "true" : "false");
    const std::string plain = "\"draft\":false,\"prerelease\":false";
    one.replace(one.find(plain), plain.size(), marks);
    j += (j.size() > 1 ? "," : "") + one;
  }
  std::vector<Release> out;
  std::string err;
  CHECK(ParseReleaseList(j + "]", out, err));
  return out;
}
// The tag offered ("" none); a way back to stable is marked "<tag>".
std::string Offered(const std::vector<Release>& list, const char* current, Channel channel, const char* skipped = "") {
  Offer o;
  if (!ChooseOffer(list, current, channel, skipped, o)) return {};
  return o.downgrade ? "<" + o.release.tag : o.release.tag;
}
}  // namespace

TEST(nightly_ordering) {
  const char* rising[] = {"0.6.1", "v0.6.2-nightly.1", "v0.6.2-nightly.2", "v0.6.2-nightly.10", "v0.6.2", "v0.6.3-nightly.1"};
  for (std::size_t i = 0; i + 1 < std::size(rising); ++i) {
    CHECK(IsNewer(rising[i + 1], rising[i]));
    CHECK(!IsNewer(rising[i], rising[i + 1]));
  }
  CHECK(!IsNewer("v0.6.2-nightly.2", "0.6.2-nightly.2"));
}

TEST(release_list_leaves_out_the_unusable) {
  std::vector<Release> out;
  std::string err;
  CHECK(ParseReleaseList("[]", out, err));
  CHECK(out.empty());
  CHECK(ParseReleaseList("[{\"tag_name\":\"v9.0.0\",\"assets\":[]}," + Canned("v0.6.1", true, "", "") + "]", out, err));
  CHECK_EQ(out.size(), static_cast<std::size_t>(1));
  CHECK(ParseReleaseList(Canned("v0.6.1", true, "", ""), out, err));  // releases/latest: one object
  CHECK_EQ(out.size(), static_cast<std::size_t>(1));
  CHECK(!ParseReleaseList("not json", out, err));
  CHECK(!ParseReleaseList("\"text\"", out, err));
}

TEST(stable_channel_never_offers_a_pre_release) {
  const auto list = Fakes({{"v0.7.0-nightly.1", true}, {"v0.7.0", true}, {"v0.6.5-nightly.1", false}, {"v0.6.4", false, true}, {"v0.6.2"}, {"v0.6.1"}});
  CHECK_EQ(Offered(list, "0.6.1", Channel::Stable), std::string("v0.6.2"));
  CHECK_EQ(Offered(list, "0.6.2", Channel::Stable), std::string());
  CHECK_EQ(Offered(list, "0.6.3", Channel::Stable), std::string());  // a newer build than the last release: no way back
}

TEST(nightly_channel_offers_the_newest_of_both) {
  auto list = Fakes({{"v0.6.1"}, {"v0.6.2-nightly.2", true}, {"v0.6.2-nightly.1", true}, {"v0.9.0-rc1", true}, {"v0.8.0-nightly.1", true, true}});
  CHECK_EQ(Offered(list, "0.6.1", Channel::Nightly), std::string("v0.6.2-nightly.2"));
  CHECK_EQ(Offered(list, "0.6.2-nightly.1", Channel::Nightly), std::string("v0.6.2-nightly.2"));
  CHECK_EQ(Offered(list, "0.6.2-nightly.2", Channel::Nightly), std::string());
  CHECK_EQ(Offered(list, "0.6.2-nightly.3", Channel::Nightly), std::string());  // never a downgrade on Nightly
  list = Fakes({{"v0.6.2"}, {"v0.6.2-nightly.2", true}});
  CHECK_EQ(Offered(list, "0.6.2-nightly.2", Channel::Nightly), std::string("v0.6.2"));
}

TEST(stable_channel_takes_a_nightly_back) {
  const auto list = Fakes({{"v0.6.1"}});
  CHECK_EQ(Offered(list, "0.6.2-nightly.2", Channel::Stable), std::string("<v0.6.1"));
  CHECK_EQ(Offered(list, "0.6.1-nightly.1", Channel::Stable), std::string("v0.6.1"));  // newer: a plain update
  CHECK_EQ(Offered(list, "0.6.2-nightly.2", Channel::Stable, "v0.6.1"), std::string());
  Offer o;
  CHECK(ChooseOffer(list, "0.6.2-nightly.2", Channel::Stable, "", o));
  CHECK_EQ(o.release.name, std::string("HotPursuit2PC-v0.6.1-setup.exe"));
  CHECK(!ChooseOffer(Fakes({{"v0.7.0-nightly.1", true}}), "0.6.2-nightly.2", Channel::Stable, "", o));
}

TEST(offer_rules) {
  const auto list = Fakes({{"v0.6.0"}});
  CHECK_EQ(Offered(list, "0.5.0", Channel::Stable), std::string("v0.6.0"));
  CHECK_EQ(Offered(list, "0.6.0", Channel::Stable), std::string());
  CHECK_EQ(Offered(list, "0.5.0", Channel::Stable, "v0.6.0"), std::string());  // skipped: not reminded again
  CHECK_EQ(Offered(list, "0.5.0", Channel::Stable, "v0.5.5"), std::string("v0.6.0"));
  CHECK_EQ(Offered({}, "0.5.0", Channel::Nightly), std::string());
}

// The check at start must not push a nightly back to the older release: that is shown only when the player asks.
TEST(a_way_back_is_never_announced_by_itself) {
  Offer o;
  CHECK(ChooseOffer(Fakes({{"v0.6.1"}}), "0.6.2-nightly.1", Channel::Stable, "", o));
  CHECK(!Announce(o, false));
  CHECK(Announce(o, true));
  CHECK(ChooseOffer(Fakes({{"v0.6.2"}}), "0.6.2-nightly.1", Channel::Stable, "", o));  // the final release: a plain update
  CHECK(Announce(o, false));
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

// A portable copy's zip goes next to the program, not left where Clean Caches empties.
TEST(the_portable_zip_is_placed_next_to_the_program) {
  namespace fs = std::filesystem;
  const fs::path base = fs::path(HP2_SOURCE_DIR) / ".cache" / "scratch" / ("handoff-" + std::to_string(_getpid()));
  const fs::path downloads = base / "updates" / "downloads", program = base / "program", zip = downloads / "HotPursuit2PC-v0.6.2-win64.zip";
  const auto put = [](const fs::path& f, const char* text) { std::ofstream(f, std::ios::binary) << text; };
  const auto read = [](const fs::path& f) {
    std::ifstream in(f, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
  };
  fs::create_directories(downloads);
  fs::create_directories(program);
  put(zip, "new");
  put(program / zip.filename(), "old");  // left from an earlier try
  const fs::path placed = update::PlaceNextToProgram(zip, program);
  CHECK(placed == program / zip.filename());
  CHECK_EQ(read(placed), std::string("new"));
  CHECK(!fs::exists(zip));
  CHECK(update::PlaceNextToProgram(placed, program) == placed);  // already there
  CHECK_EQ(read(placed), std::string("new"));
  put(zip, "again");  // a folder that cannot be written (here: missing) leaves the zip where it is
  CHECK(update::PlaceNextToProgram(zip, base / "missing") == zip);
  CHECK_EQ(read(zip), std::string("again"));
  std::error_code ec;
  fs::remove_all(base, ec);  // (the test's own folder)
}

MINITEST_MAIN()
