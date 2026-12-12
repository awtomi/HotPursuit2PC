// Portable .pth runtime (pth_runtime.h): manifest pinned / unpinned logic, in-memory and file SHA-256 verification, the deletion path guard,
// the entry / cleanup dialog logic, tool resolution and the download flow against a fake file source. No network, no Python.
#include <process.h>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <fstream>
#include <string>
#include <vector>

#include "minitest.h"
#include "pth_runtime.h"

using namespace hp2pth;

namespace {
fs::path Scratch(const char* tag) {
  fs::path p = fs::path(HP2_SOURCE_DIR) / ".cache" / "scratch" / (std::string("test-pthrt-") + tag + "-" + std::to_string(_getpid()));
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
std::span<const std::uint8_t> Span(const std::string& s) { return {reinterpret_cast<const std::uint8_t*>(s.data()), s.size()}; }

// A synthetic pinned manifest (strings live as long as the test).
struct Fake {
  std::string dataA = "alpha-wheel-bytes", dataB = "beta-wheel-bytes-longer";
  std::string shaA = Sha256Hex(Span(dataA)), shaB = Sha256Hex(Span(dataB));
  std::vector<Component> m;
  Fake() {
    m.push_back({"alpha", "https://files.pythonhosted.org/packages/aa/alpha-1.0-py3-none-any.whl", dataA.size(), shaA.c_str(), Kind::Wheel});
    m.push_back({"beta", "https://files.pythonhosted.org/packages/bb/beta-2.0-py3-none-any.whl", dataB.size(), shaB.c_str(), Kind::Wheel});
  }
};
}  // namespace

TEST(real_manifest_is_fully_pinned) {
  CHECK(Evaluate(kManifest) == Availability::Ready);
  CHECK(AllPinned(kManifest));
  CHECK(UnpinnedNames(kManifest).empty());
  CHECK(ManifestSane(kManifest));
  CHECK(EntryGate(kManifest, false) == Gate::AskConfirm);
  CHECK(EntryGate(kManifest, true) == Gate::UseExisting);
  // exactly one python embed and one pip wheel; unique file names and hashes
  int py = 0, pip = 0;
  std::vector<std::string> names, hashes;
  for (const Component& c : kManifest) {
    py += c.kind == Kind::PythonEmbed;
    pip += c.kind == Kind::PipWheel;
    names.push_back(FileNameOf(c));
    hashes.push_back(c.sha256);
  }
  CHECK(py == 1 && pip == 1);
  std::sort(names.begin(), names.end());
  std::sort(hashes.begin(), hashes.end());
  CHECK(std::adjacent_find(names.begin(), names.end()) == names.end());
  CHECK(std::adjacent_find(hashes.begin(), hashes.end()) == hashes.end());
  // the approximate totals shown in the dialog track the manifest (MB = 10^6 bytes, 5 % slack)
  const double mb = static_cast<double>(KnownBytes(kManifest)) / 1e6;
  CHECK(mb < kApproxDownloadMb && mb > kApproxDownloadMb * 0.9);
}

TEST(unpinned_manifest_logic_with_synthetic_entries) {
  Fake f;
  std::vector<Component> m = f.m;
  m.push_back({"numpy", "", 0, "", Kind::Wheel});
  m.push_back({"Python (embeddable)", "https://www.python.org/ftp/python/x/py-embed.zip", 10, "", Kind::PythonEmbed});
  CHECK(Evaluate(m) == Availability::NotPinned && !AllPinned(m));
  const std::vector<std::string> un = UnpinnedNames(m);
  CHECK(un.size() == 2 && un[0] == "numpy" && un[1] == "Python (embeddable)");
  CHECK(ManifestSane(m));
  CHECK(EntryGate(m, false) == Gate::NotPinned);
  CHECK(EntryGate(m, true) == Gate::UseExisting);
  CHECK(VerifyBytes(Span(f.dataA), m[2]) == Verify::NotPinned);
}

TEST(manifest_pins_are_well_formed_and_hosts_allowed) {
  for (const Component& c : kManifest) {
    if (*c.sha256) CHECK(IsHex64(c.sha256));
    if (*c.url) {
      CHECK(std::string_view(c.url).rfind("https://", 0) == 0);
      CHECK(AllowedHost(HostOf(c.url)));
      CHECK(!FileNameOf(c).empty());
    }
  }
  CHECK(!AllowedHost("example.com") && !AllowedHost("files.pythonhosted.org.evil.com"));
  CHECK(HostOf("http://files.pythonhosted.org/x").empty());
  CHECK_EQ(HostOf("https://www.python.org/ftp/a.zip"), std::string("www.python.org"));
  CHECK_EQ(FileNameOf(kManifest[2]), std::string("torch-2.15.0-cp312-cp312-win_amd64.whl"));
  CHECK_EQ(std::string(kManifest[0].sha256), std::string("4acbed6dd1c744b0376e3b1cf57ce906f9dc9e95e68824584c8099a63025a3c3"));
  std::uint64_t sum = 0;
  for (const Component& c : kManifest) sum += c.size;
  CHECK_EQ(KnownBytes(kManifest), sum);
}

TEST(pinned_logic_needs_https_size_and_lowercase_hex) {
  Fake f;
  CHECK(Pinned(f.m[0]) && AllPinned(f.m) && Evaluate(f.m) == Availability::Ready);
  Component c = f.m[0];
  c.sha256 = "";
  CHECK(!Pinned(c));
  c = f.m[0];
  c.size = 0;
  CHECK(!Pinned(c));
  c = f.m[0];
  c.url = "http://files.pythonhosted.org/a.whl";
  CHECK(!Pinned(c));
  const std::string up(64, 'A');
  c = f.m[0];
  c.sha256 = up.c_str();
  CHECK(!Pinned(c));
  CHECK(!IsHex64("abc") && IsHex64(std::string(64, 'f')));
  CHECK(!AllPinned({}));
  std::vector<Component> mixed = f.m;
  mixed.push_back({"later", "", 0, "", Kind::Wheel});
  CHECK(Evaluate(mixed) == Availability::NotPinned);
  Component evil = f.m[0];
  evil.url = "https://evil.example.com/a.whl";
  const Component one[] = {evil};
  CHECK(Evaluate(one) == Availability::NotPinned);  // pinned but an unknown host
}

TEST(sha256_of_in_memory_data_and_verification) {
  const std::string abc = "abc";
  CHECK_EQ(Sha256Hex(Span(abc)), std::string("ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"));
  Fake f;
  CHECK(VerifyBytes(Span(f.dataA), f.m[0]) == Verify::Ok);
  CHECK(VerifyBytes(Span(f.dataB), f.m[0]) == Verify::SizeMismatch || VerifyBytes(Span(f.dataB), f.m[0]) == Verify::HashMismatch);
  std::string flipped = f.dataA;
  flipped[0] = 'X';
  CHECK(VerifyBytes(Span(flipped), f.m[0]) == Verify::HashMismatch);  // same size, other content
  const Component unpinned{"u", "", 0, "", Kind::Wheel};
  CHECK(VerifyBytes(Span(f.dataA), unpinned) == Verify::NotPinned);
}

TEST(file_verification_size_hash_and_missing) {
  const fs::path d = Scratch("verify");
  Fake f;
  Put(d / "a.whl", f.dataA);
  CHECK(VerifyFile(d / "a.whl", f.m[0]) == Verify::Ok);
  CHECK(VerifyFile(d / "none.whl", f.m[0]) == Verify::Missing);
  Put(d / "short.whl", "x");
  CHECK(VerifyFile(d / "short.whl", f.m[0]) == Verify::SizeMismatch);
  std::string bad = f.dataA;
  bad.back() = '!';
  Put(d / "bad.whl", bad);
  CHECK(VerifyFile(d / "bad.whl", f.m[0]) == Verify::HashMismatch);
  Drop(d);
}

TEST(runtime_dir_guard_accepts_only_the_exact_folder) {
  const fs::path root = Scratch("guard") / "data";
  fs::create_directories(root);
  const fs::path rt = RuntimeDir(root);
  CHECK(rt == root / "tmp" / "pth-runtime");
  CHECK(IsRuntimeDir(root, rt));
  CHECK(IsRuntimeDir(root, fs::path(rt.wstring() + L"\\")));       // trailing separator
  CHECK(!IsRuntimeDir(root, root));
  CHECK(!IsRuntimeDir(root, root / "tmp"));
  CHECK(!IsRuntimeDir(root, rt / "dl"));
  CHECK(!IsRuntimeDir(root, rt / ".." / "other"));
  CHECK(!IsRuntimeDir(root, root / "upscale-models"));
  CHECK(!IsRuntimeDir(root, root.parent_path() / "tmp" / "pth-runtime"));  // another data root
  CHECK(!IsRuntimeDir(root, fs::path()) && !IsRuntimeDir(fs::path(), rt));
  Drop(root.parent_path());
}

TEST(remove_runtime_deletes_only_that_folder) {
  const fs::path base = Scratch("remove");
  const fs::path root = base / "data";
  Put(root / "upscale-models" / "keep.bin", "model");
  Put(root / "tmp" / "other" / "keep.txt", "other");
  CHECK(RemoveRuntime(root, RuntimeDir(root)) == Removal::NotThere);
  Put(RuntimeDir(root) / "dl" / "x.whl", "wheel");
  Put(RuntimeDir(root) / "python" / "python.exe", "exe");
  CHECK(FolderBytes(RuntimeDir(root)) == 8);
  // Refused: anything but the exact folder; nothing is touched
  CHECK(RemoveRuntime(root, root) == Removal::Refused);
  CHECK(RemoveRuntime(root, root / "tmp") == Removal::Refused);
  CHECK(RemoveRuntime(root, RuntimeDir(root) / "dl") == Removal::Refused);
  CHECK(RemoveRuntime(root, root / "upscale-models") == Removal::Refused);
  CHECK(Exists(RuntimeDir(root) / "dl" / "x.whl") && Exists(root / "upscale-models" / "keep.bin"));
  CHECK(RemoveRuntime(root, RuntimeDir(root)) == Removal::Removed);
  CHECK(!Exists(RuntimeDir(root)));
  CHECK(Exists(root / "upscale-models" / "keep.bin") && Exists(root / "tmp" / "other" / "keep.txt"));  // the neighbours stay
  Drop(base);
}

TEST(remove_runtime_refuses_links_inside_when_they_can_be_made) {
  const fs::path base = Scratch("link");
  const fs::path root = base / "data";
  Put(base / "outside" / "precious.txt", "precious");
  Put(RuntimeDir(root) / "dl" / "x.whl", "wheel");
  std::error_code ec;
  fs::create_directory_symlink(base / "outside", RuntimeDir(root) / "python", ec);
  if (!ec) {  // (creating symlinks needs developer mode / privilege: skipped otherwise)
    CHECK(RemoveRuntime(root, RuntimeDir(root)) == Removal::Refused);
    CHECK(Exists(base / "outside" / "precious.txt") && Exists(RuntimeDir(root) / "dl" / "x.whl"));
    fs::remove(RuntimeDir(root) / "python", ec);
  }
  // the runtime folder itself a link to somewhere else: refused
  Drop(RuntimeDir(root));
  fs::create_directory_symlink(base / "outside", RuntimeDir(root), ec);
  if (!ec) {
    CHECK(!IsRuntimeDir(root, RuntimeDir(root)));
    CHECK(RemoveRuntime(root, RuntimeDir(root)) == Removal::Refused);
    CHECK(Exists(base / "outside" / "precious.txt"));
    fs::remove(RuntimeDir(root), ec);
  }
  Drop(base);
}

TEST(cleanup_and_gate_dialog_logic) {
  CHECK(PlanCleanup(false, CleanupMode::Ask) == CleanupAction::None);
  CHECK(PlanCleanup(true, CleanupMode::Ask) == CleanupAction::Ask);
  CHECK(PlanCleanup(true, CleanupMode::Always) == CleanupAction::DeleteNow);
  CHECK(PlanCleanup(true, CleanupMode::Never) == CleanupAction::None);
  CHECK(ParseCleanupMode("always") == CleanupMode::Always && ParseCleanupMode("never") == CleanupMode::Never);
  CHECK(ParseCleanupMode("") == CleanupMode::Ask && ParseCleanupMode("yes") == CleanupMode::Ask);
  Fake f;
  CHECK(EntryGate(f.m, false) == Gate::AskConfirm);  // pinned, not installed: ask first (no download without a Yes)
  CHECK(EntryGate(f.m, true) == Gate::UseExisting);
  static_assert(kApproxDownloadMb == 195 && kApproxDiskMb == 800);
}

TEST(fetch_downloads_verifies_reuses_and_drops_only_the_bad_file) {
  const fs::path base = Scratch("fetch");
  const fs::path root = base / "data";
  fs::create_directories(root);
  Put(root / "upscale-models" / "keep.bin", "model");
  Fake f;
  int calls = 0;
  bool tamperB = false;
  Options o;
  o.dataRoot = root;
  o.manifest = f.m;
  o.download = [&](const std::string& url, const fs::path& dest, const std::atomic<bool>&, const std::function<void(std::uint64_t, std::uint64_t)>& pr, std::string&) {
    ++calls;
    const bool a = url.find("alpha") != std::string::npos;
    std::string d = a ? f.dataA : f.dataB;
    if (!a && tamperB) d[3] = '#';
    Put(dest, d);
    pr(d.size(), d.size());
    return true;
  };
  // Not pinned: nothing is downloaded at all
  {
    Options u = o;
    std::vector<Component> unp = f.m;
    unp.push_back({"later", "", 0, "", Kind::Wheel});
    u.manifest = unp;
    const Result r = Fetch(u);
    CHECK(r.status == Status::NotPinned && calls == 0);
  }
  tamperB = true;
  Result r = Fetch(o);
  CHECK(r.status == Status::Mismatch);
  CHECK(r.detail == L"beta");
  CHECK(Exists(DownloadDir(root) / "alpha-1.0-py3-none-any.whl"));  // the good one stays
  CHECK(!Exists(DownloadDir(root) / "beta-2.0-py3-none-any.whl"));  // only the bad one is removed
  CHECK(Exists(root / "upscale-models" / "keep.bin"));
  const int before = calls;
  tamperB = false;
  r = Fetch(o);
  CHECK(r.status == Status::Ok);
  CHECK(calls == before + 1);  // alpha was reused, only beta was downloaded again
  r = Fetch(o);
  CHECK(r.status == Status::Ok && calls == before + 1);  // everything verified: nothing is downloaded
  Drop(base);
}

TEST(fetch_reports_network_failure_and_cancel_without_leaving_partials) {
  const fs::path base = Scratch("fetchfail");
  const fs::path root = base / "data";
  fs::create_directories(root);
  Fake f;
  Options o;
  o.dataRoot = root;
  o.manifest = f.m;
  o.download = [&](const std::string&, const fs::path& dest, const std::atomic<bool>&, const std::function<void(std::uint64_t, std::uint64_t)>&, std::string& err) {
    Put(fs::path(dest.wstring() + L".part"), "half");
    err = "timeout";
    return false;
  };
  Result r = Fetch(o);
  CHECK(r.status == Status::NetworkFailed);
  CHECK(r.detail.find(L"alpha") != std::wstring::npos && r.detail.find(L"timeout") != std::wstring::npos);
  CHECK(!Exists(DownloadDir(root) / "alpha-1.0-py3-none-any.whl.part"));
  std::atomic<bool> cancel{true};
  o.cancel = &cancel;
  CHECK(Fetch(o).status == Status::Cancelled);
  Drop(base);
}

TEST(tools_resolve_configured_first_then_portable) {
  const fs::path base = Scratch("tools");
  const fs::path root = base / "data";
  fs::create_directories(root);
  Tools t = ResolveTools(root, fs::path(), fs::path());
  CHECK(t.python.empty() && t.pnnx.empty() && !t.portable && !RuntimeReady(root));  // nothing: PATH is used by the converter
  Put(PythonExe(root), "py");
  CHECK(!RuntimeReady(root));  // marker and pnnx still missing
  Put(PythonDir(root) / "Lib" / "site-packages" / "pnnx" / "pnnx.exe", "pnnx");
  Put(ReadyMarker(root), "[runtime]\nready=1\n");
  CHECK(RuntimeReady(root));
  t = ResolveTools(root, fs::path(), fs::path());
  CHECK(t.portable && t.python == PythonExe(root) && t.pnnx == FindPnnx(root));
  t = ResolveTools(root, fs::path(L"C:\\mine\\python.exe"), fs::path(L"C:\\mine\\pnnx.exe"));  // the player's own paths still win
  CHECK(!t.portable && t.python == fs::path(L"C:\\mine\\python.exe") && t.pnnx == fs::path(L"C:\\mine\\pnnx.exe"));
  Drop(base);
}

TEST(pth_file_enables_site_packages_and_the_pip_wheel) {
  const std::string t = PthFileText("pip-26.0-py3-none-any.whl");
  CHECK(t.find("python312.zip\n") == 0);
  CHECK(t.find("Lib\\site-packages\n") != std::string::npos);
  CHECK(t.find("..\\dl\\pip-26.0-py3-none-any.whl\n") != std::string::npos);
  CHECK(t.rfind("import site\n") == t.size() - 12);
}

// ---- capability probe + decision (fake runners only: no real python is ever started) ----
static ProbeRunner FakeProbe(int* calls, bool ok, bool timeout = false) {
  return [=](const std::wstring& cmd, unsigned t) {
    ++*calls;
    CHECK(cmd.find(L"import torch, spandrel") != std::wstring::npos && t == kProbeTimeoutMs);
    ProbeRun r;
    r.started = true;
    r.timedOut = timeout;
    r.exitCode = ok ? 0 : 1;
    r.tail = ok ? L"ok" : L"ModuleNotFoundError: No module named 'torch'";
    return r;
  };
}

TEST(probe_rejects_the_windowsapps_stub_without_running_it) {
  int calls = 0;
  CHECK(IsWindowsAppsStub(fs::path(L"C:\\Users\\a\\AppData\\Local\\Microsoft\\WindowsApps\\python.exe")));
  CHECK(IsWindowsAppsStub(fs::path(L"C:\\Users\\a\\AppData\\Local\\Microsoft\\WindowsApps\\Python3.12.EXE")));
  CHECK(!IsWindowsAppsStub(fs::path(L"C:\\Python312\\python.exe")));
  CHECK(ProbePython(fs::path(L"C:\\Users\\a\\AppData\\Local\\Microsoft\\WindowsApps\\python.exe"), FakeProbe(&calls, true)) == Probe::Stub);
  CHECK(ProbePython(fs::path(), FakeProbe(&calls, true)) == Probe::Missing);
  CHECK(ProbePython(fs::path(L"C:\\definitely\\not\\here\\python.exe"), FakeProbe(&calls, true)) == Probe::Missing);
  CHECK(calls == 0);
}

TEST(probe_classifies_output_and_caches_only_success) {
  CHECK(ClassifyProbe(true, false, 0, L"ok") == Probe::Ok);
  CHECK(ClassifyProbe(true, false, 0, L"warning x ok  ") == Probe::Ok);
  CHECK(ClassifyProbe(true, false, 1, L"ok") == Probe::Lacks);
  CHECK(ClassifyProbe(true, true, 0, L"ok") == Probe::Lacks);
  CHECK(ClassifyProbe(false, false, 0, L"ok") == Probe::Lacks);
  CHECK(ClassifyProbe(true, false, 0, L"") == Probe::Lacks);
  const fs::path base = Scratch("probe");
  Put(base / "nopy" / "python.exe", "x");
  Put(base / "gdpy" / "python.exe", "x");
  int calls = 0;
  CHECK(ProbePython(base / "nopy" / "python.exe", FakeProbe(&calls, false)) == Probe::Lacks);
  CHECK(ProbePython(base / "nopy" / "python.exe", FakeProbe(&calls, false)) == Probe::Lacks && calls == 2);  // failures are re-checked
  CHECK(ProbePython(base / "nopy" / "python.exe", FakeProbe(&calls, false, true)) == Probe::Lacks);          // timeout
  CHECK(ProbePython(base / "gdpy" / "python.exe", FakeProbe(&calls, true)) == Probe::Ok);
  const int before = calls;
  CHECK(ProbePython(base / "GDPY" / "python.exe", FakeProbe(&calls, false)) == Probe::Ok && calls == before);  // cached, case-insensitive
  CHECK(ProbePnnx(base / "gdpy" / "python.exe") == Probe::Ok && ProbePnnx(base / "none.exe") == Probe::Missing && ProbePnnx(fs::path()) == Probe::Missing);
  Drop(base);
}

TEST(plan_path_python_without_torch_offers_the_runtime) {
  PlanInput in;
  in.python = Probe::Lacks, in.pnnx = Probe::Ok;
  Decision d = DecidePlan(in);
  CHECK(d.plan == Plan::OfferRuntime && d.foundUnusable);
  in.python = Probe::Stub;
  d = DecidePlan(in);
  CHECK(d.plan == Plan::OfferRuntime && d.foundUnusable);
  in.python = Probe::Missing, in.pnnx = Probe::Missing;  // nothing on this PC: offered, but nothing to apologise for
  d = DecidePlan(in);
  CHECK(d.plan == Plan::OfferRuntime && !d.foundUnusable);
  in.python = Probe::Ok;  // python fine, pnnx missing
  d = DecidePlan(in);
  CHECK(d.plan == Plan::OfferRuntime && d.foundUnusable);
}

TEST(plan_failing_override_is_an_error_naming_the_tool) {
  PlanInput in;
  in.pythonConfigured = true;
  in.python = Probe::Lacks, in.pnnx = Probe::Ok;
  CHECK(DecidePlan(in).plan == Plan::ErrorPython);
  in.python = Probe::Stub;
  in.runtimeReady = true;  // even with a ready runtime: the override wins and must work
  CHECK(DecidePlan(in).plan == Plan::ErrorPython);
  in = PlanInput();
  in.pnnxConfigured = true;
  in.python = Probe::Ok, in.pnnx = Probe::Missing;
  CHECK(DecidePlan(in).plan == Plan::ErrorPnnx);
  in.pythonConfigured = true;
  in.python = Probe::Lacks;
  CHECK(DecidePlan(in).plan == Plan::ErrorPython);  // python is reported first
}

TEST(plan_runtime_ready_or_all_good) {
  PlanInput in;
  in.runtimeReady = true;
  in.python = Probe::Lacks, in.pnnx = Probe::Missing;  // PATH candidates are irrelevant when the portable runtime is there
  CHECK(DecidePlan(in).plan == Plan::UseRuntime);
  in = PlanInput();
  in.python = Probe::Ok, in.pnnx = Probe::Ok;
  CHECK(DecidePlan(in).plan == Plan::UseExisting);
  in.pythonConfigured = in.pnnxConfigured = true;
  CHECK(DecidePlan(in).plan == Plan::UseExisting);
}

MINITEST_MAIN()
