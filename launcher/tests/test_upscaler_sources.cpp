// Where an upscaler comes from (upscaler_sources.h, upscaler_install.h MigrateLegacy): registry url sanity, the Downloads candidate matching with an
// injected listing, folder validation on synthetic trees, and the legacy -> tools\<id> migration (copy, original untouched). Synthetic files only.
#include <process.h>

#include <cstdint>
#include <fstream>
#include <map>
#include <string>
#include <vector>

#include "esrgan_import.h"
#include "minitest.h"
#include "upscaler_install.h"
#include "upscaler_sources.h"

using namespace hp2sources;

namespace {

fs::path Scratch(const char* tag) {
  fs::path p = fs::path(HP2_SOURCE_DIR) / ".cache" / "scratch" / std::to_string(_getpid()) / (std::string("sources-") + tag);
  std::error_code ec;
  fs::remove_all(p, ec);
  fs::create_directories(p);
  return p;
}
void Drop(const fs::path& p) {
  std::error_code ec;
  fs::remove_all(p, ec);
}
void Put(const fs::path& f, const std::string& content) {
  fs::create_directories(f.parent_path());
  std::ofstream o(f, std::ios::binary | std::ios::trunc);
  o.write(content.data(), static_cast<std::streamsize>(content.size()));
}
bool Exists(const fs::path& f) {
  std::error_code ec;
  return fs::exists(f, ec);
}
std::string Slurp(const fs::path& f) {
  std::ifstream i(f, std::ios::binary);
  return std::string((std::istreambuf_iterator<char>(i)), std::istreambuf_iterator<char>());
}
void PutTool(const fs::path& dir) {
  Put(dir / "realesrgan-ncnn-vulkan.exe", "MZ-fake-exe");
  Put(dir / "models" / "realesrgan-x4plus.param", "tool param");
  Put(dir / "models" / "realesrgan-x4plus.bin", "tool bin weights");
}
bool IsHex64(const std::string& s) {
  if (s.size() != 64) return false;
  for (const char c : s)
    if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
  return true;
}

// A fake directory listing: folder path -> its entries.
struct FakeFs {
  std::map<fs::path, std::vector<Entry>> dirs;
  ListFn Fn() const {
    return [this](const fs::path& d) {
      const auto it = dirs.find(d);
      return it == dirs.end() ? std::vector<Entry>() : it->second;
    };
  }
};

}  // namespace

TEST(registry_urls_are_https_github_and_pinned_hashes_are_64_hex) {
  for (const upscalers::Upscaler& u : upscalers::kRegistry) {
    const std::string url = u.url ? u.url : "", sha = u.zipSha256 ? u.zipSha256 : "", page = u.releasesUrl ? u.releasesUrl : "";
    if (!page.empty()) CHECK(IsGithubReleasesUrl(page));
    CHECK(url.empty() == sha.empty());  // a url never without its hash, a hash never without its url
    if (!url.empty()) {
      CHECK(url.rfind("https://github.com/", 0) == 0);
      CHECK(IsHex64(sha));
    }
    if (!sha.empty()) CHECK(IsHex64(sha));
    if (u.builtin) CHECK(page.empty() && url.empty());
  }
  // the Real-ESRGAN slot links to the official ncnn-vulkan releases page
  CHECK(std::string(upscalers::Find(upscalers::kX4plus)->releasesUrl) == "https://github.com/xinntao/Real-ESRGAN-ncnn-vulkan/releases");
  CHECK(HasReleasesPage(*upscalers::Find(upscalers::kX4plus)));
  CHECK(!HasReleasesPage(*upscalers::Find(upscalers::kBuiltin)));
}

TEST(only_github_releases_pages_may_be_opened) {
  CHECK(IsGithubReleasesUrl("https://github.com/xinntao/Real-ESRGAN-ncnn-vulkan/releases"));
  CHECK(IsGithubReleasesUrl("https://github.com/a/b/releases/latest"));
  CHECK(!IsGithubReleasesUrl("http://github.com/a/b/releases"));
  CHECK(!IsGithubReleasesUrl("https://evil.example/a/b/releases"));
  CHECK(!IsGithubReleasesUrl("https://github.com.evil.example/a/b/releases"));
  CHECK(!IsGithubReleasesUrl("https://github.com/a/b/releases?x=1"));
  CHECK(!IsGithubReleasesUrl("https://user@github.com/a/b/releases"));
  CHECK(!IsGithubReleasesUrl("https://github.com/a/releases"));
  CHECK(!IsGithubReleasesUrl("https://github.com/a/b/issues"));
  CHECK(!IsGithubReleasesUrl("file:///c:/x"));
  CHECK(!IsGithubReleasesUrl(""));
}

