// Portable .pth conversion runtime: see pth_runtime.h.
#include "pth_runtime.h"

#include <windows.h>
#include <bcrypt.h>

#include <algorithm>
#include <cctype>
#include <cwctype>
#include <fstream>
#include <map>
#include <mutex>

#include "esrgan_import.h"
#include "storage.h"
#include "upscale_models.h"

namespace hp2pth {

namespace {
std::wstring Wide(const std::string& s) { return std::wstring(s.begin(), s.end()); }
std::wstring Lower(std::wstring s) {
  for (wchar_t& c : s) c = static_cast<wchar_t>(std::towlower(c));
  return s;
}
// lexically normal, without a trailing separator
fs::path Norm(const fs::path& p) {
  fs::path n = p.lexically_normal();
  if (!n.empty() && !n.has_filename()) n = n.parent_path();
  return n;
}
bool IsLink(const fs::path& p) {
  std::error_code ec;
  const fs::file_status st = fs::symlink_status(p, ec);
  return !ec && (fs::is_symlink(st) || st.type() == fs::file_type::junction);
}

// Streaming SHA-256 (bcrypt).
struct Hasher {
  BCRYPT_ALG_HANDLE alg = nullptr;
  BCRYPT_HASH_HANDLE h = nullptr;
  std::vector<UCHAR> obj;
  bool ok = false;
  Hasher() {
    if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) < 0) return;
    DWORD n = 0, got = 0;
    if (BCryptGetProperty(alg, BCRYPT_OBJECT_LENGTH, reinterpret_cast<PUCHAR>(&n), sizeof n, &got, 0) < 0) return;
    obj.resize(n);
    ok = BCryptCreateHash(alg, &h, obj.data(), n, nullptr, 0, 0) >= 0;
  }
  ~Hasher() {
    if (h) BCryptDestroyHash(h);
    if (alg) BCryptCloseAlgorithmProvider(alg, 0);
  }
  bool Add(const void* d, std::size_t n) { return ok && BCryptHashData(h, static_cast<PUCHAR>(const_cast<void*>(d)), static_cast<ULONG>(n), 0) >= 0; }
  std::string Hex() {
    UCHAR out[32];
    if (!ok || BCryptFinishHash(h, out, 32, 0) < 0) return std::string();
    static const char* d = "0123456789abcdef";
    std::string s;
    for (UCHAR b : out) s += d[b >> 4], s += d[b & 15];
    return s;
  }
};
}  // namespace

// ---------------------------------------------------------------------------------------------------- manifest ----
bool IsHex64(std::string_view s) {
  if (s.size() != 64) return false;
  for (const char c : s)
    if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
  return true;
}
bool Pinned(const Component& c) {
  return c.url && c.sha256 && std::string_view(c.url).rfind("https://", 0) == 0 && c.size > 0 && IsHex64(c.sha256);
}
bool AllPinned(std::span<const Component> m) {
  if (m.empty()) return false;
  for (const Component& c : m)
    if (!Pinned(c)) return false;
  return true;
}
std::vector<std::string> UnpinnedNames(std::span<const Component> m) {
  std::vector<std::string> r;
  for (const Component& c : m)
    if (!Pinned(c)) r.push_back(c.name);
  return r;
}
std::string HostOf(std::string_view url) {
  if (url.rfind("https://", 0) != 0) return std::string();
  url.remove_prefix(8);
  const std::size_t e = url.find_first_of("/?#:");
  const std::string_view h = url.substr(0, e);
  return std::string(h);
}
bool AllowedHost(std::string_view host) {
  for (const char* ok : {"python.org", "www.python.org", "pypi.org", "files.pythonhosted.org", "bootstrap.pypa.io", "github.com", "objects.githubusercontent.com"})
    if (host == ok) return true;
  return false;
}
std::string FileNameOf(const Component& c) {
  if (!c.url || !*c.url) return std::string();
  std::string_view u = c.url;
  u = u.substr(0, u.find_first_of("?#"));
  const std::size_t s = u.rfind('/');
  return s == std::string_view::npos ? std::string() : std::string(u.substr(s + 1));
}
bool ManifestSane(std::span<const Component> m) {
  for (const Component& c : m) {
    if (!c.url || !*c.url) continue;
    if (!AllowedHost(HostOf(c.url))) return false;
    const std::string f = FileNameOf(c);
    if (f.empty() || f.find_first_of("\\:*?\"<>|") != std::string::npos || f.find("..") != std::string::npos) return false;
  }
  return true;
}
std::uint64_t KnownBytes(std::span<const Component> m) {
  std::uint64_t t = 0;
  for (const Component& c : m) t += c.size;
  return t;
}
Availability Evaluate(std::span<const Component> m) { return AllPinned(m) && ManifestSane(m) ? Availability::Ready : Availability::NotPinned; }

