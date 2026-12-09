#include "recycle.h"

#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>

#include <string>

#include "storage.h"

namespace hp2recycle {
namespace {

std::wstring DriveRoot(const fs::path& p) {
  std::error_code ec;
  const fs::path abs = fs::absolute(p, ec).lexically_normal();
  const fs::path rn = abs.root_name();
  if (rn.empty()) return L"";
  return rn.wstring() + L"\\";
}

bool Exists(const fs::path& p) {
  std::error_code ec;
  return fs::exists(fs::symlink_status(p, ec)) && !ec;
}

}  // namespace

bool HasRecycleBin(const fs::path& p) {
  const std::wstring root = DriveRoot(p);
  if (root.size() < 3 || root[1] != L':') return false;  // UNC / unknown: no bin
  if (GetDriveTypeW(root.c_str()) != DRIVE_FIXED) return false;
  SHQUERYRBINFO info{};
  info.cbSize = sizeof(info);
  return SHQueryRecycleBinW(root.c_str(), &info) == S_OK;
}

Result Recycle(const fs::path& dataRoot, const std::vector<fs::path>& paths, bool allowPermanent) {
  Result r;
  std::vector<fs::path> todo;
  for (const fs::path& p : paths) {
    if (!hp2storage::IsInsideRoot(dataRoot, p)) {  // root itself, outside, "..", links out: refuse the whole call
      r.status = Status::Refused;
      r.failed = paths;
      return r;
    }
    const fs::path abs = (p.is_absolute() ? p : dataRoot / p).lexically_normal();
    if (Exists(abs)) todo.push_back(abs);
  }
  if (todo.empty()) return r;
  const bool bin = HasRecycleBin(todo.front());
  if (!bin && !allowPermanent) {
    r.status = Status::NoRecycleBin;
    r.failed = todo;
    return r;
  }
  r.permanent = !bin;

  std::wstring list;  // double-null terminated
  for (const fs::path& p : todo) {
    list += p.wstring();
    list.push_back(L'\0');
  }
  list.push_back(L'\0');
  SHFILEOPSTRUCTW op{};
  op.wFunc = FO_DELETE;
  op.pFrom = list.c_str();
  op.fFlags = FOF_NOCONFIRMATION | FOF_SILENT | FOF_NOERRORUI | FOF_NOCONFIRMMKDIR;
  if (bin) op.fFlags |= FOF_ALLOWUNDO;  // (without it the shell deletes for good: only after the explicit permanent confirmation)
  SHFileOperationW(&op);

  for (const fs::path& p : todo) {
    if (Exists(p)) r.failed.push_back(p);
    else ++r.moved;
  }
  if (!r.failed.empty()) r.status = Status::Failed;
  return r;
}

}  // namespace hp2recycle
