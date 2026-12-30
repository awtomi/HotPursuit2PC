// The prepared texture cache (ADR 0024): the texture pack's replacements (ADR 0018) decoded, checked, mipmapped and
// compressed ahead of time, outside the game ("Prepare Textures" in the launcher, `hp2-texup --prebuild`), into one file
//   <textures folder>\cache\hd-pack.hp2tc        (HP2_TEX_CACHE_DIR: another folder; the replace folder is only read)
// The game then reads a replacement's GPU-ready levels with one positioned read on the pack's worker thread instead of
// decoding its PNG and building its mips. HP2_TEX_CACHE=0 turns the cache off (the PNGs are used as before).
//
// File: Header, then each entry's data (16-byte aligned), then the index (IndexEntry[count], sorted by hash). The file is
// written whole under "<name>.part" and renamed, so a cancelled or failed build never leaves a half cache.
// Staleness: each entry holds the stamp of the PNG it was made from (path under replace\, size, write time); the game uses
// an entry only when the file it found for that hash has the same stamp (anything else loads the PNG as before). The
// header's fingerprint covers every stamp, so "up to date" is one comparison for the launcher.
#pragma once
#include "texture_pack.h"

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace texcache {

namespace fs = std::filesystem;

constexpr char kMagic[8] = {'H', 'P', '2', 'T', 'E', 'X', 'C', '\x1A'};
constexpr std::uint32_t kVersion = 2;         // the file layout
constexpr std::uint32_t kEncoderVersion = 3;  // what the data is (BC7 encoder, checks, mips): a change rebuilds every entry
// The pair before these (no index checksum, the older mips and crop padding): still read, as before, and reported out of date;
// a build makes every entry again. Never rewritten in place.
constexpr std::uint32_t kOldVersion = 1, kOldEncoderVersion = 2;

enum Format : std::uint8_t { kRgba8 = 0, kBc7 = 1 };  // texpack::Image::format
enum Flag : std::uint8_t {
  kChecked = 1,    // checked against the game's own texture (a dump with the same hash): the game need not check it again
  kRejected = 2,   // that check refused it (alpha unlike the texture's): no data, the game uses no replacement
  kRestored = 4,   // the colour under transparent texels was restored from the texture (RestoreHiddenColour)
  kZeroAlpha = 8,  // level 0 has fully transparent texels (an unchecked entry may then need the restore: the game loads the PNG)
  kNoData = 16,    // not prepared (its name gives no original size, or it could not be read): the game loads the PNG
  kWrapRule2 = 32, // checked with SeamlessWrap's picture test (2026-11-30): a kChecked | kRestored entry without it may have had
                   // a picture's edges blended by the old rule: prebuild makes it again, and the game loads its PNG meanwhile
                   // when it has no transparent texels (the restore can then only have been the wrap)
  kWrapRule3 = 64, // checked with SeamlessWrap's alpha test too (2026-12-25). A kChecked | kRestored entry without it: prebuild makes
                   // it again, and the game meanwhile loads the PNG of the textures the rule changed for (texpack::WrapRuleChanged)
  kEdgeBlocks = 128,  // BC7, a crop picture: after every level's blocks come every level's edge blocks (bc7::EncodeEdges)
};
enum Settings : std::uint32_t { kSettingRgba8 = 1 };  // header settings: kSettingRgba8 = uncompressed (no BC7)

struct Header {
  char magic[8];
  std::uint32_t version, encoder;
  std::uint64_t fingerprint;  // Fingerprint() of the sources it was made from
  std::uint64_t indexOffset;
  std::uint32_t count, settings;
  std::uint64_t dataBytes;
  std::uint64_t reserved[2];  // [0]: upscaler profile (ADR 0037): FNV-1a 64 of the canonical (ui, world) upscaler pair, 0 = the Standard pair (and every older cache)
                              // [1]: layout 2: texpack::Hash of the index (as u32 words)
};
static_assert(sizeof(Header) == 64);

struct IndexEntry {
  std::uint64_t hash;      // the texture's hash (texpack::Hash)
  std::uint64_t offset;    // of its data in the file
  std::uint64_t bytes;     // of data: every level, level 0 first (RGBA8 texels or BC7 blocks)
  std::uint64_t stamp;     // Stamp() of the PNG it was made from
  std::uint64_t checksum;  // texpack::Hash of the data (as u32 words)
  std::uint32_t w, h;      // level 0
  std::uint8_t scale, levels, format, flags;
  std::uint32_t reserved;   // ADR 0037: bit 0 = a UI-category texture, bits 8..15 = the registry index of the upscaler slot that made it (0 in older caches; readers ignore it)
};
static_assert(sizeof(IndexEntry) == 56);
inline bool EntryIsUi(const IndexEntry& e) { return (e.reserved & 1u) != 0; }
inline unsigned EntrySlot(const IndexEntry& e) { return (e.reserved >> 8) & 0xFFu; }
inline std::uint32_t MakeEntryReserved(bool ui, unsigned slot) { return (ui ? 1u : 0u) | ((slot & 0xFFu) << 8); }
// FNV-1a 64 of the canonical upscaler pair text (launcher upscaler_registry.h CanonPair); "" = Standard = 0 (the profile of every cache made before).
inline std::uint64_t ProfileHash(const std::string& canon) {
  if (canon.empty()) return 0;
  std::uint64_t h = 1469598103934665603ull;
  for (const unsigned char c : canon) h = (h ^ c) * 1099511628211ull;
  return h ? h : 1;
}
// The profile the generated textures were made with: `profile=<16 hex digits>` in <texRoot>\replace\disc\generated.ini (0 when absent).
std::uint64_t GeneratedProfile(const fs::path& texRoot);

// ---- sources ----
struct Source {
  std::uint64_t hash = 0;
  std::wstring path;
  std::uint64_t stamp = 0;
  int rank = 2;  // kRankUser, kRankDisc or kRankAuto
};
// The folder a replacement is in decides which file a hash takes (ADR 0026): the player's own files (the replace folder's
// root and any other sub-folder) > replace\disc\ (made from the disc by the launcher) > replace\auto\ (made while playing).
constexpr int kRankAuto = 0, kRankDisc = 1, kRankUser = 2;
int RankOf(const fs::path& relativeToReplaceDir);
// A "_to_delete" folder: put aside, never read. hp2-texup --upgrade used to put the textures it had just replaced in
// replace\_to_delete, where they counted as the player's own files and hid the new ones (the title logo, 0.6.2-nightly.1).
bool IsArchiveDir(const fs::path& dir);
// The replace folder's PNGs as the game picks them (recursive; the highest rank wins a hash, then a later file), sorted by
// hash. `skipRanks`: a bit mask (1 << kRank*) of ranks left out before the choice (the game's HD method).
std::vector<Source> ScanReplace(const fs::path& replaceDir, unsigned skipRanks = 0);
std::uint64_t Stamp(const std::wstring& relativePath, std::uint64_t size, std::int64_t writeTime);
std::uint64_t Fingerprint(const std::vector<Source>& sources);
fs::path CachePath(const fs::path& texRoot);
// The original size a replacement is for, from its name "<hash>-<w>x<h>..." (dump names); false when the name has none.
bool ParseSize(const std::wstring& fileName, std::uint32_t& w, std::uint32_t& h);
// Words of level `l` and its row pitch in bytes, for an image of `format` with level 0 of w x h.
std::size_t LevelWords(std::uint32_t format, std::uint32_t w, std::uint32_t h, std::uint32_t l);

// Words of level `l`'s edge blocks.
std::size_t EdgeWords(std::uint32_t w, std::uint32_t h, std::uint32_t l);

// ---- reading (the game) ----
class Reader {
 public:
  ~Reader();
  bool Open(const fs::path& file);  // false: missing, another version, or damaged (the index does not fit or fails its checksum)
  bool outdated() const { return header_.version != kVersion; }  // the older pair: usable, to be rebuilt
  const IndexEntry* Find(std::uint64_t hash) const;
  bool Read(const IndexEntry& e, std::vector<std::uint32_t>& words) const;  // thread-safe; checks the checksum
  const Header& header() const { return header_; }
  const std::vector<IndexEntry>& entries() const { return index_; }
  void Close();

 private:
  void* file_ = nullptr;
  Header header_{};
  std::vector<IndexEntry> index_;
};

enum class Use { Image, Rejected, Png };
// An entry made into the image the GPU receives for a texture of w x h: `original` (may be null) checks unchecked entries as
// the PNG path does; `mipSkip` drops top levels (kept to sizes BC7 allows). Png: use the PNG instead (stale, damaged, or the
// restore of hidden colour is needed, which wants the full-precision picture).
Use Load(const Reader& r, const IndexEntry& e, std::uint32_t w, std::uint32_t h, const std::uint32_t* original, std::uint32_t mipSkip,
         std::unique_ptr<texpack::Image>& out, std::wstring& note);

struct Status {
  bool exists = false, valid = false, upToDate = false;
  bool outdated = false;  // valid, but in the older layout (upToDate is false)
  std::uint32_t sources = 0;  // PNGs in the replace folder
  std::uint32_t entries = 0;  // in the cache
  std::uint32_t current = 0;  // sources the cache holds as they are now
  std::uint64_t bytes = 0;    // the cache file's size
  std::uint32_t byScale[5] = {};  // entries made at 1x, 2x, 4x, 8x, 16x (the launcher shows the pack's scale)
  // The scale most entries have (the larger one on a tie); 0 when the cache holds none.
  int MainScale() const {
    int best = 0;
    std::uint32_t most = 0;
    for (int i = 0; i < 5; ++i)
      if (byScale[i] && byScale[i] >= most) most = byScale[i], best = 1 << i;
    return best;
  }
};
Status Check(const fs::path& texRoot);

// ---- building (hp2-texup --prebuild, the launcher's Prepare Textures) ----
struct BuildOptions {
  fs::path texRoot;   // the textures folder (replace\ and dump\ in it)
  fs::path output;    // empty: CachePath(texRoot)
  bool bc7 = true;
  std::uint64_t profile = 0;       // Header::reserved[0] (ProfileHash)
  unsigned uiSlot = 0, worldSlot = 0;  // registry indices of the two upscaler slots (IndexEntry::reserved)
  unsigned threads = 0;  // 0: one per logical processor
  const std::atomic<bool>* cancel = nullptr;
  std::function<void(std::uint32_t done, std::uint32_t total)> progress;
  std::function<void(const std::wstring&)> note;
};
struct BuildResult {
  bool ok = false;
  std::wstring error;
  std::uint32_t entries = 0, reused = 0, checked = 0, restored = 0, rejected = 0, failed = 0, bc7 = 0, rgba8 = 0, skipped = 0;
  std::uint64_t bytes = 0, sourceBytes = 0;
  double seconds = 0;
  double psnrSum = 0, psnrMin = 99;  // BC7 level 0 against the decoded PNG (RGBA, dB; 99 = exact), over `bc7` entries made now
  std::uint32_t psnrCount = 0;
};
BuildResult Build(const BuildOptions& o);
// The command line shared by hp2-texup --prebuild and nfshp2 --prebuild-textures:
//   [<textures folder>] [--rgba8] [--threads N] [--progress] [--check] [--profile <hex>[:<ui slot>:<world slot>]]
int RunCli(int argc, wchar_t** argv, int first, const fs::path& defaultRoot);

}  // namespace texcache