TEST(downloads_names_match_per_slot) {
  CHECK(NameMatches(upscalers::kX4plus, "realesrgan-ncnn-vulkan-v0.2.0-windows.zip", false));
  CHECK(NameMatches(upscalers::kX4plus, "Real-ESRGAN_x4plus.ZIP", false));
  CHECK(NameMatches(upscalers::kX4plus, "realesrgan-ncnn-vulkan-20220424-windows", true));
  CHECK(!NameMatches(upscalers::kX4plus, "realesrgan-ncnn-vulkan-v0.2.0-ubuntu.zip", false));
  CHECK(!NameMatches(upscalers::kX4plus, "realesrgan-ncnn-vulkan-v0.2.0-macos.zip", false));
  CHECK(!NameMatches(upscalers::kX4plus, "realesrgan-notes.txt", false));  // not a zip
  CHECK(!NameMatches(upscalers::kX4plus, "4xNomos8kSC_esrgan.zip", false));  // a Nomos package is not the tool
  CHECK(NameMatches(upscalers::kNomos, "4xNomos8kSC-x4-ncnn.zip", false));
  CHECK(NameMatches(upscalers::kNomos, "nomos8ksc", true));
  CHECK(!NameMatches(upscalers::kNomos, "realesrgan.zip", false));
  CHECK(!NameMatches(upscalers::kBuiltin, "nomos.zip", false));
  CHECK(!NameMatches(upscalers::kAuto, "esrgan.zip", false));
}

TEST(candidates_are_found_top_level_and_one_folder_in_with_an_injected_listing) {
  const fs::path dl = "C:/fake/Downloads";
  FakeFs fake;
  fake.dirs[dl] = {{dl / "realesrgan-ncnn-vulkan-v0.2.0-windows.zip", false}, {dl / "holiday.zip", false}, {dl / "nomos8ksc.zip", false}, {dl / "stuff", true},
                   {dl / "esrgan-extracted", true}, {dl / "ubuntu-esrgan.zip", false}};
  fake.dirs[dl / "stuff"] = {{dl / "stuff" / "realesrgan-old.zip", false}, {dl / "stuff" / "nomos-pack.zip", false}, {dl / "stuff" / "deeper", true}};
  fake.dirs[dl / "stuff" / "deeper"] = {{dl / "stuff" / "deeper" / "realesrgan-deep.zip", false}};  // two levels in: not looked at
  const auto yes = [](const std::string&, const fs::path&) { return true; };
  const auto no = [](const std::string&, const fs::path&) { return false; };

  std::vector<fs::path> x = FindCandidates(upscalers::kX4plus, dl, fake.Fn(), yes);
  CHECK(x.size() == 3);  // the windows zip, the extracted folder, the zip one folder in
  CHECK(x.size() == 3 && x[0] == dl / "realesrgan-ncnn-vulkan-v0.2.0-windows.zip");
  CHECK(x.size() == 3 && x[1] == dl / "esrgan-extracted");
  CHECK(x.size() == 3 && x[2] == dl / "stuff" / "realesrgan-old.zip");

  x = FindCandidates(upscalers::kX4plus, dl, fake.Fn(), no);  // folders must pass the check, zips are judged by name
  CHECK(x.size() == 2);

  const std::vector<fs::path> n = FindCandidates(upscalers::kNomos, dl, fake.Fn(), yes);
  CHECK(n.size() == 2 && n[0] == dl / "nomos8ksc.zip" && n[1] == dl / "stuff" / "nomos-pack.zip");

  FakeFs one;
  one.dirs[dl] = {{dl / "realesrgan.zip", false}};
  CHECK(FindCandidates(upscalers::kX4plus, dl, one.Fn(), yes).size() == 1);  // exactly one: installed at once
  CHECK(FindCandidates(upscalers::kNomos, dl, one.Fn(), yes).empty());       // none: the dialog opens
  CHECK(FindCandidates(upscalers::kX4plus, fs::path(), one.Fn(), yes).empty());
  CHECK(FindCandidates(upscalers::kX4plus, dl, FakeFs().Fn(), yes).empty());  // an unreadable / empty folder
}

