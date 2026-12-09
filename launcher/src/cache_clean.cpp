#include "cache_clean.h"

#include <algorithm>
#include <cwctype>

#include "recycle.h"
#include "storage.h"

namespace cacheclean {
namespace {

std::wstring Lower(std::wstring s) {
  std::transform(s.begin(), s.end(), s.begin(), [](wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); });
  return s;
}

bool CacheExtension(const fs::path& f) {
  const std::wstring e = Lower(f.extension().wstring());
  return e == L".bin" || e == L".tmp" || e == L".part" || e == L".zip" || e == L".exe";
}

struct Place {
  const hp2storage::RelDir* dir;  // the shared list (storage.h), same order as the labels below
  const wchar_t* label;
  bool (*accept)(const fs::path&);
};
bool ShaderFile(const fs::path& f) {
  const std::wstring e = Lower(f.extension().wstring());
  return e == L".bin" || e == L".tmp" || e == L".part";
}
const Place kPlaces[] = {
    {&hp2storage::kCacheDirs[0], L"Shader cache", ShaderFile},
    {&hp2storage::kCacheDirs[1], L"Update downloads", CacheExtension},
};

bool SamePath(const fs::path& a, const fs::path& b) { return Lower(a.lexically_normal().wstring()) == Lower(b.lexically_normal().wstring()); }

}  // namespace

std::uint64_t FolderSize(const fs::path& dir) {
  std::error_code ec;
  if (!fs::is_directory(dir, ec) || fs::is_symlink(dir, ec)) return 0;
  std::uint64_t total = 0;
  for (fs::recursive_directory_iterator it(dir, fs::directory_options::skip_permission_denied, ec), end; !ec && it != end; it.increment(ec)) {
    std::error_code e2;
    if (it->is_symlink(e2)) {  // (a link or junction: neither counted nor entered)
      if (it->is_directory(e2)) it.disable_recursion_pending();
      continue;
    }
    if (it->is_regular_file(e2)) total += it->file_size(e2);
  }
  return total;
}

std::vector<Entry> Scan(const fs::path& dataRoot) {
  std::vector<Entry> out;
  std::error_code ec;
  for (const Place& p : kPlaces) {
    const fs::path dir = hp2storage::DirPath(dataRoot, *p.dir);
    if (!fs::is_directory(dir, ec) || fs::is_symlink(dir, ec)) continue;
    Entry e;
    e.folder = dir;
    e.label = p.label;
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
      std::error_code e2;
      if (it->is_symlink(e2) || !it->is_regular_file(e2) || !p.accept(it->path())) continue;
      e.bytes += it->file_size(e2);
      e.files.push_back(it->path());
    }
    if (!e.files.empty()) out.push_back(std::move(e));
  }
  return out;
}

std::uint64_t Total(const std::vector<Entry>& e) {
  std::uint64_t t = 0;
  for (const Entry& x : e) t += x.bytes;
  return t;
}

std::uint64_t Clean(const fs::path& dataRoot, const std::vector<Entry>& e, int* failed, hp2recycle::Status* status, bool allowPermanent) {
  std::uint64_t freed = 0;
  if (status) *status = hp2recycle::Status::Ok;
  std::vector<fs::path> batch;
  std::vector<std::uint64_t> sizes;
  if (failed) *failed = 0;
  std::error_code ec;
  for (const Entry& x : e) {
    const Place* place = nullptr;  // the entry's folder must be exactly one of the two places under this root
    for (const Place& p : kPlaces)
      if (SamePath(x.folder, hp2storage::DirPath(dataRoot, *p.dir))) place = &p;
    if (!place) {
      if (failed) *failed += static_cast<int>(x.files.size());
      continue;
    }
    for (const fs::path& f : x.files) {
      if (!SamePath(f.parent_path(), x.folder) || !place->accept(f) || fs::is_symlink(f, ec) || !fs::is_regular_file(f, ec)) {
        if (failed) ++*failed;
        continue;
      }
      batch.push_back(f);
      sizes.push_back(fs::file_size(f, ec));
    }
  }
  // To the Recycle Bin (never a silent permanent delete: see recycle.h).
  const hp2recycle::Result r = hp2recycle::Recycle(dataRoot, batch, allowPermanent);
  if (status) *status = r.status;
  for (std::size_t i = 0; i < batch.size(); ++i) {
    const bool left = std::find(r.failed.begin(), r.failed.end(), batch[i]) != r.failed.end();
    if (!left) freed += sizes[i];
    else if (failed) ++*failed;
  }
  return freed;
}

}  // namespace cacheclean
