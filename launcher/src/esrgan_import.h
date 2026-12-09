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
};

struct Options {
  fs::path zip;
  fs::path installDir;  // <launcher folder>\tools\realesrgan
  fs::path root;        // the folder the install must stay inside (the launcher folder): staging and backup live beside installDir
  Limits limits;
  std::atomic<bool>* cancel = nullptr;
  std::function<void(double fraction, const std::wstring& what)> progress;  // worker thread; may be empty
  bool keepPrevious = false;     // never send the previous install to the bin: leave it as a backup
  bool testFailSwap = false;     // tests only: fail the final rename after the previous install was moved aside
};

// SHA-256 of a file, lower-case hex; false when it cannot be read.
bool Sha256Hex(const fs::path& file, std::string& hex);

// Known official release hashes (see esrgan_import.cpp: left empty until verified against the project's release page).
bool IsKnownOfficial(std::string_view sha256Hex);

// Zip entry name rules: false for absolute paths, drive letters, "..", ADS (":"), control / wildcard characters, trailing dot or
// space and Windows device names (con.txt, nul, com1...). `relative` gets the normalised path with '/' separators.
bool IsSafeEntryName(std::string_view name, std::string* relative = nullptr);

// True when `dir` holds realesrgan-ncnn-vulkan.exe and models\realesrgan-x4plus.param + .bin (what hp2-texup runs). `missing` names the first absent item.
bool ValidateInstall(const fs::path& dir, std::wstring* missing = nullptr);

// Extracts + validates + swaps. Never touches installDir before the staged copy is complete and valid.
Result Import(const Options& o);

}  // namespace hp2esrgan