TEST(folder_validation_needs_the_exe_and_the_model_files) {
  const fs::path root = Scratch("validate");
  PutTool(root / "good-tool");
  PutTool(root / "wrapped" / "realesrgan-ncnn-vulkan-20220424-windows");
  Put(root / "no-exe" / "models" / "realesrgan-x4plus.param", "p");
  Put(root / "no-exe" / "models" / "realesrgan-x4plus.bin", "b");
  Put(root / "empty-exe" / "realesrgan-ncnn-vulkan.exe", "");
  Put(root / "model" / "pkg" / "4xNomos8kSC-x4.param", "p");
  Put(root / "model" / "pkg" / "4xNomos8kSC-x4.bin", "b");
  Put(root / "half-model" / "4xNomos8kSC-x4.param", "p");

  CHECK(FolderLooksComplete(upscalers::kX4plus, root / "good-tool"));
  CHECK(FolderLooksComplete(upscalers::kX4plus, root / "wrapped"));  // the build sits inside one folder
  CHECK(!FolderLooksComplete(upscalers::kX4plus, root / "no-exe"));
  CHECK(!FolderLooksComplete(upscalers::kX4plus, root / "empty-exe"));
  CHECK(!FolderLooksComplete(upscalers::kX4plus, root / "missing"));
  CHECK(FolderLooksComplete(upscalers::kNomos, root / "model"));
  CHECK(!FolderLooksComplete(upscalers::kNomos, root / "half-model"));
  CHECK(!FolderLooksComplete(upscalers::kNomos, root / "good-tool"));
  CHECK(!FolderLooksComplete(upscalers::kBuiltin, root / "good-tool"));

  // The real lister on a Downloads-like folder: a complete folder counts, an incomplete one does not, a zip is judged by name.
  const fs::path dl = root / "Downloads";
  PutTool(dl / "realesrgan-ncnn-vulkan-20220424-windows");
  Put(dl / "realesrgan-broken" / "readme.txt", "x");
  Put(dl / "realesrgan-ncnn-vulkan-v0.2.0-windows.zip", "zip bytes");
  Put(dl / "unrelated.zip", "zip bytes");
  const std::vector<fs::path> c = FindCandidates(upscalers::kX4plus, dl, DiskLister());
  CHECK(c.size() == 2);
  for (const fs::path& p : c) CHECK(p.filename() != "realesrgan-broken");
  Drop(root);
}

namespace {
// The injected registry for the migration: the real ids, a pinned model pair whose hashes are those of the fixture bytes.
const std::string kParam = "fake nomos param\n7767517\n", kBin(4000, 'N');
struct Mig {
  std::string paramHash, binHash;
  hp2models::FileSpec files[2];
  std::vector<upscalers::Upscaler> table;
  Mig(const fs::path& scratch) {
    Put(scratch / "p", kParam);
    Put(scratch / "b", kBin);
    hp2esrgan::Sha256Hex(scratch / "p", paramHash);
    hp2esrgan::Sha256Hex(scratch / "b", binHash);
    files[0] = {"4xNomos8kSC-x4.param", kParam.size(), paramHash.c_str()};
    files[1] = {"4xNomos8kSC-x4.bin", kBin.size(), binHash.c_str()};
    table = {
        {upscalers::kBuiltin, "Built-in", "1", "soft", "", "", "", "", {}, true},
        {upscalers::kX4plus, "Tool", "2", "general", "", "", "", "", {}, false},
        {upscalers::kNomos, "Model", "3", "world", "", upscalers::kX4plus, "", "", files, false},
    };
  }
};
}  // namespace

TEST(legacy_tool_is_copied_into_tools_id_and_the_original_is_left_alone) {
  const fs::path root = Scratch("migrate-tool");
  const fs::path data = root / "data";
  fs::create_directories(data);
  Mig m(root);
  hp2upscalers::Places pl{data, root / "launcher", {}};
  PutTool(pl.launcherDir / "tools" / "realesrgan");
  const upscalers::Upscaler& x = *upscalers::Find(upscalers::kX4plus, m.table);

  CHECK(hp2upscalers::Probe(pl, x, m.table) == upscalers::InstallState::Legacy);
  CHECK(hp2upscalers::LegacySource(pl, x) == pl.launcherDir / "tools" / "realesrgan");

  hp2upscalers::Options o;
  o.dataRoot = data;
  o.id = upscalers::kX4plus;
  o.table = m.table;
  const hp2upscalers::Result r = hp2upscalers::MigrateLegacy(pl, o);
  CHECK(r.status == hp2upscalers::Status::Ok);
  CHECK(Exists(data / "tools" / "realesrgan-x4plus" / "realesrgan-ncnn-vulkan.exe"));
  CHECK(Exists(data / "tools" / "realesrgan-x4plus" / "models" / "realesrgan-x4plus.bin"));
  CHECK(hp2upscalers::Probe(pl, x, m.table) == upscalers::InstallState::Installed);
  const std::string ini = Slurp(data / "tools" / "realesrgan-x4plus" / "install.ini");
  CHECK(ini.find("version=2") != std::string::npos);
  CHECK(ini.find("migrated_from=") != std::string::npos);
  // the original is untouched
  CHECK(Slurp(pl.launcherDir / "tools" / "realesrgan" / "realesrgan-ncnn-vulkan.exe") == "MZ-fake-exe");
  CHECK(Exists(pl.launcherDir / "tools" / "realesrgan" / "models" / "realesrgan-x4plus.param"));
  CHECK(hp2upscalers::FindToolExe(pl).parent_path() == hp2upscalers::InstallDir(data, upscalers::kX4plus));  // the new copy wins
  Drop(root);
}

