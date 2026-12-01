#include "versions.h"

#include <windows.h>

#include <algorithm>
#include <cwctype>

#include "cache_clean.h"
#include "updater.h"

namespace versions {

std::string VersionOfName(const std::wstring& name) {
  // the first digit run that starts a "d.d" pattern, with the 'v' or separator before it
  for (std::size_t i = 0; i < name.size(); ++i) {
    if (!iswdigit(name[i]) || (i > 0 && iswdigit(name[i - 1]))) continue;
    std::size_t j = i;
    int dots = 0;
    while (j < name.size() && (iswdigit(name[j]) || (name[j] == L'.' && j + 1 < name.size() && iswdigit(name[j + 1])))) {
      if (name[j] == L'.') ++dots;
      ++j;
    }
    if (dots == 0) continue;
    std::string v;
    for (std::size_t k = i; k < j; ++k) v += static_cast<char>(name[k]);
    return v;
  }
  return {};
}

namespace {
bool IsInstall(const fs::path& dir) {
  std::error_code ec;
  return fs::is_regular_file(dir / L"HotPursuit2Launcher.exe", ec);
}
bool SameFolder(const fs::path& a, const fs::path& b) {
  std::error_code ec;
  if (fs::equivalent(a, b, ec)) return true;
  return false;
}
}  // namespace

std::vector<Installed> FindOlder(const fs::path& currentDir, const std::string& currentVersion, bool sizes) {
  std::vector<Installed> out;
  update::Version cur;
  if (!update::ParseVersion(currentVersion, cur)) return out;
  std::error_code ec;
  const auto consider = [&](const fs::path& dir, const std::string& version) {
    update::Version v;
    if (version.empty() || !update::ParseVersion(version, v) || update::Compare(v, cur) >= 0) return;
    if (SameFolder(dir, currentDir) || !IsInstall(dir)) return;
    Installed i;
    i.folder = dir;
    i.version = version;
    i.hasSaves = fs::is_directory(dir / L"saves" / L"mc0", ec);
    if (sizes) i.bytes = cacheclean::FolderSize(dir);
    out.push_back(std::move(i));
  };
  const fs::path parent = currentDir.parent_path();
  if (fs::is_directory(parent, ec))
    for (fs::directory_iterator it(parent, ec), end; !ec && it != end; it.increment(ec)) {
      std::error_code e2;
      if (!it->is_directory(e2) || it->is_symlink(e2)) continue;
      const std::wstring name = it->path().filename().wstring();
      if (name.rfind(L"HotPursuit2PC", 0) == 0) consider(it->path(), VersionOfName(name));
    }
  const fs::path side = currentDir / L"versions";
  if (fs::is_directory(side, ec))
    for (fs::directory_iterator it(side, ec), end; !ec && it != end; it.increment(ec)) {
      std::error_code e2;
      if (!it->is_directory(e2) || it->is_symlink(e2)) continue;
      consider(it->path(), VersionOfName(it->path().filename().wstring()));
    }
  std::sort(out.begin(), out.end(), [](const Installed& a, const Installed& b) {
    update::Version x, y;
    update::ParseVersion(a.version, x);
    update::ParseVersion(b.version, y);
    return update::Compare(x, y) < 0;
  });
  return out;
}

std::uint64_t TotalBytes(const std::vector<Installed>& v) {
  std::uint64_t t = 0;
  for (const Installed& i : v) t += i.bytes;
  return t;
}

std::uint64_t FreeSpace(const fs::path& where) {
  ULARGE_INTEGER avail = {};
  fs::path p = where;
  std::error_code ec;
  while (!p.empty() && !fs::exists(p, ec) && p.has_parent_path() && p.parent_path() != p) p = p.parent_path();
  return GetDiskFreeSpaceExW(p.c_str(), &avail, nullptr, nullptr) ? avail.QuadPart : 0;
}

fs::path ArchiveRoot(const fs::path& currentDir) { return currentDir.parent_path() / L"_old_versions"; }

int Archive(const fs::path& currentDir, const std::vector<Installed>& list, std::wstring& message) {
  const fs::path root = ArchiveRoot(currentDir);
  std::error_code ec;
  fs::create_directories(root, ec);
  int moved = 0, failed = 0;
  for (const Installed& i : list) {
    if (SameFolder(i.folder, currentDir)) continue;  // (never the running one)
    fs::path dest = root / i.folder.filename();
    for (int n = 2; fs::exists(dest, ec) && n < 100; ++n) dest = root / (i.folder.filename().wstring() + L" (" + std::to_wstring(n) + L")");
    fs::rename(i.folder, dest, ec);
    if (ec) ++failed;
    else ++moved;
  }
  message = failed ? std::to_wstring(failed) + L" folder(s) could not be moved (in use?)." : std::wstring();
  return moved;
}

}  // namespace versions
