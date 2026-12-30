// Import of the Real-ESRGAN ncnn-vulkan Windows zip the player downloaded (U1). The zip is read by our own reader (stored +
// deflate, no third-party code), extracted into a staging folder next to the install folder, validated (the exe and the model
// the app uses) and only then swapped into place. The previous install is renamed aside first and then goes to the Recycle Bin
// (hp2recycle); without a bin it stays as a "<name>.old-<stamp>" backup. Nothing is ever deleted silently.
// No UI and no i18n here: Result carries a status code and a detail (file name) for the caller to word.
#pragma once
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <string_view>
#include <system_error>

namespace hp2esrgan {
namespace fs = std::filesystem;

struct Limits {
  std::uint64_t maxTotal = 1ull << 30;      // all entries together, uncompressed
  std::uint64_t maxEntry = 256ull << 20;    // one entry, uncompressed
  unsigned maxEntries = 2000;
  unsigned maxRatio = 200;                  // uncompressed / compressed, checked for entries above ratioFloor bytes
  std::uint64_t ratioFloor = 1ull << 20;
};

enum class Status {
  Ok,
  Cancelled,
  OpenFailed,    // the zip cannot be read
  Corrupt,       // not a zip, truncated, bad checksum or bad deflate data (detail: entry)
  Unsupported,   // encrypted, zip64, or a method other than stored / deflate (detail: entry)
  Unsafe,        // an entry name that could escape the folder (detail: the name)
  TooBig,        // a size, entry-count or ratio cap was hit (detail: entry)
  Incomplete,    // the zip is not a Real-ESRGAN ncnn-vulkan build (detail: what is missing)
  WriteFailed,   // staging or swap failed; the previous install is unchanged
};

struct Result {
  Status status = Status::Ok;
  std::wstring detail;
  std::string sha256;        // of the zip, lower-case hex (also set on failures after hashing)
  bool official = false;     // sha256 is in kOfficialSha256
  unsigned files = 0;
  fs::path backup;           // the previous install when it was left as a backup (no Recycle Bin / bin failed)
  bool previousRecycled = false;
  bool archiveRecycled = false;  // Options::recycleArchive was on and the selected archive went to the Recycle Bin
  bool quickRunWarning = false;  // the post-extract "-h" run failed: a warning, the import still happened
  bool viaTar = false;           // the archive was a .rar read by the system's tar.exe
};

// Runs the system's tar.exe to extract `archive` into the (empty) `dest`; false + `err` on failure. Injectable (tests never run it).
using RarExtractFn = std::function<bool(const fs::path& archive, const fs::path& dest, std::atomic<bool>* cancel, std::wstring& err)>;
// Post-extract check that the tool starts (`-h`, no GPU work); `dir` holds realesrgan-ncnn-vulkan.exe. Injectable (tests never run it).
using QuickRunFn = std::function<bool(const fs::path& dir)>;

struct Options {
  fs::path zip;
  fs::path installDir;  // <launcher folder>\tools\realesrgan
  fs::path root;        // the folder the install must stay inside (the launcher folder): staging and backup live beside installDir
  Limits limits;
  std::atomic<bool>* cancel = nullptr;
  std::function<void(double fraction, const std::wstring& what)> progress;  // worker thread; may be empty
  bool keepPrevious = false;     // never send the previous install to the bin: leave it as a backup
  bool testFailSwap = false;     // tests only: fail the final rename after the previous install was moved aside
  bool recycleArchive = false;   // after a successful import send the selected archive (that one file) to the Recycle Bin
  bool runQuickCheck = true;     // run quickRun (or the default one) before the swap; a failure is only a warning
  RarExtractFn extractRar;       // empty: SystemTarExtract
  QuickRunFn quickRun;           // empty: RunHelp
};

// True for a ".rar" extension (case-insensitive): the archive is read by tar.exe instead of our zip reader.
bool IsRarPath(const fs::path& p);

// `%SystemRoot%\System32\tar.exe -xf <archive> -C <dest>`: absolute System32 path (no PATH lookup), hidden window, 5 minute cap,
// cancellable. False when tar.exe is missing or cannot read the archive (the caller then asks for the .zip).
bool SystemTarExtract(const fs::path& archive, const fs::path& dest, std::atomic<bool>* cancel, std::wstring& err);

// Runs `<dir>\realesrgan-ncnn-vulkan.exe -h` (prints usage, no GPU work) with the window hidden and a 15 second cap. True when it
// started and ended on its own without a crash status (the tool returns a non-zero code for -h, so the code itself is not judged).
bool RunHelp(const fs::path& dir);

// Walks an extracted tree: no links / reparse points, every relative name passes IsSafeEntryName, the Limits caps hold.
// Status::Ok or Unsafe / TooBig (detail: the offending relative path).
Status ValidateStagedTree(const fs::path& dir, const Limits& limits, unsigned* files, std::wstring* detail);

// The known folder "Downloads" (SHGetKnownFolderPath FOLDERID_Downloads); empty when unavailable. Only the path: nothing is read.
fs::path DownloadsFolder();

// Sends exactly `archive` (a regular .zip / .rar file, not a link) to the Recycle Bin; false when refused or it failed.
bool RecycleArchive(const fs::path& archive);

// SHA-256 of a file, lower-case hex; false when it cannot be read.
bool Sha256Hex(const fs::path& file, std::string& hex);

// Known official release hashes (see esrgan_import.cpp).
bool IsKnownOfficial(std::string_view sha256Hex);

// Zip entry name rules: false for absolute paths, drive letters, "..", ADS (":"), control / wildcard characters, trailing dot or
// space and Windows device names (con.txt, nul, com1...). `relative` gets the normalised path with '/' separators.
bool IsSafeEntryName(std::string_view name, std::string* relative = nullptr);

// True when `dir` holds realesrgan-ncnn-vulkan.exe and models\realesrgan-x4plus.param + .bin (what hp2-texup runs). `missing` names the first absent item.
bool ValidateInstall(const fs::path& dir, std::wstring* missing = nullptr);

// The caller's own rules, on top of the reader's guards, all applied before anything is written. `entry`: every file (not folders),
// which may be given another place in the staging folder; false refuses the zip (Status::Unsafe). `accepted`: after the last entry;
// false refuses it too.
struct Judge {
  std::function<bool(std::string& relative, std::uint64_t size)> entry;
  std::function<bool()> accepted;
};

// Reads a zip (own reader: stored + deflate, zip-slip / bomb guards) and extracts it into `staging` (created after every entry was judged,
// removed on failure; `staging` must be inside `root`). Status Ok or one of the zip failures (detail: the entry). Used by Import and by
// the upscale model import.
Status ExtractZip(const fs::path& zip, const fs::path& staging, const fs::path& root, const Limits& limits, std::atomic<bool>* cancel,
                  const std::function<void(double, const std::wstring&)>& progress, unsigned* files, std::wstring* detail, const Judge* judge = nullptr);

// Renames `from` to `to`, trying again for up to 2 s while something else holds a file inside (access denied or sharing
// violation): a virus scanner or the search indexer does for a moment after the files were written.
void RenameRetry(const fs::path& from, const fs::path& to, std::error_code& ec);

// Extracts + validates + swaps. Never touches installDir before the staged copy is complete and valid.
Result Import(const Options& o);

}  // namespace hp2esrgan
