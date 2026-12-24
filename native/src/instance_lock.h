// One game per data folder: two copies would write the same memory card, settings and backups. The first one holds a named
// mutex, whose name comes from the folder's full path, until its process ends; Windows closes the handle of a crashed copy, so
// nothing stays behind. Copies on different data folders do not see each other.
#pragma once
#include <windows.h>

#include <cstdint>
#include <cwchar>
#include <filesystem>
#include <string>
#include <system_error>

namespace instance {

inline constexpr int kExitDataInUse = 8;  // the game's exit code when another copy holds its data folder
inline constexpr wchar_t kDataInUseText[] = L"The game is already running with this data folder. Close it before starting another one.";

// The same folder however it was written: relative or full, either slash, any letter case, a trailing slash, a link to it.
inline std::wstring MutexName(const std::filesystem::path& folder) {
  std::error_code ec;
  std::filesystem::path full = std::filesystem::absolute(folder, ec);
  if (ec) full = folder;
  if (const std::filesystem::path real = std::filesystem::weakly_canonical(full, ec); !ec) full = real;
  std::wstring text = full.lexically_normal().make_preferred().wstring();
  while (!text.empty() && text.back() == L'\\') text.pop_back();
  CharUpperBuffW(text.data(), static_cast<DWORD>(text.size()));
  std::uint64_t hash = 0xCBF29CE484222325ull;  // FNV-1a (a mutex name cannot hold a path: no backslashes, limited length)
  for (const wchar_t c : text) hash = (hash ^ static_cast<std::uint16_t>(c)) * 0x100000001B3ull;
  wchar_t name[64] = {};
  std::swprintf(name, 64, L"Global\\HotPursuit2PC.Data.%016llX", static_cast<unsigned long long>(hash));
  return name;
}

class DataLock {
 public:
  DataLock() = default;
  DataLock(const DataLock&) = delete;
  DataLock& operator=(const DataLock&) = delete;
  ~DataLock() { Release(); }

  // False when another copy holds the folder. A mutex that cannot be made for any other reason does not stop the game.
  bool Take(const std::filesystem::path& folder) {
    Release();
    handle_ = CreateMutexW(nullptr, FALSE, MutexName(folder).c_str());
    const DWORD error = GetLastError();
    if (handle_ && error != ERROR_ALREADY_EXISTS) return true;
    if (!handle_) return error != ERROR_ACCESS_DENIED;  // (denied: another Windows user's copy)
    Release();
    return false;
  }
  void Release() {
    if (handle_) CloseHandle(handle_);
    handle_ = nullptr;
  }

 private:
  HANDLE handle_ = nullptr;
};

}  // namespace instance
