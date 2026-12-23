// What the launcher's large writes need on the drive, and when HD textures are made by themselves. No UI: tested alone.
#pragma once
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <system_error>
#include <vector>

namespace diskneed {
namespace fs = std::filesystem;

constexpr std::uint64_t kGB = 1000ull * 1000 * 1000;
constexpr std::uint64_t kUnknownFree = ~0ull;

// The size of a whole HD texture pack made from the disc: about 4 GB at 4x, about 17 GB at 8x (measured, GETTING-STARTED), 1 GB at 2x.
inline std::uint64_t HdBytes(int scale) { return scale >= 8 ? 17 * kGB : scale >= 4 ? 4 * kGB : 1 * kGB; }
// What is still to be written when `present` bytes of the same scale are already there (never under 256 MB: an estimate).
inline std::uint64_t HdStillNeeded(int scale, std::uint64_t present) {
  const std::uint64_t all = HdBytes(scale), floor = 256ull * 1000 * 1000;
  return present + floor >= all ? floor : all - present;
}
inline bool Fits(std::uint64_t freeBytes, std::uint64_t need) { return freeBytes == kUnknownFree || freeBytes >= need; }

// Free bytes where `where` is, or will be (the nearest folder that exists); kUnknownFree when Windows cannot tell.
inline std::uint64_t FreeAt(fs::path where) {
  std::error_code ec;
  while (!where.empty() && !fs::exists(where, ec) && where != where.parent_path()) where = where.parent_path();
  const fs::space_info s = fs::space(where, ec);
  return ec || s.available == static_cast<std::uintmax_t>(-1) ? kUnknownFree : static_cast<std::uint64_t>(s.available);
}
inline std::uint64_t BytesIn(const fs::path& folder) {
  std::uint64_t n = 0;
  std::error_code ec;
  for (fs::recursive_directory_iterator it(folder, fs::directory_options::skip_permission_denied, ec), end; !ec && it != end; it.increment(ec)) {
    std::error_code e2;
    if (it->is_regular_file(e2)) {
      const auto size = it->file_size(e2);
      if (!e2) n += size;
    }
  }
  return n;
}

// Both files exist and hold the same bytes (a copy that an earlier run finished: it is not made again).
inline bool SameBytes(const fs::path& a, const fs::path& b) {
  std::error_code ec;
  const auto size = fs::file_size(a, ec);
  if (ec || fs::file_size(b, ec) != size || ec) return false;
  std::ifstream x(a, std::ios::binary), y(b, std::ios::binary);
  if (!x || !y) return false;
  std::vector<char> p(1 << 20), q(1 << 20);
  for (std::uintmax_t left = size; left;) {
    const std::size_t n = static_cast<std::size_t>(std::min<std::uintmax_t>(left, p.size()));
    if (!x.read(p.data(), static_cast<std::streamsize>(n)) || !y.read(q.data(), static_cast<std::streamsize>(n))) return false;
    if (std::memcmp(p.data(), q.data(), n) != 0) return false;
    left -= n;
  }
  return true;
}

// HD textures made by themselves (ADR 0026): never inside the setup (it asks on its last screen), only when the pack will be used,
// and only when it fits on the drive.
struct HdAsk {
  bool inSetup = false;      // a wizard screen is open
  bool playAfter = false;    // the player is waiting to play
  bool realtimeOnly = false; // [textures] method: made while playing only
  bool generated = false;    // there is a pack already
  bool hasDisc = false;
  bool hasTool = false;      // hp2-texup.exe
  bool packUsed = true;      // [textures] replace (off on the Minimum preset and at 1x)
  bool jobRunning = false;
  std::uint64_t freeBytes = kUnknownFree;
  int scale = 4;
};
enum class Hd { No, Make, NoSpace };
inline Hd DecideHd(const HdAsk& a) {
  if (a.playAfter || a.realtimeOnly || a.generated || !a.hasDisc || !a.hasTool || !a.packUsed || a.jobRunning) return Hd::No;
  if (!Fits(a.freeBytes, HdBytes(a.scale))) return Hd::NoSpace;
  return a.inSetup ? Hd::No : Hd::Make;
}
// Whether the setup's last screen offers to make them: what DecideHd would do outside the setup.
inline Hd OfferHd(HdAsk a) {
  a.inSetup = false;
  a.playAfter = false;
  return DecideHd(a);
}

}  // namespace diskneed
