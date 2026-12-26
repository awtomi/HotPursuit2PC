// The disc's files against the manifest, as the game's own check does it (converter/core/src/rom.cpp, quick level): every
// file present with its size, and the SHA-256 of every file up to 64 MiB. So a disc the game would refuse is refused at import.
#pragma once
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace launcher {

inline constexpr std::uint64_t kDiscHashLimit = 64ull << 20;  // (rom.cpp kQuickHashLimit)

// The game only warns about this one (a leftover on the disc that nothing loads).
inline bool OptionalDiscFile(std::wstring_view path) { return path.ends_with(L"VSSVER.SCC"); }

// The first required file that is missing or differs, or `last`. Entry: path, size, sha256 (lower-case hex).
// sizeOf(entry) is empty for a missing file; hashOf(entry) is only asked for small files of the right size.
template <class Entry, class SizeOf, class HashOf>
const Entry* FirstBadDiscFile(const Entry* first, const Entry* last, SizeOf sizeOf, HashOf hashOf) {
  for (const Entry* e = first; e != last; ++e) {
    if (OptionalDiscFile(e->path)) continue;
    const std::optional<std::uint64_t> size = sizeOf(*e);
    if (!size || *size != e->size) return e;
    if (e->size <= kDiscHashLimit && hashOf(*e) != e->sha256) return e;
  }
  return last;
}

}  // namespace launcher