Gate EntryGate(std::span<const Component> m, bool runtimeReady) {
  if (runtimeReady) return Gate::UseExisting;
  return Evaluate(m) == Availability::Ready ? Gate::AskConfirm : Gate::NotPinned;
}
CleanupMode ParseCleanupMode(std::string_view s) { return s == "always" ? CleanupMode::Always : s == "never" ? CleanupMode::Never : CleanupMode::Ask; }
CleanupAction PlanCleanup(bool folderExists, CleanupMode mode) {
  if (!folderExists || mode == CleanupMode::Never) return CleanupAction::None;
  return mode == CleanupMode::Always ? CleanupAction::DeleteNow : CleanupAction::Ask;
}

// ------------------------------------------------------------------------------------------------------ paths ----
fs::path RuntimeDir(const fs::path& dataRoot) { return dataRoot / L"tmp" / L"pth-runtime"; }
fs::path DownloadDir(const fs::path& dataRoot) { return RuntimeDir(dataRoot) / L"dl"; }
fs::path PythonDir(const fs::path& dataRoot) { return RuntimeDir(dataRoot) / L"python"; }
fs::path PythonExe(const fs::path& dataRoot) { return PythonDir(dataRoot) / L"python.exe"; }
fs::path ReadyMarker(const fs::path& dataRoot) { return RuntimeDir(dataRoot) / L"ready.ini"; }
fs::path FindPnnx(const fs::path& dataRoot) {
  std::error_code ec;
  const fs::path py = PythonDir(dataRoot);
  for (const fs::path& c : {py / L"Scripts" / L"pnnx.exe", py / L"Lib" / L"site-packages" / L"pnnx" / L"pnnx.exe"})
    if (fs::is_regular_file(c, ec)) return c;
  const fs::path pkg = py / L"Lib" / L"site-packages" / L"pnnx";
  if (fs::is_directory(pkg, ec)) {
    for (fs::recursive_directory_iterator it(pkg, fs::directory_options::skip_permission_denied, ec), end; !ec && it != end; it.increment(ec))
      if (it->is_regular_file(ec) && Lower(it->path().filename().wstring()) == L"pnnx.exe") return it->path();
  }
  return fs::path();
}
bool RuntimeReady(const fs::path& dataRoot) {
  std::error_code ec;
  return fs::is_regular_file(ReadyMarker(dataRoot), ec) && fs::is_regular_file(PythonExe(dataRoot), ec) && !FindPnnx(dataRoot).empty();
}
Tools ResolveTools(const fs::path& dataRoot, const fs::path& configuredPython, const fs::path& configuredPnnx) {
  Tools t;
  t.python = configuredPython;
  t.pnnx = configuredPnnx;
  const bool portable = !dataRoot.empty() && RuntimeReady(dataRoot);
  if (portable) {
    if (t.python.empty()) t.python = PythonExe(dataRoot), t.portable = true;
    if (t.pnnx.empty()) t.pnnx = FindPnnx(dataRoot), t.portable = true;
  }
  return t;
}

