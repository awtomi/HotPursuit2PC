// Before one build of the program gives way to another (an update, a nightly, the way back to stable), the memory card and the two
// settings files are copied aside. Nothing is moved, rotated or deleted. A card with files goes to
// <root>\\saves\\backups\\<stamp> (before switching)\\ (the Memory Card page lists and restores it); without one only the settings
// are kept, in <root>\\saves\\settings-backups\\. A backup has its final name only when all of it is there and checked.
#pragma once
#include <chrono>
#include <string>
#include <thread>
#include <vector>

#include "userdata.h"

namespace switchbackup {
namespace fs = std::filesystem;

inline constexpr const wchar_t* kTag = L" (before switching)";
inline constexpr const wchar_t* kSettingsFiles[] = {L"launcher.ini", L"hp2native.ini"};

// The card's files (relative). False when the card is there but cannot be read: that is not an empty card.
inline bool CardFiles(const fs::path& card, std::vector<fs::path>& files) {
  files.clear();
  std::error_code ec;
  const fs::file_status st = fs::status(card, ec);
  if (st.type() == fs::file_type::not_found) return true;
  if (ec || st.type() != fs::file_type::directory) return false;
  fs::recursive_directory_iterator it(card, ec);
  for (const fs::recursive_directory_iterator end; !ec && it != end; it.increment(ec)) {
    std::error_code e2;
    if (it->is_regular_file(e2)) files.push_back(it->path().lexically_relative(card));
    if (e2) return false;
  }
  return !ec;
}

inline bool SameBytes(const fs::path& a, const fs::path& b) {
  std::vector<std::uint8_t> x, y;
  return userdata::ReadWholeFile(a, x) && userdata::ReadWholeFile(b, y) && x == y;
}

// `made` is the backup's folder ("" when there was nothing to keep). False (with `error`) when a copy could not be made; nothing of
// it is left then.
inline bool Make(const fs::path& root, fs::path& made, std::wstring& error) {
  made.clear();
  std::error_code ec;
  const fs::path saves = root / L"saves", card = saves / L"mc0";
  std::vector<fs::path> files;
  if (!CardFiles(card, files)) {
    error = L"The memory card could not be read.";
    return false;
  }
  const bool hasCard = !files.empty();
  bool hasSettings = false;
  for (const wchar_t* ini : kSettingsFiles) hasSettings |= fs::is_regular_file(root / ini, ec);
  if (!hasCard && !hasSettings) return true;
  const fs::path parent = saves / (hasCard ? L"backups" : L"settings-backups");
  const std::wstring stamp = userdata::Stamp();
  fs::path dir = parent / (stamp + kTag);
  for (int n = 2; fs::exists(dir, ec) && n < 100; ++n) dir = parent / (stamp + L"-" + std::to_wstring(n) + kTag);  // (two in a second)
  fs::path part = dir;
  part += L".part";
  const auto fail = [&](std::wstring why) {
    error = std::move(why);
    fs::remove_all(part, ec);  // (our own unfinished copy)
    return false;
  };
  std::wstring why;
  if (hasCard && !userdata::CopyTreeVerified(card, part / L"mc0", why)) return fail(why);
  fs::create_directories(part, ec);
  for (const wchar_t* ini : kSettingsFiles) {
    if (!fs::exists(root / ini, ec)) continue;
    fs::copy_file(root / ini, part / ini, ec);
    if (ec || !SameBytes(root / ini, part / ini)) return fail(std::wstring(L"A copy does not match its original: ") + ini);
  }
  for (int n = 0; n < 10; ++n) {  // (a virus scanner can hold the new files for a moment)
    fs::rename(part, dir, ec);
    if (!ec) break;
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
  }
  if (ec) return fail(L"A file could not be written.");
  made = dir;
  return true;
}

// Does the backup still hold exactly the card as it is now? False once the game has saved since, or when the backup is gone.
inline bool HoldsCard(const fs::path& root, const fs::path& backup) {
  std::error_code ec;
  if (backup.empty() || !fs::is_directory(backup, ec)) return false;
  const fs::path card = root / L"saves" / L"mc0";
  std::vector<fs::path> now, kept;
  if (!CardFiles(card, now) || !CardFiles(backup / L"mc0", kept) || now.size() != kept.size()) return false;
  for (const fs::path& rel : now)
    if (!SameBytes(card / rel, backup / L"mc0" / rel)) return false;
  return true;
}

// What the settings remember about the last backup ([updates] backup_for, backup_name).
struct Marker {
  std::wstring version;  // the version it was made for ("" none)
  std::wstring name;     // the backup's folder, relative to <root>\\saves
};

enum class Start { SameVersion, FirstRun, AlreadyKept, Made, Failed };

// At the start of `shown`, when `last` ran before it. A marker counts once, for its version only, and only while its backup holds the
// card as it is. A start of the same version ends it: the update it was made for did not happen.
inline Start AtStart(const fs::path& root, const std::wstring& last, const std::wstring& shown, Marker& marker, std::wstring& error) {
  if (last == shown) {
    marker = {};
    return Start::SameVersion;
  }
  std::vector<fs::path> files;
  if (last.empty() && CardFiles(root / L"saves" / L"mc0", files) && files.empty()) return Start::FirstRun;  // (a new player: nothing to keep)
  if (marker.version == shown && !marker.name.empty() && HoldsCard(root, root / L"saves" / marker.name)) return Start::AlreadyKept;
  marker = {};
  fs::path made;
  if (!Make(root, made, error)) return Start::Failed;
  if (!made.empty()) marker = {shown, made.lexically_relative(root / L"saves").wstring()};
  return Start::Made;
}

}  // namespace switchbackup
