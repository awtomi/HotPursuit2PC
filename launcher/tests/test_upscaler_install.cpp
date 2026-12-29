// Upscaler install flow (upscaler_install.h): download behind an injected fake file source (no network), SHA-256 verification, staging, the
// swap that keeps the previous install, install.ini written last, import of a local zip / folder, cancel, unsafe names, state probing.
// Synthetic files; the registry entries are injected, except where the real pinned Real-ESRGAN entry is checked (with a fake source).
#include <windows.h>
#include <process.h>

#include <atomic>
#include <cstdint>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

#include "esrgan_import.h"
#include "minitest.h"
#include "upscale_models.h"
#include "upscaler_install.h"

using namespace hp2upscalers;
using Bytes = std::vector<std::uint8_t>;

namespace {

fs::path Scratch(const char* tag) {
  fs::path p = fs::path(HP2_SOURCE_DIR) / ".cache" / "scratch" / (std::string("test-upinstall-") + tag + "-" + std::to_string(_getpid()));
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

std::uint32_t Crc(const std::string& d) {
  std::uint32_t c = ~0u;
  for (unsigned char b : d) {
    c ^= b;
    for (int k = 0; k < 8; ++k) c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
  }
  return ~c;
}
void P16(Bytes& b, unsigned v) { b.push_back(v & 255), b.push_back((v >> 8) & 255); }
void P32(Bytes& b, std::uint32_t v) { P16(b, v & 0xFFFF), P16(b, v >> 16); }
void PS(Bytes& b, const std::string& s) { b.insert(b.end(), s.begin(), s.end()); }
void WriteZip(const fs::path& zip, const std::vector<std::pair<std::string, std::string>>& items) {
  Bytes z, cd;
  for (const auto& [name, data] : items) {
    const std::uint32_t off = static_cast<std::uint32_t>(z.size()), crc = Crc(data);
    P32(z, 0x04034b50), P16(z, 20), P16(z, 0), P16(z, 0), P16(z, 0), P16(z, 0x21), P32(z, crc), P32(z, static_cast<std::uint32_t>(data.size())),
        P32(z, static_cast<std::uint32_t>(data.size())), P16(z, static_cast<unsigned>(name.size())), P16(z, 0);
    PS(z, name), PS(z, data);
    P32(cd, 0x02014b50), P16(cd, 20), P16(cd, 20), P16(cd, 0), P16(cd, 0), P16(cd, 0), P16(cd, 0x21), P32(cd, crc), P32(cd, static_cast<std::uint32_t>(data.size())),
        P32(cd, static_cast<std::uint32_t>(data.size())), P16(cd, static_cast<unsigned>(name.size())), P16(cd, 0), P16(cd, 0), P16(cd, 0), P16(cd, 0), P32(cd, 0), P32(cd, off);
    PS(cd, name);
  }
  const std::uint32_t cdOff = static_cast<std::uint32_t>(z.size());
  z.insert(z.end(), cd.begin(), cd.end());
  P32(z, 0x06054b50), P16(z, 0), P16(z, 0), P16(z, static_cast<unsigned>(items.size())), P16(z, static_cast<unsigned>(items.size())),
      P32(z, static_cast<std::uint32_t>(cd.size())), P32(z, cdOff), P16(z, 0);
  fs::create_directories(zip.parent_path());
  std::ofstream o(zip, std::ios::binary | std::ios::trunc);
  o.write(reinterpret_cast<const char*>(z.data()), static_cast<std::streamsize>(z.size()));
}

const std::string kExe = "MZ-fake-exe", kToolParam = "tool param", kToolBin = "tool bin weights";
const std::string kParam = "fake nomos param\n7767517\n", kBin(4000, 'N');

// The injected registry: the real ids (the folders and runtimes are looked up by id) with fixture hashes and pinned urls.
struct Fix {
  fs::path dir;
  fs::path toolZip, modelZip, wrongZip, evilZip;
  std::string toolZipHash, modelZipHash, paramHash, binHash;
  hp2models::FileSpec files[2];
  std::vector<upscalers::Upscaler> table;
  Fix() {
    dir = Scratch("fixture");
    toolZip = dir / "tool.zip";
    modelZip = dir / "model.zip";
    wrongZip = dir / "wrong.zip";
    evilZip = dir / "evil.zip";
    WriteZip(toolZip, {{"realesrgan-ncnn-vulkan.exe", kExe}, {"models/realesrgan-x4plus.param", kToolParam}, {"models/realesrgan-x4plus.bin", kToolBin}});
    WriteZip(modelZip, {{"pkg/4xNomos8kSC-x4.param", kParam}, {"pkg/4xNomos8kSC-x4.bin", kBin}});
    WriteZip(wrongZip, {{"pkg/4xNomos8kSC-x4.param", kParam}, {"pkg/4xNomos8kSC-x4.bin", std::string(4000, 'X')}});  // right size, other bytes
    WriteZip(evilZip, {{"../escape.txt", "no"}, {"pkg/4xNomos8kSC-x4.param", kParam}});
    Put(dir / "p", kParam);
    Put(dir / "b", kBin);
    hp2esrgan::Sha256Hex(dir / "p", paramHash);
    hp2esrgan::Sha256Hex(dir / "b", binHash);
    hp2esrgan::Sha256Hex(toolZip, toolZipHash);
    hp2esrgan::Sha256Hex(modelZip, modelZipHash);
    files[0] = {"4xNomos8kSC-x4.param", kParam.size(), paramHash.c_str()};
    files[1] = {"4xNomos8kSC-x4.bin", kBin.size(), binHash.c_str()};
    table = {
        {upscalers::kBuiltin, "Built-in", "1", "soft", "", "", "", "", {}, true},
        {upscalers::kX4plus, "Tool", "2", "general", "", "", "https://example.invalid/tool.zip", toolZipHash.c_str(), {}, false},
        {upscalers::kNomos, "Model", "3", "world", "", upscalers::kX4plus, "https://example.invalid/model.zip", modelZipHash.c_str(), files, false},
    };
  }
};
const Fix& F() {
  static const Fix f;
  return f;
}

// A fake file source: copies `zip` to the destination; the first `failures` calls report a network error.
struct FakeSource {
  fs::path zip;
  int failures = 0;
  int calls = 0;
  bool cancelOnCall = false;
  std::atomic<bool>* cancel = nullptr;
  DownloadFn Fn() {
    return [this](const std::string& url, const fs::path& dest, const std::atomic<bool>&, const std::function<void(std::uint64_t, std::uint64_t)>& progress, std::string& err) {
      ++calls;
      if (url.rfind("https://", 0) != 0) {
        err = "not https";
        return false;
      }
      if (cancelOnCall && cancel) {
        cancel->store(true);
        err = "cancelled";
        return false;
      }
      if (calls <= failures) {
        err = "connection reset";
        return false;
      }
      std::error_code ec;
      fs::create_directories(dest.parent_path(), ec);
      fs::copy_file(zip, dest, fs::copy_options::overwrite_existing, ec);
      if (progress) progress(10, 20), progress(20, 20);
      return !ec;
    };
  }
};

Options Opts(const fs::path& data, const char* id, FakeSource* src) {
  fs::create_directories(data);
  Options o;
  o.dataRoot = data;
  o.id = id;
  o.table = F().table;
  if (src) o.download = src->Fn();
  return o;
}
Places PlacesOf(const fs::path& data) { return {data, data / "launcher", {}}; }
const upscalers::Upscaler& Entry(const char* id) { return *upscalers::Find(id, F().table); }

bool NoStagingLeft(const fs::path& data) { return !Exists(data / "tools" / ".staging" / "nomos8ksc") && !Exists(data / "tools" / ".staging" / "realesrgan-x4plus"); }
}  // namespace

TEST(download_installs_a_pinned_tool_into_tools_id_with_install_ini_last) {
  const fs::path data = Scratch("tool") / "data";
  FakeSource src{F().toolZip};
  Options o = Opts(data, "realesrgan-x4plus", &src);
  std::vector<double> fractions;
  o.progress = [&](double f, const std::wstring&) { fractions.push_back(f); };
  const Result r = Install(o);
  CHECK(r.status == Status::Ok);
  CHECK_EQ(src.calls, 1);
  CHECK(!r.retried);
  CHECK(Exists(data / "tools" / "realesrgan-x4plus" / "realesrgan-ncnn-vulkan.exe"));
  CHECK(Exists(data / "tools" / "realesrgan-x4plus" / "models" / "realesrgan-x4plus.bin"));
  std::string version;
  CHECK(ReadInstallVersion(data / "tools" / "realesrgan-x4plus", version) && version == "2");
  CHECK(Slurp(data / "tools" / "realesrgan-x4plus" / "install.ini").find("zip_sha256=" + F().toolZipHash) != std::string::npos);
  CHECK(NoStagingLeft(data));
  CHECK(upscalers::Usable(Probe(PlacesOf(data), Entry("realesrgan-x4plus"), F().table)));
  CHECK(Probe(PlacesOf(data), Entry("realesrgan-x4plus"), F().table) == upscalers::InstallState::Installed);
  CHECK(!FindToolExe(PlacesOf(data)).empty());
  // progress only goes forward and ends at 1
  for (std::size_t i = 1; i < fractions.size(); ++i) CHECK(fractions[i] >= fractions[i - 1]);
  CHECK(!fractions.empty() && fractions.back() == 1.0);
  Drop(data.parent_path());
}

TEST(model_entry_is_verified_file_by_file_and_probes_as_installed_then_damaged) {
  const fs::path data = Scratch("model") / "data";
  FakeSource src{F().modelZip};
  const Result r = Install(Opts(data, "nomos8ksc", &src));
  CHECK(r.status == Status::Ok);
  CHECK(Exists(data / "tools" / "nomos8ksc" / "4xNomos8kSC-x4.param"));
  CHECK(Exists(data / "tools" / "nomos8ksc" / "4xNomos8kSC-x4.bin"));
  CHECK(!Exists(data / "tools" / "nomos8ksc" / "pkg"));  // laid out flat
  // the model needs the tool: without it MissingRuntime, with it Installed
  CHECK(Probe(PlacesOf(data), Entry("nomos8ksc"), F().table) == upscalers::InstallState::MissingRuntime);
  FakeSource tool{F().toolZip};
  CHECK(Install(Opts(data, "realesrgan-x4plus", &tool)).status == Status::Ok);
  CHECK(Probe(PlacesOf(data), Entry("nomos8ksc"), F().table) == upscalers::InstallState::Installed);
  // a pinned file with the wrong size = Damaged; an older install.ini version = Outdated
  const fs::path bin = data / "tools" / "nomos8ksc" / "4xNomos8kSC-x4.bin";
  Put(bin, "short");
  CHECK(Probe(PlacesOf(data), Entry("nomos8ksc"), F().table) == upscalers::InstallState::Damaged);
  Put(bin, kBin);
  CHECK(Probe(PlacesOf(data), Entry("nomos8ksc"), F().table) == upscalers::InstallState::Installed);
  Put(data / "tools" / "nomos8ksc" / "install.ini", "[install]\nid=nomos8ksc\nversion=1\n");
  CHECK(Probe(PlacesOf(data), Entry("nomos8ksc"), F().table) == upscalers::InstallState::Outdated);
  std::error_code ec;
  fs::remove(data / "tools" / "nomos8ksc" / "install.ini", ec);  // (the install.ini is the "installed" marker)
  CHECK(Probe(PlacesOf(data), Entry("nomos8ksc"), F().table) == upscalers::InstallState::NotInstalled);
  Drop(data.parent_path());
}

TEST(legacy_locations_are_still_found_and_reported_as_legacy) {
  const fs::path data = Scratch("legacy") / "data";
  fs::create_directories(data);
  Put(data / "upscale-models" / "4xNomos8kSC-x4.param", kParam);
  Put(data / "upscale-models" / "4xNomos8kSC-x4.bin", kBin);
  const Places pl = PlacesOf(data);
  CHECK(Probe(pl, Entry("nomos8ksc"), F().table) == upscalers::InstallState::MissingRuntime);  // legacy model, no tool yet
  // the legacy Real-ESRGAN folder next to the launcher
  Put(pl.launcherDir / "tools" / "realesrgan" / "realesrgan-ncnn-vulkan.exe", kExe);
  Put(pl.launcherDir / "tools" / "realesrgan" / "models" / "realesrgan-x4plus.param", kToolParam);
  Put(pl.launcherDir / "tools" / "realesrgan" / "models" / "realesrgan-x4plus.bin", kToolBin);
  CHECK(Probe(pl, Entry("realesrgan-x4plus"), F().table) == upscalers::InstallState::Legacy);
  CHECK(Probe(pl, Entry("nomos8ksc"), F().table) == upscalers::InstallState::Legacy);
  CHECK(!FindToolExe(pl).empty());
  // precedence: a new install wins over the legacy one
  FakeSource tool{F().toolZip};
  CHECK(Install(Opts(data, "realesrgan-x4plus", &tool)).status == Status::Ok);
  CHECK(Probe(pl, Entry("realesrgan-x4plus"), F().table) == upscalers::InstallState::Installed);
  CHECK(FindToolExe(pl).parent_path() == InstallDir(data, "realesrgan-x4plus"));
  Drop(data.parent_path());
}

TEST(locally_converted_pair_of_other_size_is_found_through_the_model_id_note) {
  const fs::path data = Scratch("converted") / "data";
  const std::string param = "7767517\nnot-the-pinned-size\n", bin(4096, 'c');
  const std::string sha = hp2models::kKnownPth[0].sha256;
  const std::string note = std::string("[converted]\nconverted=1\nsource_pth_sha256=") + sha + "\n";
  const Places pl = PlacesOf(data);
  for (const fs::path& dir : {InstallDir(data, "nomos8ksc"), data / "upscale-models"}) {
    Put(dir / "4xNomos8kSC-x4.param", param);
    Put(dir / "4xNomos8kSC-x4.bin", bin);
    CHECK(FindModelsDir(pl).empty());  // no note: the size mismatch is refused
    const fs::path np = dir / "4xNomos8kSC-x4.converted.ini";
    Put(np, "[converted]\nconverted=1\nsource_pth_sha256=" + std::string(64, '0') + "\n");
    CHECK(FindModelsDir(pl).empty());  // wrong .pth hash
    Put(np, "[converted]\nconverted=0\nsource_pth_sha256=" + sha + "\n");
    CHECK(FindModelsDir(pl).empty());  // not marked converted
    Put(np, note);
    CHECK(FindModelsDir(pl) == dir);
    Drop(dir);
  }
  Drop(data.parent_path());
}

TEST(zip_hash_mismatch_keeps_the_old_install_and_moves_the_download_to_to_delete) {
  const fs::path data = Scratch("mismatch") / "data";
  FakeSource good{F().modelZip};
  CHECK(Install(Opts(data, "nomos8ksc", &good)).status == Status::Ok);
  const std::string before = Slurp(data / "tools" / "nomos8ksc" / "4xNomos8kSC-x4.bin");
  FakeSource bad{F().wrongZip};  // not the pinned zip
  const Result r = Install(Opts(data, "nomos8ksc", &bad));
  CHECK(r.status == Status::Mismatch);
  CHECK(!r.rejected.empty() && Exists(r.rejected));  // never kept as a cache: moved aside, not left in the staging folder
  CHECK(r.rejected.string().find("_to_delete") != std::string::npos);
  CHECK(Slurp(data / "tools" / "nomos8ksc" / "4xNomos8kSC-x4.bin") == before);
  CHECK(Probe(PlacesOf(data), Entry("nomos8ksc"), F().table) != upscalers::InstallState::NotInstalled);
  CHECK(NoStagingLeft(data));
  Drop(data.parent_path());
}

TEST(network_error_is_retried_once_then_reported) {
  const fs::path data = Scratch("net") / "data";
  FakeSource flaky{F().toolZip, 1};
  const Result ok = Install(Opts(data, "realesrgan-x4plus", &flaky));
  CHECK(ok.status == Status::Ok && ok.retried);
  CHECK_EQ(flaky.calls, 2);
  const fs::path data2 = Scratch("net2") / "data";
  FakeSource dead{F().toolZip, 5};
  const Result bad = Install(Opts(data2, "realesrgan-x4plus", &dead));
  CHECK(bad.status == Status::NetworkFailed);
  CHECK_EQ(dead.calls, 2);  // one automatic retry, no more
  CHECK(bad.detail == L"connection reset");
  CHECK(!Exists(data2 / "tools" / "realesrgan-x4plus"));
  CHECK(NoStagingLeft(data2));
  Drop(data.parent_path());
  Drop(data2.parent_path());
}

// The real pinned entry behind a fake source: any other bytes are refused and set aside, nothing is installed.
TEST(pinned_real_esrgan_rejects_other_bytes) {
  const fs::path data = Scratch("pinbad") / "data";
  FakeSource src{F().toolZip};
  Options o = Opts(data, "realesrgan-x4plus", &src);
  o.table = upscalers::kRegistry;
  const Result r = Install(o);
  CHECK(r.status == Status::Mismatch);
  CHECK_EQ(src.calls, 1);
  CHECK(Exists(r.rejected));
  CHECK(!Exists(data / "tools" / "realesrgan-x4plus"));
  Drop(data.parent_path());
}

// The official zip itself, when HP2_ESRGAN_ZIP names a local copy: the pinned hash, the unpack and the check of the content.
// Nothing from it is run. Skipped without the variable.
TEST(pinned_real_esrgan_installs_the_official_zip) {
  const wchar_t* env = _wgetenv(L"HP2_ESRGAN_ZIP");
  if (!env || !*env) {
    std::puts("skipped: HP2_ESRGAN_ZIP not set");
    return;
  }
  const fs::path data = Scratch("pinok") / "data";
  FakeSource src{fs::path(env)};
  Options o = Opts(data, "realesrgan-x4plus", &src);
  o.table = upscalers::kRegistry;
  const Result r = Install(o);
  CHECK(r.status == Status::Ok);
  CHECK(hp2esrgan::ValidateInstall(data / "tools" / "realesrgan-x4plus"));
  CHECK(!FindToolExe(PlacesOf(data)).empty());
  Drop(data.parent_path());
}

TEST(entries_without_a_pinned_url_or_hash_are_not_downloadable) {
  const fs::path data = Scratch("nodl") / "data";
  FakeSource src{F().toolZip};
  Options o = Opts(data, "nomos8ksc", &src);
  o.table = upscalers::kRegistry;  // the real registry: the Nomos pair has no download
  CHECK(Install(o).status == Status::NotDownloadable);
  CHECK_EQ(src.calls, 0);  // the file source is never asked
  Options b = Opts(data, "builtin", &src);
  CHECK(Install(b).status == Status::UnknownId);
  Options u = Opts(data, "no-such", &src);
  CHECK(Install(u).status == Status::UnknownId);
  Options noFn = Opts(data, "realesrgan-x4plus", nullptr);  // pinned but no download function: still no download
  noFn.table = upscalers::kRegistry;
  CHECK(Install(noFn).status == Status::NotDownloadable);
  Drop(data.parent_path());
}

TEST(cancel_during_the_download_changes_nothing) {
  const fs::path data = Scratch("cancel") / "data";
  std::atomic<bool> cancel{false};
  FakeSource src{F().toolZip};
  src.cancelOnCall = true;
  src.cancel = &cancel;
  Options o = Opts(data, "realesrgan-x4plus", &src);
  o.cancel = &cancel;
  const Result r = Install(o);
  CHECK(r.status == Status::Cancelled);
  CHECK_EQ(src.calls, 1);  // a cancel is not retried
  CHECK(!Exists(data / "tools" / "realesrgan-x4plus"));
  CHECK(NoStagingLeft(data));
  Drop(data.parent_path());
}

TEST(cancel_before_the_swap_keeps_the_previous_install) {
  const fs::path data = Scratch("cancel2") / "data";
  FakeSource first{F().modelZip};
  CHECK(Install(Opts(data, "nomos8ksc", &first)).status == Status::Ok);
  std::atomic<bool> cancel{false};
  Options o = Opts(data, "nomos8ksc", nullptr);
  o.localSource = F().modelZip;
  o.cancel = &cancel;
  o.progress = [&](double f, const std::wstring&) {
    if (f >= 0.92) cancel = true;  // cancelled when verification starts
  };
  const Result r = Install(o);
  CHECK(r.status == Status::Cancelled);
  CHECK(Exists(data / "tools" / "nomos8ksc" / "4xNomos8kSC-x4.bin") && Exists(data / "tools" / "nomos8ksc" / "install.ini"));
  CHECK(NoStagingLeft(data));
  Drop(data.parent_path());
}

TEST(local_zip_import_needs_no_zip_hash_but_every_pinned_file_is_checked) {
  const fs::path data = Scratch("import") / "data";
  Options o = Opts(data, "nomos8ksc", nullptr);
  o.localSource = F().modelZip;
  CHECK(Install(o).status == Status::Ok);
  const fs::path data2 = Scratch("import2") / "data";
  Options w = Opts(data2, "nomos8ksc", nullptr);
  w.localSource = F().wrongZip;  // the right sizes, other bytes: the per-file SHA-256 refuses it
  const Result r = Install(w);
  CHECK(r.status == Status::Mismatch);
  CHECK(r.detail == L"4xNomos8kSC-x4.bin");
  CHECK(!Exists(data2 / "tools" / "nomos8ksc"));
  Drop(data.parent_path());
  Drop(data2.parent_path());
}

TEST(local_folder_import_and_incomplete_packages) {
  const fs::path data = Scratch("folder") / "data", src = Scratch("folder-src");
  Put(src / "any" / "4xNomos8kSC-x4.param", kParam);
  Put(src / "any" / "4xNomos8kSC-x4.bin", kBin);
  Options o = Opts(data, "nomos8ksc", nullptr);
  o.localSource = src;
  CHECK(Install(o).status == Status::Ok);
  // a folder with only one half
  const fs::path half = Scratch("folder-half");
  Put(half / "4xNomos8kSC-x4.param", kParam);
  const fs::path data2 = Scratch("folder2") / "data";
  Options h = Opts(data2, "nomos8ksc", nullptr);
  h.localSource = half;
  const Result r = Install(h);
  CHECK(r.status == Status::Incomplete);
  CHECK(r.detail == L"4xNomos8kSC-x4.bin");
  // a tool zip that is not Real-ESRGAN
  const fs::path notTool = Scratch("nottool") / "x.zip";
  WriteZip(notTool, {{"readme.txt", "hello"}});
  Options t = Opts(data2, "realesrgan-x4plus", nullptr);
  t.localSource = notTool;
  CHECK(Install(t).status == Status::Incomplete);
  CHECK(!Exists(data2 / "tools" / "realesrgan-x4plus"));
  CHECK(Install(Opts(data2, "nomos8ksc", nullptr)).status == Status::NotDownloadable);  // (no local source and no fake source given)
  Drop(data.parent_path());
  Drop(src);
  Drop(half);
  Drop(data2.parent_path());
  Drop(notTool.parent_path());
}

TEST(unsafe_zip_entry_names_are_refused) {
  const fs::path data = Scratch("evil") / "data";
  Options o = Opts(data, "nomos8ksc", nullptr);
  o.localSource = F().evilZip;
  const Result r = Install(o);
  CHECK(r.status == Status::Unsafe);
  CHECK(!Exists(data / "tools" / "nomos8ksc"));
  CHECK(!Exists(data / "tools" / "escape.txt") && !Exists(data / "escape.txt"));
  CHECK(NoStagingLeft(data));
  Options bad = Opts(data, "nomos8ksc", nullptr);
  bad.localSource = data / "does-not-exist.zip";
  CHECK(Install(bad).status == Status::OpenFailed);
  Drop(data.parent_path());
}

TEST(a_failed_swap_or_ini_write_restores_the_previous_install) {
  const fs::path data = Scratch("swap") / "data";
  FakeSource first{F().modelZip};
  CHECK(Install(Opts(data, "nomos8ksc", &first)).status == Status::Ok);
  Put(data / "tools" / "nomos8ksc" / "marker.txt", "old install");
  for (int mode = 0; mode < 2; ++mode) {
    Options o = Opts(data, "nomos8ksc", nullptr);
    o.localSource = F().modelZip;
    (mode == 0 ? o.testFailSwap : o.testFailIni) = true;
    const Result r = Install(o);
    CHECK(r.status == Status::WriteFailed);
    CHECK(Slurp(data / "tools" / "nomos8ksc" / "marker.txt") == "old install");  // the previous install, intact
    CHECK(Exists(data / "tools" / "nomos8ksc" / "install.ini"));
    CHECK(Probe(PlacesOf(data), Entry("nomos8ksc"), F().table) != upscalers::InstallState::NotInstalled);
    CHECK(NoStagingLeft(data));
  }
  // a normal reinstall moves the old folder aside to tools\_to_delete (nothing is deleted)
  Options again = Opts(data, "nomos8ksc", nullptr);
  again.localSource = F().modelZip;
  const Result r = Install(again);
  CHECK(r.status == Status::Ok);
  CHECK(!r.previous.empty() && Exists(r.previous / "marker.txt"));
  CHECK(r.previous.string().find("_to_delete") != std::string::npos);
  CHECK(!Exists(data / "tools" / "nomos8ksc" / "marker.txt"));
  Drop(data.parent_path());
}

// A virus scanner or the indexer holds fresh files for a moment, and a folder cannot be renamed then: the swap waits for it.
TEST(a_briefly_held_file_does_not_fail_the_swap) {
  const fs::path data = Scratch("held") / "data";
  FakeSource first{F().modelZip};
  CHECK(Install(Opts(data, "nomos8ksc", &first)).status == Status::Ok);
  Options o = Opts(data, "nomos8ksc", nullptr);
  o.localSource = F().modelZip;
  std::vector<std::thread> holders;
  int held = 0;
  const auto hold = [&](const fs::path& file) {  // no FILE_SHARE_DELETE, as a scanner opens it
    const HANDLE h = CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return;
    ++held;
    holders.emplace_back([h] { Sleep(300), CloseHandle(h); });
  };
  o.progress = [&](double f, const std::wstring&) {
    if (f != 0.97) return;  // verified, about to swap
    hold(data / "tools" / "nomos8ksc" / "4xNomos8kSC-x4.bin");
    hold(data / "tools" / ".staging" / "nomos8ksc" / "inst" / "4xNomos8kSC-x4.bin");
  };
  const Result r = Install(o);
  for (std::thread& t : holders) t.join();
  CHECK_EQ(held, 2);
  CHECK(r.status == Status::Ok);
  CHECK(!r.previous.empty() && Exists(r.previous));
  CHECK(Probe(PlacesOf(data), Entry("nomos8ksc"), F().table) != upscalers::InstallState::NotInstalled);
  Drop(data.parent_path());
}

MINITEST_MAIN()
