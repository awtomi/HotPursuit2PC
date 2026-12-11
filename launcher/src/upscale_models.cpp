#include "upscale_models.h"

#include <windows.h>

#include <algorithm>
#include <cwctype>
#include <vector>

#include "esrgan_import.h"
#include "storage.h"

namespace hp2models {
namespace {

std::wstring Wide(const char* s) {
  std::wstring w;
  for (; s && *s; ++s) w += static_cast<wchar_t>(static_cast<unsigned char>(*s));
  return w;
}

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

void RemoveInside(const fs::path& root, const fs::path& p) {  // our own staging / .part files only
  std::error_code ec;
  if (hp2storage::IsInsideRoot(root, p)) fs::remove_all(p, ec);
}

bool IsZip(const fs::path& p) {
  std::wstring e = p.extension().wstring();
  std::transform(e.begin(), e.end(), e.begin(), [](wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); });
  return e == L".zip";
}

}  // namespace

bool IsInstalled(const fs::path& dataRoot, const Known& k) {
  std::error_code ec;
  for (const FileSpec* f : {&k.param, &k.bin}) {
    const fs::path p = ModelsDir(dataRoot) / Wide(f->name);
    if (!fs::is_regular_file(p, ec) || fs::is_symlink(p, ec)) return false;
    const std::uintmax_t sz = fs::file_size(p, ec);
    if (ec || sz == 0) return false;
    if (f->size && sz != f->size) return false;
  }
  return true;
}

fs::path FindUpscaleModel(const fs::path& dataRoot, std::string_view id, std::span<const Known> allow) {
  for (const Known& k : allow)
    if (id == k.id && IsInstalled(dataRoot, k)) return ModelsDir(dataRoot) / Wide(k.param.name);
  return {};
}

Result InstallModel(const Options& o) {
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
  std::error_code ec;
  if (o.dataRoot.empty() || !fs::is_directory(o.dataRoot, ec)) return fail(Status::WriteFailed, L"data folder");

  // 1. The folder to look in: the source itself, or a staging folder with the zip extracted.
  fs::path staging, searchDir = o.source;
  struct Cleanup {
    const fs::path& root;
    fs::path& dir;
    ~Cleanup() {
      if (!dir.empty()) RemoveInside(root, dir);
    }
  } cleanup{o.dataRoot, staging};
  if (fs::is_directory(o.source, ec)) {
    if (fs::is_symlink(o.source, ec)) return fail(Status::Unsafe, o.source.filename().wstring());
  } else if (fs::is_regular_file(o.source, ec) && IsZip(o.source)) {
    staging = o.dataRoot / (L".upscale-model-import-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64()));
    hp2esrgan::Limits lim;
    lim.maxTotal = 768ull << 20;
    lim.maxEntries = 200;
    std::wstring d;
    report(0.0, L"Reading");
    const hp2esrgan::Status zs = hp2esrgan::ExtractZip(o.source, staging, o.dataRoot, lim, o.cancel, [&](double f, const std::wstring& w) { report(f * 0.6, w); }, nullptr, &d);
    if (zs != hp2esrgan::Status::Ok) {
      staging.clear();  // (ExtractZip removed its own staging folder)
      return fail(FromZip(zs), d);
    }
    searchDir = staging;
  } else {
    return fail(Status::OpenFailed);
  }
  if (cancelled()) return fail(Status::Cancelled);

  // 2. Which allowlisted pair is in there.
  const Known* found = nullptr;
  fs::path srcParam, srcBin;
  std::wstring partial;
  for (const Known& k : o.allow) {
    const fs::path pa = FindFile(searchDir, Wide(k.param.name)), bi = FindFile(searchDir, Wide(k.bin.name));
    if (!pa.empty() && !bi.empty()) {
      found = &k;
      srcParam = pa;
      srcBin = bi;
      break;
    }
    if (partial.empty() && (!pa.empty() || !bi.empty())) partial = Wide(pa.empty() ? k.param.name : k.bin.name);  // the missing half
  }
  if (!found) return fail(Status::Unknown, partial);  // no refusal detail beyond the missing half: unknown models are never named
  if (!IsPinned(*found)) return fail(Status::NotPinned, Wide(found->display));

  // 3. Size check on the source (cheap), copy to .part files, hash the COPIES (what will be installed), then rename.
  struct Item {
    const FileSpec* spec;
    fs::path src, part, dst;
  } items[2] = {{&found->bin, srcBin, {}, {}}, {&found->param, srcParam, {}, {}}};  // bin first: the .param (checked by IsInstalled) lands last
  const fs::path dir = ModelsDir(o.dataRoot);
  fs::create_directories(dir, ec);
  if (ec) return fail(Status::WriteFailed, dir.wstring());
  for (Item& it : items) {
    const std::uintmax_t sz = fs::file_size(it.src, ec);
    if (ec || sz != it.spec->size) return fail(Status::Mismatch, Wide(it.spec->name));
    it.dst = dir / Wide(it.spec->name);
    it.part = dir / (Wide(it.spec->name) + L".part");
  }
  const auto dropParts = [&] {
    for (Item& it : items) RemoveInside(o.dataRoot, it.part);
  };
  double step = 0.6;
  for (Item& it : items) {
    if (cancelled()) {
      dropParts();
      return fail(Status::Cancelled);
    }
    report(step, Wide(it.spec->name));
    fs::copy_file(it.src, it.part, fs::copy_options::overwrite_existing, ec);
    if (ec) {
      dropParts();
      return fail(Status::WriteFailed, Wide(it.spec->name));
    }
    step += 0.15;
    std::string hex;
    if (!hp2esrgan::Sha256Hex(it.part, hex) || hex != it.spec->sha256 || fs::file_size(it.part, ec) != it.spec->size) {
      dropParts();
      return fail(Status::Mismatch, Wide(it.spec->name));
    }
    step += 0.05;
  }
  if (cancelled()) {
    dropParts();
    return fail(Status::Cancelled);
  }
  report(0.95, L"Installing");
  for (Item& it : items) {
    fs::rename(it.part, it.dst, ec);  // atomic replace on the same volume
    if (ec) {
      dropParts();
      return fail(Status::WriteFailed, Wide(it.spec->name));
    }
  }
  report(1.0, L"Done");
  r.status = Status::Ok;
  r.id = found->id;
  return r;
}

}  // namespace hp2models