// ------------------------------------------------------------------------------------------------ capability probe ----
bool IsWindowsAppsStub(const fs::path& python) {
  const std::wstring p = Lower(python.generic_wstring());  // forward slashes
  const std::wstring name = Lower(python.filename().wstring());
  return p.find(L"/windowsapps/") != std::wstring::npos && name.rfind(L"python", 0) == 0 && name.size() > 4 && name.compare(name.size() - 4, 4, L".exe") == 0;
}
Probe ClassifyProbe(bool started, bool timedOut, unsigned long exitCode, std::wstring_view tail) {
  if (!started || timedOut || exitCode != 0) return Probe::Lacks;
  while (!tail.empty() && std::iswspace(tail.back())) tail.remove_suffix(1);
  const std::size_t sp = tail.find_last_of(L" \t\r\n");
  const std::wstring_view last = sp == std::wstring_view::npos ? tail : tail.substr(sp + 1);
  return last == L"ok" ? Probe::Ok : Probe::Lacks;
}
Probe ProbePython(const fs::path& python, const ProbeRunner& run) {
  if (python.empty()) return Probe::Missing;
  if (IsWindowsAppsStub(python)) return Probe::Stub;
  std::error_code ec;
  if (!fs::is_regular_file(python, ec)) return Probe::Missing;
  static std::mutex mu;
  static std::map<std::wstring, Probe> cache;
  const std::wstring key = Lower(python.lexically_normal().wstring());
  {
    std::lock_guard<std::mutex> lk(mu);
    const auto it = cache.find(key);
    if (it != cache.end()) return it->second;
  }
  const ProbeRun r = run ? run(L"\"" + python.wstring() + L"\" -I -c \"import torch, spandrel, sys; print('ok')\"", kProbeTimeoutMs) : ProbeRun{};
  const Probe res = ClassifyProbe(r.started, r.timedOut, r.exitCode, r.tail);
  if (res == Probe::Ok) {
    std::lock_guard<std::mutex> lk(mu);
    cache[key] = res;
  }
  return res;
}
Probe ProbePnnx(const fs::path& pnnx) {
  std::error_code ec;
  return !pnnx.empty() && fs::is_regular_file(pnnx, ec) ? Probe::Ok : Probe::Missing;
}
ProbeRunner DefaultProbeRunner(const fs::path& dataRoot) {
  return [dataRoot](const std::wstring& cmd, unsigned timeoutMs) {
    std::error_code ec;
    const fs::path dir = dataRoot / L"tmp";
    fs::create_directories(dir, ec);
    const hp2models::RunResult rr = hp2models::RunHidden(cmd, dir / L"pth-probe.log", timeoutMs, nullptr);
    return ProbeRun{rr.started, rr.timedOut, rr.exitCode, rr.tail};
  };
}
Decision DecidePlan(const PlanInput& in) {
  Decision d;
  // The player's own paths always win, but they must work: a broken override is an error, never a silent fallback.
  if (in.pythonConfigured && in.python != Probe::Ok) return d.plan = Plan::ErrorPython, d;
  if (in.pnnxConfigured && in.pnnx != Probe::Ok) return d.plan = Plan::ErrorPnnx, d;
  if (in.runtimeReady) return d.plan = Plan::UseRuntime, d;  // (the portable tools fill whatever is not configured)
  if (in.python == Probe::Ok && in.pnnx == Probe::Ok) return d.plan = Plan::UseExisting, d;
  d.plan = Plan::OfferRuntime;
  d.foundUnusable = in.python == Probe::Stub || in.python == Probe::Lacks || (in.python == Probe::Ok && in.pnnx == Probe::Missing);
  return d;
}

std::string PthFileText(std::string_view pipWheelFile) {
  std::string s = "python312.zip\n.\nLib\\site-packages\n";
  if (!pipWheelFile.empty()) s += "..\\dl\\" + std::string(pipWheelFile) + "\n";
  s += "import site\n";
  return s;
}

// ------------------------------------------------------------------------------------------------------- hashing ----
std::string Sha256Hex(std::span<const std::uint8_t> data) {
  Hasher h;
  if (!h.Add(data.data(), data.size())) return std::string();
  return h.Hex();
}
Verify VerifyBytes(std::span<const std::uint8_t> data, const Component& c) {
  if (!Pinned(c)) return Verify::NotPinned;
  if (data.size() != c.size) return Verify::SizeMismatch;
  return Sha256Hex(data) == c.sha256 ? Verify::Ok : Verify::HashMismatch;
}
Verify VerifyFile(const fs::path& file, const Component& c) {
  if (!Pinned(c)) return Verify::NotPinned;
  std::error_code ec;
  if (!fs::is_regular_file(file, ec)) return Verify::Missing;
  if (fs::file_size(file, ec) != c.size || ec) return Verify::SizeMismatch;
  std::ifstream in(file, std::ios::binary);
  if (!in) return Verify::Missing;
  Hasher h;
  std::vector<char> buf(1 << 20);
  while (in) {
    in.read(buf.data(), static_cast<std::streamsize>(buf.size()));
    const std::streamsize n = in.gcount();
    if (n > 0 && !h.Add(buf.data(), static_cast<std::size_t>(n))) return Verify::HashMismatch;
  }
  return h.Hex() == c.sha256 ? Verify::Ok : Verify::HashMismatch;
}

