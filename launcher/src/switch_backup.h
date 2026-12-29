// Before one build of the program gives way to another (an update, a nightly, the way back to stable), the memory card and the two
// settings files are copied aside. Nothing is moved, rotated or deleted. A card with files goes to
// <root>\\saves\\backups\\<stamp> (before switching)\\ (the Memory Card page lists and restores it); without one only the settings
// are kept, in <root>\\saves\\settings-backups\\.
#pragma once
#include <string>

#include "userdata.h"

namespace switchbackup {
namespace fs = std::filesystem;

inline constexpr const wchar_t* kTag = L" (before switching)";
inline constexpr const wchar_t* kSettingsFiles[] = {L"launcher.ini", L"hp2native.ini"};

// `made` is the backup's folder ("" when there was nothing to keep). False (with `error`) when a copy could not be made.
inline bool Make(const fs::path& root, fs::path& made, std::wstring& error) {
  made.clear();
  std::error_code ec;
  const fs::path saves = root / L"saves", card = saves / L"mc0";
  const bool hasCard = fs::is_directory(card, ec) && !userdata::TreeFiles(card).empty();
  bool hasSettings = false;
  for (const wchar_t* ini : kSettingsFiles) hasSettings |= fs::is_regular_file(root / ini, ec);
  if (!hasCard && !hasSettings) return true;
  const fs::path parent = saves / (hasCard ? L"backups" : L"settings-backups");
  const std::wstring stamp = userdata::Stamp();
  fs::path dir = parent / (stamp + kTag);
  for (int n = 2; fs::exists(dir, ec) && n < 100; ++n) dir = parent / (stamp + L"-" + std::to_wstring(n) + kTag);  // (two in a second)
  if (hasCard && !userdata::CopyTreeVerified(card, dir / L"mc0", error)) return false;
  fs::create_directories(dir, ec);
  for (const wchar_t* ini : kSettingsFiles) {
    if (!fs::is_regular_file(root / ini, ec)) continue;
    fs::copy_file(root / ini, dir / ini, ec);
    if (ec) {
      error = std::wstring(ini) + L" could not be copied.";
      return false;
    }
  }
  made = dir;
  return true;
}

}  // namespace switchbackup
