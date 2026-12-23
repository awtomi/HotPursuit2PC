// Where the player's own data lives, independent of the binaries (shared by the game and the launcher).
//
// Root(): HP2_DATA_DIR when set -> else an installed build (installed.flag next to the executable, written by the installer)
// keeps it in %LOCALAPPDATA%\HotPursuit2PC -> else portable: the executable's folder. Under it: saves\ (mc0, backups, exports,
// _deleted), launcher.ini, hp2native.ini, screenshots\, textures\, cache\, the logs. The binaries never write next to
// themselves in an installed build.
#pragma once
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace userdata {
namespace fs = std::filesystem;

struct RootInputs {
  std::wstring envDir;         // HP2_DATA_DIR ("" unset)
  fs::path exeDir;             // folder of the running executable
  std::wstring localAppData;   // %LOCALAPPDATA% ("" unknown)
  bool installedFlag = false;  // installed.flag exists next to the executable
};
fs::path ResolveRoot(const RootInputs& in);  // the resolution order, pure (tests)

fs::path ExeDir();
const fs::path& Root();   // resolved once per process (environment, executable folder, marker file)
fs::path Saves();         // Root()\saves
fs::path IniPath();       // Root()\hp2native.ini
fs::path Textures();      // HP2_TEX_DIR when set, else Root()\textures

// ---- bytes ----
std::uint32_t Crc32(const void* data, std::size_t n, std::uint32_t crc = 0);  // zip's CRC-32; pass the previous value to continue
bool ReadWholeFile(const fs::path& file, std::vector<std::uint8_t>& out);
// temp file + MoveFileExW(REPLACE_EXISTING | WRITE_THROUGH); nothing is written when the file already holds exactly these bytes
// (*changed tells which). Directories are created.
bool AtomicWrite(const fs::path& file, const void* data, std::size_t n, bool* changed = nullptr);
// The same for a file that was made next to the target (`temp`): replaces it when the bytes differ, else removes `temp`.
bool ReplaceIfChanged(const fs::path& target, const fs::path& temp, bool* changed = nullptr);

// ---- zip (stored entries only; no external dependency) ----
struct ZipSource {
  std::string name;  // UTF-8, '/' separators
  fs::path file;
};
struct ZipEntry {
  std::string name;
  std::uint32_t crc = 0, size = 0, offset = 0;  // offset of the local header
};
bool WriteZip(const fs::path& zip, const std::vector<ZipSource>& files, std::wstring& error);
bool ReadZipDirectory(const fs::path& zip, std::vector<ZipEntry>& out, std::wstring& error);
// Extracts into `dest` (names with "..", absolute paths or drive letters are refused; the CRC of every entry is checked).
bool ExtractZip(const fs::path& zip, const fs::path& dest, std::wstring& error);

// ---- folders and backups ----
std::wstring Stamp();                                   // "2026-12-01 14-03-59" (sorts by time)
std::vector<fs::path> TreeFiles(const fs::path& dir);   // regular files, relative paths, sorted
// Copies a folder tree, then checks every file's size and CRC against the source. `dst` must not exist (it is made as dst.part
// and renamed when verified).
bool CopyTreeVerified(const fs::path& src, const fs::path& dst, std::wstring& error);
// The tags of the automatic backups' names; each kind is rotated on its own.
inline constexpr wchar_t kBeforeRestoring[] = L" (before restoring)";
inline constexpr wchar_t kBeforeSaving[] = L" (before saving)";  // made by the card server before a run's first change (memcard.h)
bool IsAutomaticBackup(const std::wstring& name);       // "<stamp> (before restoring|saving)"; manual backups and exports never are
// Removes the oldest automatic backups (folders or .zip files in `backupsDir`) beyond `keep`; returns how many.
int RotateAutomatic(const fs::path& backupsDir, int keep);

// ---- the memory card (<saves>\mc0) ----
// Export: a dated stored zip of the whole card, <saves>\exports\HP2-saves-<stamp>.zip (manual exports are never rotated); its
// path is returned in `zipOut`.
bool ExportCard(const fs::path& saves, fs::path& zipOut, std::wstring& error);
// Restore from a backup folder (holding mc0\) or from a .zip (holding mc0/...). Whatever is on the card now is first kept as
// <saves>\backups\<stamp> (before restoring) (named in `keptAs`; the oldest automatic backups beyond 10 go), the new card is made
// aside and swapped in only when complete, and when anything fails the previous card is put back.
bool RestoreCard(const fs::path& saves, const fs::path& source, std::wstring& keptAs, std::wstring& error);
constexpr int kKeepAutomaticBackups = 10;

// First run of an installed build: `newRoot` has no saves\mc0 content but one of `candidates` (a folder that holds saves\mc0) does ->
// COPY it (never moves or deletes), verified by size and CRC; hp2native.ini and launcher.ini are copied too when absent.
// Returns true when something was copied. Every step is described in `log` (one line each).
bool MigrateFirstRun(const fs::path& newRoot, const std::vector<fs::path>& candidates, std::string& log);
// The player asked to bring an older copy's data into this one: its card (only onto an empty card, verified, never moved) and its
// two settings files (this copy's own are kept as <name>.before-import, then -2, -3 ...). On failure the settings stay as they were.
bool BringData(const fs::path& from, const fs::path& to, std::string& log);
// The same into the data root `in` resolves to. With HP2_DATA_DIR set nothing is looked at or copied: that folder is on its own.
bool MigrateFirstRun(const RootInputs& in, const std::vector<fs::path>& candidates, std::string& log);
// The real candidates (registry HKA\Software\HotPursuit2PC\InstallPath, the executable's folder) for Root(); logs through `log`.
bool MigrateFirstRun(std::string& log);

}  // namespace userdata