// ----------------------------------------------------------------------------------------- guarded deletion ----
bool IsRuntimeDir(const fs::path& dataRoot, const fs::path& dir) {
  if (dataRoot.empty() || dir.empty()) return false;
  const fs::path want = Norm(RuntimeDir(dataRoot));
  if (Lower(Norm(dir).wstring()) != Lower(want.wstring())) return false;
  if (!hp2storage::IsInsideRoot(dataRoot, dir)) return false;
  if (IsLink(dir)) return false;
  // The real location must be <real data root>\tmp\pth-runtime (a junction at <data>\tmp would redirect it elsewhere).
  std::error_code e1, e2;
  const fs::path real = fs::weakly_canonical(dir, e1), root = fs::weakly_canonical(dataRoot, e2);
  if (e1 || e2) return false;
  return Lower(Norm(real).wstring()) == Lower(Norm(root / L"tmp" / L"pth-runtime").wstring());
}
Removal RemoveRuntime(const fs::path& dataRoot, const fs::path& dir) {
  if (!IsRuntimeDir(dataRoot, dir)) return Removal::Refused;
  std::error_code ec;
  if (!fs::exists(dir, ec)) return Removal::NotThere;
  for (fs::recursive_directory_iterator it(dir, fs::directory_options::none, ec), end; !ec && it != end; it.increment(ec))
    if (IsLink(it->path())) return Removal::Refused;
  if (ec) return Removal::Failed;
  fs::remove_all(dir, ec);
  return ec ? Removal::Failed : Removal::Removed;
}
std::uint64_t FolderBytes(const fs::path& dir) {
  std::error_code ec;
  std::uint64_t t = 0;
  for (fs::recursive_directory_iterator it(dir, fs::directory_options::skip_permission_denied, ec), end; !ec && it != end; it.increment(ec)) {
    std::error_code e2;
    if (it->is_regular_file(e2)) t += it->file_size(e2);
  }
  return t;
}

// ------------------------------------------------------------------------------------------ download + install ----
namespace {
bool Cancelled(const Options& o) { return o.cancel && o.cancel->load(); }
// Deletes only a file inside the runtime folder (a partial or failed download).
void DropPartial(const fs::path& dataRoot, const fs::path& f) {
  const fs::path root = RuntimeDir(dataRoot);
  std::error_code ec;
  for (const fs::path& p : {f, fs::path(f.wstring() + L".part")})
    if (hp2storage::IsInsideRoot(root, p) && !IsLink(p)) fs::remove(p, ec);
}
}  // namespace

Result Fetch(const Options& o) {
  Result r;
  const auto fail = [&](Status s, std::wstring d = {}) {
    r.status = s;
    r.detail = std::move(d);
    return r;
  };
  if (!o.download || o.dataRoot.empty()) return fail(Status::WriteFailed, L"data folder");
  if (Evaluate(o.manifest) != Availability::Ready) return fail(Status::NotPinned);
  const fs::path dl = DownloadDir(o.dataRoot);
  std::error_code ec;
  fs::create_directories(dl, ec);
  if (ec) return fail(Status::WriteFailed, dl.wstring());
  static const std::atomic<bool> never{false};
  const double n = static_cast<double>(o.manifest.size());
  double i = 0;
  for (const Component& c : o.manifest) {
    const std::wstring name = Wide(c.name);
    const double f0 = 0.0 + 0.6 * i / n, f1 = 0.6 * (i + 1) / n;
    ++i;
    if (Cancelled(o)) return fail(Status::Cancelled);
    const fs::path dest = dl / Wide(FileNameOf(c));
    if (VerifyFile(dest, c) == Verify::Ok) continue;  // reused
    DropPartial(o.dataRoot, dest);
    if (o.progress) o.progress(f0, L"Downloading", name);
    std::string err;
    const bool ok = o.download(c.url, dest, o.cancel ? *o.cancel : never,
                               [&](std::uint64_t d, std::uint64_t t) {
                                 if (o.bytes) o.bytes(d, t);
                                 if (o.progress && t) o.progress(f0 + (f1 - f0) * static_cast<double>(d) / static_cast<double>(t), L"Downloading", name);
                               },
                               err);
    if (Cancelled(o)) {
      DropPartial(o.dataRoot, dest);
      return fail(Status::Cancelled);
    }
    if (!ok) {
      DropPartial(o.dataRoot, dest);
      return fail(Status::NetworkFailed, name + L": " + Wide(err));
    }
    if (o.progress) o.progress(f1, L"Verifying", name);
    if (VerifyFile(dest, c) != Verify::Ok) {
      DropPartial(o.dataRoot, dest);  // only the bad file, inside the runtime folder
      return fail(Status::Mismatch, name);
    }
  }
  return r;
}

