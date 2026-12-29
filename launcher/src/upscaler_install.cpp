#include "upscaler_install.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <ctime>
#include <cwctype>
#include <fstream>

#include "esrgan_import.h"
#include "storage.h"

namespace hp2upscalers {
namespace {

std::wstring Wide(const char* s) {
  std::wstring w;
  for (; s && *s; ++s) w += static_cast<wchar_t>(static_cast<unsigned char>(*s));
  return w;
}
std::wstring Wide(const std::string& s) { return Wide(s.c_str()); }

bool EqNoCase(const std::wstring& a, const std::wstring& b) {
  if (a.size() != b.size()) return false;
  for (std::size_t i = 0; i < a.size(); ++i)
    if (std::towlower(a[i]) != std::towlower(b[i])) return false;
  return true;
}

// A regular file called `name` (any case) up to 3 folders deep under `dir`; links are never entered or returned.
fs::path FindFile(const fs::path& dir, const std::wstring& name) {
  std::error_code ec;
  for (fs::recursive_directory_iterator it(dir, fs::directory_options::skip_permission_denied, ec), end; !ec && it != end; it.increment(ec)) {
    std::error_code e2;
    if (it->is_symlink(e2)) {
      if (it->is_directory(e2)) it.disable_recursion_pending();
      continue;
    }
    if (it.depth() > 3) {
      it.disable_recursion_pending();
      continue;
    }
    if (it->is_regular_file(e2) && !e2 && EqNoCase(it->path().filename().wstring(), name)) return it->path();
  }
  return {};
}

bool IsZip(const fs::path& p) {
  std::wstring e = p.extension().wstring();
  std::transform(e.begin(), e.end(), e.begin(), [](wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); });
  return e == L".zip";
}

Status FromZip(hp2esrgan::Status s) {
  using Z = hp2esrgan::Status;
  switch (s) {
    case Z::Ok: return Status::Ok;
    case Z::Cancelled: return Status::Cancelled;
    case Z::OpenFailed: return Status::OpenFailed;
    case Z::Unsupported: return Status::Unsupported;
    case Z::Unsafe: return Status::Unsafe;
    case Z::TooBig: return Status::TooBig;
    case Z::WriteFailed: return Status::WriteFailed;
    default: return Status::Corrupt;
  }
}

std::wstring Stamp() {
  const std::time_t t = std::time(nullptr);
  std::tm tmv{};
  localtime_s(&tmv, &t);
  wchar_t b[32];
  std::wcsftime(b, 32, L"%Y%m%d-%H%M%S", &tmv);
  return b;
}

// Moves `from` (a file or a folder) to <tools>\_to_delete\<name>-<stamp>[-n]; the destination folder is created. Nothing is deleted.
fs::path MoveToDelete(const fs::path& tools, const fs::path& from, const std::wstring& name) {
  std::error_code ec;
  const fs::path dir = tools / L"_to_delete";
  fs::create_directories(dir, ec);
  const std::wstring stamp = Stamp();
  for (int n = 0; n < 100; ++n) {
    const fs::path to = dir / (name + L"-" + stamp + (n ? L"-" + std::to_wstring(n) : std::wstring()));
    if (fs::exists(to, ec)) continue;
    hp2esrgan::RenameRetry(from, to, ec);
    if (!ec) return to;
    return {};
  }
  return {};
}

void RemoveOwn(const fs::path& root, const fs::path& p) {  // our own staging files only
  std::error_code ec;
  if (hp2storage::IsInsideRoot(root, p)) fs::remove_all(p, ec);
}

}  // namespace

fs::path ToolsRoot(const fs::path& dataRoot) { return dataRoot / L"tools"; }
fs::path InstallDir(const fs::path& dataRoot, std::string_view id) { return ToolsRoot(dataRoot) / Wide(std::string(id)); }
fs::path InstallIni(const fs::path& dataRoot, std::string_view id) { return InstallDir(dataRoot, id) / L"install.ini"; }

bool WriteInstallIni(const fs::path& dir, const Upscaler& u, std::string_view zipSha256) {
  const fs::path tmp = dir / L"install.ini.part";
  {
    std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
    if (!f) return false;
    f << "[install]\nid=" << u.id << "\nversion=" << u.version << "\nzip_sha256=" << zipSha256 << "\ninstalled=" << static_cast<long long>(std::time(nullptr)) << "\n";
    if (!f) return false;
  }
  std::error_code ec;
  hp2esrgan::RenameRetry(tmp, dir / L"install.ini", ec);
  return !ec;
}

