// Import of a ready-made texture pack (.zip) into <textures>\replace\best. A developer tool of the nightly builds: the zip holds the
// game's replacement names only (<16 hex>-<w>x<h>.png, at its root or in one folder). It is judged whole before anything is written,
// unpacked beside the textures, checked file by file, and only then swapped in; a pack imported earlier moves to <textures>\_to_delete.
// The zip reader and its guards are the Real-ESRGAN import's (esrgan_import.h). No UI here: the caller words the status.
#pragma once
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <string_view>

namespace hp2texpack {
namespace fs = std::filesystem;

enum class Status {
  Ok,
  Cancelled,
  GameRunning,
  OpenFailed,   // the zip cannot be read
  Corrupt,      // not a zip, truncated, bad checksum (detail: entry)
  Unsupported,  // encrypted, zip64, another compression (detail: entry)
  Unsafe,       // a path that could leave the folder (detail: the name)
  BadName,      // an entry that is not a texture name, or one name twice (detail: the name)
  BadImage,     // not a PNG of 1x..8x the size in its name (detail: the name)
  TooBig,       // an entry, the total or the number of entries is over its limit
  NoSpace,      // Result::need bytes are needed
  Empty,        // no texture in the zip
  WriteFailed,  // nothing was replaced
};

inline constexpr unsigned kMaxEntries = 20000;
inline constexpr std::uint64_t kMaxEntry = 96ull << 20;   // one PNG
inline constexpr std::uint64_t kMaxTotal = 8ull << 30;    // all of them
inline constexpr std::uint64_t kSpareBytes = 256ull << 20;
inline constexpr std::uint64_t kAskDisk = ~0ull;          // Options::freeBytes: ask Windows
inline constexpr const wchar_t* kFolder = L"best";        // under replace\: a player folder, so it wins over disc\ and auto\ (tex_cache)

struct Options {
  fs::path zip;
  fs::path textures;  // the game's textures folder (holds replace\)
  std::atomic<bool>* cancel = nullptr;
  std::function<void(double fraction, const std::wstring& file)> progress;  // worker thread; may be empty
  std::function<bool()> gameRunning;                                        // asked before the start and before the swap
  std::uint64_t freeBytes = kAskDisk;                                       // tests
};

struct Result {
  Status status = Status::Ok;
  std::wstring detail;
  unsigned files = 0;
  std::uint64_t need = 0;  // NoSpace
  fs::path previous;       // where the pack imported earlier went
};

// "<16 hex>-<w>x<h>.png" (w, h: 1..4096): the original's size in `w`, `h`.
bool ParseName(std::string_view name, unsigned* w = nullptr, unsigned* h = nullptr);
// The file starts as a PNG whose size is the same whole multiple (1..8) of w x h on both sides.
bool PngMatches(const fs::path& file, unsigned w, unsigned h);

Result Import(const Options& o);

}  // namespace hp2texpack