Result Prepare(const Options& o) {
  Result r = Fetch(o);
  if (r.status != Status::Ok) return r;
  const auto fail = [&](Status s, std::wstring d = {}) {
    r.status = s;
    r.detail = std::move(d);
    return r;
  };
  const fs::path dl = DownloadDir(o.dataRoot), py = PythonDir(o.dataRoot), root = RuntimeDir(o.dataRoot);
  std::error_code ec;
  const Component* embed = nullptr;
  std::string pipFile;
  std::vector<fs::path> wheels;
  for (const Component& c : o.manifest) {
    if (c.kind == Kind::PythonEmbed) embed = &c;
    else if (c.kind == Kind::PipWheel) pipFile = FileNameOf(c);
    else wheels.push_back(dl / Wide(FileNameOf(c)));
  }
  if (!embed) return fail(Status::ExtractFailed, L"python");
  if (o.progress) o.progress(0.65, L"Installing", L"Python");
  if (fs::exists(py, ec) && hp2storage::IsInsideRoot(root, py) && !IsLink(py)) fs::remove_all(py, ec);  // a previous half install
  hp2esrgan::Limits lim;
  lim.maxTotal = 600ull << 20;
  unsigned files = 0;
  std::wstring det;
  const hp2esrgan::Status xs = hp2esrgan::ExtractZip(dl / Wide(FileNameOf(*embed)), py, root, lim, o.cancel, {}, &files, &det);
  if (xs == hp2esrgan::Status::Cancelled) return fail(Status::Cancelled);
  if (xs != hp2esrgan::Status::Ok) return fail(Status::ExtractFailed, det);
  {  // site-packages on (the embeddable distribution ignores site by default) + the pip wheel on the path
    std::ofstream pth(py / L"python312._pth", std::ios::binary | std::ios::trunc);
    const std::string t = PthFileText(pipFile);
    pth.write(t.data(), static_cast<std::streamsize>(t.size()));
    if (!pth) return fail(Status::WriteFailed, L"python312._pth");
  }
  fs::create_directories(py / L"Lib" / L"site-packages", ec);
  if (Cancelled(o)) return fail(Status::Cancelled);
  if (o.progress) o.progress(0.75, L"Installing", L"pip");
  std::wstring cmd = hp2models::QuoteArg((py / L"python.exe").wstring()) + L" -m pip install --no-index --no-deps --no-warn-script-location --disable-pip-version-check";
  for (const fs::path& w : wheels) cmd += L" " + hp2models::QuoteArg(w.wstring());
  const hp2models::RunResult rr = hp2models::RunHidden(cmd, root / L"pip.log", o.pipTimeoutMs, o.cancel);
  if (!rr.started) return fail(Status::LaunchFailed, (py / L"python.exe").wstring());
  if (rr.cancelled) return fail(Status::Cancelled);
  if (rr.timedOut || rr.exitCode != 0) return fail(Status::PipFailed, std::to_wstring(rr.exitCode) + L": " + rr.tail);
  if (FindPnnx(o.dataRoot).empty()) return fail(Status::PipFailed, L"pnnx.exe");
  {
    std::ofstream m(ReadyMarker(o.dataRoot), std::ios::binary | std::ios::trunc);
    m << "[runtime]\nready=1\n";
    if (!m) return fail(Status::WriteFailed, L"ready.ini");
  }
  if (o.progress) o.progress(1.0, L"Installing", L"");
  return r;
}

}  // namespace hp2pth