TEST(legacy_model_pair_is_copied_alone_and_missing_legacy_is_reported) {
  const fs::path root = Scratch("migrate-model");
  const fs::path data = root / "data";
  fs::create_directories(data);
  Mig m(root);
  hp2upscalers::Places pl{data, root / "launcher", {}};
  PutTool(data / "tools" / "realesrgan-x4plus");  // the runtime (not legacy)
  Put(data / "tools" / "realesrgan-x4plus" / "install.ini", "[install]\nid=realesrgan-x4plus\nversion=2\n");
  hp2upscalers::Options o;
  o.dataRoot = data;
  o.id = upscalers::kNomos;
  o.table = m.table;
  const upscalers::Upscaler& n = *upscalers::Find(upscalers::kNomos, m.table);

  // nothing in a legacy place
  hp2upscalers::Result none = hp2upscalers::MigrateLegacy(pl, o);
  CHECK(none.status == hp2upscalers::Status::Incomplete);
  CHECK(none.detail == L"legacy");
  CHECK(!Exists(data / "tools" / "nomos8ksc"));

  Put(data / "upscale-models" / "4xNomos8kSC-x4.param", kParam);
  Put(data / "upscale-models" / "4xNomos8kSC-x4.bin", kBin);
  Put(data / "upscale-models" / "other-model.bin", "not copied");
  CHECK(hp2upscalers::LegacySource(pl, n) == hp2models::ModelsDir(data));
  const hp2upscalers::Result r = hp2upscalers::MigrateLegacy(pl, o);
  CHECK(r.status == hp2upscalers::Status::Ok);
  CHECK(Slurp(data / "tools" / "nomos8ksc" / "4xNomos8kSC-x4.bin") == kBin);
  CHECK(!Exists(data / "tools" / "nomos8ksc" / "other-model.bin"));
  CHECK(Exists(data / "tools" / "nomos8ksc" / "install.ini"));
  CHECK(Slurp(data / "upscale-models" / "4xNomos8kSC-x4.param") == kParam);  // the original stays
  CHECK(!Exists(data / "tools" / ".staging" / "nomos8ksc-legacy"));
  CHECK(hp2upscalers::Probe(pl, n, m.table) == upscalers::InstallState::Installed);

  // the built-in entry and unknown ids cannot be migrated
  o.id = upscalers::kBuiltin;
  CHECK(hp2upscalers::MigrateLegacy(pl, o).status == hp2upscalers::Status::UnknownId);
  o.id = "nope";
  CHECK(hp2upscalers::MigrateLegacy(pl, o).status == hp2upscalers::Status::UnknownId);
  Drop(root);
}

TEST(migration_of_a_damaged_legacy_tool_is_refused_and_changes_nothing) {
  const fs::path root = Scratch("migrate-bad");
  const fs::path data = root / "data";
  fs::create_directories(data);
  Mig m(root);
  hp2upscalers::Places pl{data, root / "launcher", {}};
  Put(pl.launcherDir / "tools" / "realesrgan" / "realesrgan-ncnn-vulkan.exe", "MZ");  // no models
  hp2upscalers::Options o;
  o.dataRoot = data;
  o.id = upscalers::kX4plus;
  o.table = m.table;
  CHECK(hp2upscalers::MigrateLegacy(pl, o).status == hp2upscalers::Status::Incomplete);
  CHECK(!Exists(data / "tools" / "realesrgan-x4plus"));
  Drop(root);
}

MINITEST_MAIN()