bool ReadInstallVersion(const fs::path& dir, std::string& version) {
  std::ifstream f(dir / L"install.ini", std::ios::binary);
  if (!f) return false;
  std::string line;
  version.clear();
  while (std::getline(f, line)) {
    while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) line.pop_back();
    if (line.rfind("version=", 0) == 0) version = line.substr(8);
  }
  return true;
}

fs::path FindToolExe(const Places& pl) {
  std::error_code ec;
  for (const fs::path& dir : {InstallDir(pl.dataRoot, kX4plus), pl.esrganFolder, pl.launcherDir / L"tools" / L"realesrgan"}) {
    if (dir.empty()) continue;
    const fs::path exe = dir / L"realesrgan-ncnn-vulkan.exe";
    if (fs::is_regular_file(exe, ec) && fs::is_directory(dir / L"models", ec)) return exe;
  }
  return {};
}

namespace {
// The provenance note is named after the MODEL id (4xNomos8kSC-x4.converted.ini), not the registry id (nomos8ksc).
bool ConvertedNote(const fs::path& dir, const Upscaler& u) {
  if (hp2models::IsConvertedLocally(dir, u.id)) return true;
  for (const hp2models::Known& k : hp2models::kKnownModels)
    if (u.files.size() == 2 && u.files[0].name == k.param.name && hp2models::IsConvertedLocally(dir, k.id)) return true;
  return false;
}
bool FilesOk(const fs::path& dir, const Upscaler& u) {
  std::error_code ec;
  if (u.files.empty()) return hp2esrgan::ValidateInstall(dir);
  for (const hp2models::FileSpec& f : u.files) {
    const fs::path p = dir / Wide(f.name);
    if (!fs::is_regular_file(p, ec) || fs::is_symlink(p, ec)) return false;
    const std::uintmax_t sz = fs::file_size(p, ec);
    // a pair converted locally from an allowlisted .pth (note next to it) may differ in size from the pinned one
    if (ec || sz == 0 || (f.size && sz != f.size && !ConvertedNote(dir, u))) return false;
  }
  return true;
}
bool AnyFile(const fs::path& dir) {
  std::error_code ec;
  if (!fs::is_directory(dir, ec)) return false;
  return fs::directory_iterator(dir, ec) != fs::directory_iterator();
}
}  // namespace

fs::path FindModelsDir(const Places& pl) {
  const Upscaler* u = Find(kNomos);
  if (!u) return {};
  const fs::path dir = InstallDir(pl.dataRoot, kNomos);
  if (FilesOk(dir, *u)) return dir;
  const fs::path legacy = hp2models::ModelsDir(pl.dataRoot);
  return FilesOk(legacy, *u) ? legacy : fs::path();
}

InstallState Probe(const Places& pl, const Upscaler& u, std::span<const Upscaler> table) {
  if (u.builtin) return InstallState::Builtin;
  const std::string id = u.id;
  if (id == kAuto) {  // virtual: both parts must be usable
    const Upscaler* x = Find(kX4plus, table);
    const Upscaler* n = Find(kNomos, table);
    if (!x || !n) return InstallState::NotInstalled;
    return Usable(Probe(pl, *x, table)) && Usable(Probe(pl, *n, table)) ? InstallState::Installed : InstallState::NotInstalled;
  }
  StateInput in;
  const fs::path dir = InstallDir(pl.dataRoot, id);
  in.anyFile = AnyFile(dir);
  in.filesOk = FilesOk(dir, u);
  in.iniPresent = ReadInstallVersion(dir, in.iniVersion);
  if (id == kX4plus) {
    for (const fs::path& d : {pl.esrganFolder, pl.launcherDir / L"tools" / L"realesrgan"})
      if (!d.empty() && hp2esrgan::ValidateInstall(d)) in.legacyOk = true;
  } else if (!u.files.empty()) {
    in.legacyOk = FilesOk(hp2models::ModelsDir(pl.dataRoot), u);
  }
  if (u.runtime && *u.runtime) {
    const Upscaler* rt = Find(u.runtime, table);
    in.runtimeOk = rt && Usable(Probe(pl, *rt, table));
  }
  return ClassifyState(u, in);
}

