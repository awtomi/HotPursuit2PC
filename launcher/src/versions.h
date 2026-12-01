// Older installed versions: find them next to the running one, report the disk they use, and (when the player agrees) move them to an
// archive folder. Nothing is deleted: the folder moves to <parent>\_old_versions\<name> (same volume, a rename), so saves kept inside a
// portable copy are still there if wanted. A version is a folder holding HotPursuit2Launcher.exe whose name carries a version
// ("HotPursuit2PC-v0.4.2-win64", "HotPursuit2PC 0.4.2") either as a sibling of the running one or under <install>\versions\<ver>.
#pragma once
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace versions {
namespace fs = std::filesystem;

struct Installed {
  fs::path folder;
  std::string version;  // "0.4.2"
  std::uint64_t bytes = 0;
  bool hasSaves = false;  // the folder holds saves\mc0 (a portable copy's own data root)
};

// The version in a folder name ("HotPursuit2PC-v0.4.2-win64" -> "0.4.2"; "" when none).
std::string VersionOfName(const std::wstring& folderName);
// Older versions than `currentVersion` around `currentDir` (the running launcher's folder), oldest first. The running folder itself
// is never listed. `sizes` false skips the (slow) size count.
std::vector<Installed> FindOlder(const fs::path& currentDir, const std::string& currentVersion, bool sizes = true);
std::uint64_t TotalBytes(const std::vector<Installed>& v);
std::uint64_t FreeSpace(const fs::path& where);  // bytes available to the user on that volume (0 when unknown)

// The archive folder for `currentDir`: <parent of currentDir>\_old_versions.
fs::path ArchiveRoot(const fs::path& currentDir);
// Moves each folder into the archive (a numbered name when one with that name is already there). Returns how many moved; `message`
// describes problems (a folder in use stays where it is).
int Archive(const fs::path& currentDir, const std::vector<Installed>& list, std::wstring& message);

}  // namespace versions