Result Install(const Options& o) {
  Result r;
  const auto fail = [&](Status s, std::wstring d = {}) {
    r.status = s;
    r.detail = std::move(d);
    return r;
  };
  const auto cancelled = [&] { return o.cancel && o.cancel->load(); };
  const auto report = [&](double f, const std::wstring& w) {
    if (o.progress) o.progress(f, w);
  };
  const Upscaler* u = Find(o.id, o.table);
  if (!u || u->builtin) return fail(Status::UnknownId, Wide(o.id));
  const bool download = o.localSource.empty();
  if (download && !Downloadable(*u)) return fail(Status::NotDownloadable, Wide(u->display));
  if (download && !o.download) return fail(Status::NotDownloadable, Wide(u->display));
  std::error_code ec;
  if (o.dataRoot.empty() || !fs::is_directory(o.dataRoot, ec)) return fail(Status::WriteFailed, L"data folder");

  const fs::path tools = ToolsRoot(o.dataRoot);
  const fs::path staging = tools / L".staging" / Wide(o.id);
  RemoveOwn(o.dataRoot, staging);  // (a leftover of an earlier run)
  fs::create_directories(staging, ec);
  if (ec) return fail(Status::WriteFailed, staging.wstring());
  struct Cleanup {
    const fs::path& root;
    const fs::path& dir;
    ~Cleanup() { RemoveOwn(root, dir); }
  } cleanup{o.dataRoot, staging};

  // 1. The package: downloaded (0.00-0.70, one retry on a network error) or the user's local file.
  fs::path package = o.localSource;
  std::string zipHash = u->zipSha256 ? u->zipSha256 : "";
  const fs::path content = staging / L"x";
  if (download) {
    package = staging / L"pkg.zip";
    report(0.0, L"Downloading");
    std::string err;
    bool ok = false;
    for (int attempt = 0; attempt < 2 && !ok; ++attempt) {
      if (cancelled()) return fail(Status::Cancelled);
      err.clear();
      std::atomic<bool> never{false};
      ok = o.download(u->url, package, o.cancel ? *o.cancel : never,
                      [&](std::uint64_t d, std::uint64_t t) {
                        if (o.bytes) o.bytes(d, t);
                        if (t) report(0.70 * static_cast<double>(d) / static_cast<double>(t), L"Downloading");
                      },
                      err);
      if (!ok && cancelled()) return fail(Status::Cancelled);
      if (!ok && attempt == 0) r.retried = true;
    }
    if (!ok) return fail(Status::NetworkFailed, Wide(err));
    report(0.70, L"Verifying");
    std::string got;
    if (!hp2esrgan::Sha256Hex(package, got) || got != u->zipSha256) {  // never kept as a cache
      r.rejected = MoveToDelete(tools, package, Wide(o.id) + L"-download");
      return fail(Status::Mismatch, L"zip");
    }
    report(0.75, L"Installing");
  } else {
    zipHash.clear();
  }
  if (cancelled()) return fail(Status::Cancelled);

  // 2. Extract (0.75-0.92); a local folder is copied in the same place.
  if (fs::is_directory(package, ec)) {
    if (fs::is_symlink(package, ec)) return fail(Status::Unsafe, package.filename().wstring());
    fs::create_directories(content, ec);
    fs::copy(package, content, fs::copy_options::recursive | fs::copy_options::skip_symlinks, ec);
    if (ec) return fail(Status::WriteFailed, package.filename().wstring());
    std::wstring bad;
    const hp2esrgan::Status vs = hp2esrgan::ValidateStagedTree(content, hp2esrgan::Limits{}, nullptr, &bad);
    if (vs != hp2esrgan::Status::Ok) return fail(FromZip(vs), bad);
  } else if (fs::is_regular_file(package, ec) && IsZip(package)) {
    hp2esrgan::Limits lim;
    lim.maxTotal = 1ull << 30;
    std::wstring d;
    const hp2esrgan::Status zs = hp2esrgan::ExtractZip(package, content, o.dataRoot, lim, o.cancel,
                                                       [&](double f, const std::wstring& w) { report(0.75 + 0.17 * f, w); }, nullptr, &d);
    if (zs != hp2esrgan::Status::Ok) return fail(FromZip(zs), d);
  } else {
    return fail(Status::OpenFailed);
  }
  if (cancelled()) return fail(Status::Cancelled);

  // 3. Verify (0.92-0.97): a tool by ValidateInstall, a model by every pinned file's size + SHA-256. Built into staging\inst.
  report(0.92, L"Verifying");
  const fs::path inst = staging / L"inst";
  fs::create_directories(inst, ec);
  if (u->files.empty()) {
    fs::path root = content;
    std::wstring missing;
    if (!hp2esrgan::ValidateInstall(root, &missing)) {  // the build may sit inside one folder
      fs::path only;
      int dirs = 0;
      for (fs::directory_iterator it(content, ec), end; !ec && it != end; it.increment(ec))
        if (it->is_directory(ec)) only = it->path(), ++dirs;
      if (dirs == 1 && hp2esrgan::ValidateInstall(only, &missing)) root = only;
      else return fail(Status::Incomplete, missing);
    }
    fs::remove(inst, ec);  // (an empty folder: the content is renamed into its place)
    hp2esrgan::RenameRetry(root, inst, ec);
    if (ec) return fail(Status::WriteFailed, Wide(o.id));
  } else {
    for (const hp2models::FileSpec& f : u->files) {
      if (!f.sha256 || !*f.sha256 || !f.size) return fail(Status::NotPinned, Wide(f.name));
      const fs::path src = FindFile(content, Wide(f.name));
      if (src.empty()) return fail(Status::Incomplete, Wide(f.name));
      std::string hex;
      if (fs::file_size(src, ec) != f.size || ec || !hp2esrgan::Sha256Hex(src, hex) || hex != f.sha256) return fail(Status::Mismatch, Wide(f.name));
      hp2esrgan::RenameRetry(src, inst / Wide(f.name), ec);
      if (ec) return fail(Status::WriteFailed, Wide(f.name));
      if (cancelled()) return fail(Status::Cancelled);
    }
  }
  if (cancelled()) return fail(Status::Cancelled);

  // 4. Swap (0.97-1.00): old -> tools\_to_delete, staged -> tools\<id>, install.ini last.
  report(0.97, L"Installing");
  const fs::path dest = InstallDir(o.dataRoot, o.id);
  fs::create_directories(tools, ec);
  if (fs::exists(dest, ec)) {
    r.previous = MoveToDelete(tools, dest, Wide(o.id));
    if (r.previous.empty()) return fail(Status::WriteFailed, Wide(o.id));
  }
  const auto restore = [&] {
    if (!r.previous.empty()) {
      std::error_code e2;
      hp2esrgan::RenameRetry(r.previous, dest, e2);
    }
  };
  hp2esrgan::RenameRetry(o.testFailSwap ? staging / L"missing" : inst, dest, ec);
  if (ec) {
    restore();
    return fail(Status::WriteFailed, Wide(o.id));
  }
  if (o.testFailIni || !WriteInstallIni(dest, *u, zipHash)) {  // install.ini is the "installed" marker: without it the new files go aside
    const fs::path aside = MoveToDelete(tools, dest, Wide(o.id) + L"-failed");
    (void)aside;
    restore();
    return fail(Status::WriteFailed, L"install.ini");
  }
  report(1.0, L"Done");
  r.status = Status::Ok;
  r.installDir = dest;
  return r;
}

fs::path LegacySource(const Places& pl, const Upscaler& u) {
  if (u.builtin) return {};
  if (std::string_view(u.id) == kX4plus) {
    for (const fs::path& d : {pl.esrganFolder, pl.launcherDir / L"tools" / L"realesrgan"})
      if (!d.empty() && hp2esrgan::ValidateInstall(d)) return d;
  } else if (!u.files.empty()) {
    const fs::path d = hp2models::ModelsDir(pl.dataRoot);
    if (FilesOk(d, u)) return d;
  }
  return {};
}

Result MigrateLegacy(const Places& pl, const Options& o) {
  const Upscaler* u = Find(o.id, o.table);
  if (!u || u->builtin) {
    Result r;
    r.status = Status::UnknownId;
    r.detail = Wide(o.id);
    return r;
  }
  const fs::path src = LegacySource(pl, *u);
  if (src.empty()) {
    Result r;
    r.status = Status::Incomplete;
    r.detail = L"legacy";
    return r;
  }
  Options o2 = o;
  o2.download = nullptr;
  o2.localSource = src;
  fs::path stage;
  std::error_code ec;
  if (!u->files.empty()) {  // a model: only its pinned files are staged (the legacy folder may hold much more)
    stage = ToolsRoot(o.dataRoot) / L".staging" / (Wide(o.id) + L"-legacy");
    RemoveOwn(o.dataRoot, stage);
    fs::create_directories(stage, ec);
    for (const hp2models::FileSpec& f : u->files) {  // (stop at the first failure: a later success would clear ec)
      fs::copy_file(src / Wide(f.name), stage / Wide(f.name), fs::copy_options::overwrite_existing, ec);
      if (ec) break;
    }
    if (ec) {
      RemoveOwn(o.dataRoot, stage);
      Result r;
      r.status = Status::WriteFailed;
      r.detail = Wide(o.id);
      return r;
    }
    o2.localSource = stage;
  }
  Result r = Install(o2);
  if (!stage.empty()) RemoveOwn(o.dataRoot, stage);
  if (r.status == Status::Ok) {  // mark it; the original stays where it was
    std::ofstream f(r.installDir / L"install.ini", std::ios::binary | std::ios::app);
    if (f) {
      const std::u8string s = src.u8string();
      f << "migrated_from=";
      f.write(reinterpret_cast<const char*>(s.data()), static_cast<std::streamsize>(s.size()));
      f << "\n";
    }
  }
  return r;
}

}  // namespace hp2upscalers
