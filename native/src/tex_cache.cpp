// The prepared texture cache: sources, reading, loading (ADR 0024). See tex_cache.h. Building is in tex_cache_build.cpp.
#include "tex_cache.h"

#include "bc7.h"

#include <windows.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwctype>
#include <unordered_map>

namespace texcache {
namespace {

using u32 = std::uint32_t;
using u64 = std::uint64_t;

u64 Fnv(u64 h, const void* data, std::size_t n) {
  const auto* p = static_cast<const unsigned char*>(data);
  for (std::size_t i = 0; i < n; ++i) h = (h ^ p[i]) * 0x100000001B3ull;
  return h;
}

}  // namespace

std::uint64_t Stamp(const std::wstring& relativePath, std::uint64_t size, std::int64_t writeTime) {
  std::wstring rel = relativePath;
  std::transform(rel.begin(), rel.end(), rel.begin(), [](wchar_t c) { return c == L'/' ? L'\\' : static_cast<wchar_t>(std::towlower(c)); });
  u64 h = Fnv(0xCBF29CE484222325ull, rel.data(), rel.size() * sizeof(wchar_t));
  h = Fnv(h, &size, sizeof size);
  return Fnv(h, &writeTime, sizeof writeTime);
}

int RankOf(const fs::path& rel) {
  if (rel.empty() || std::next(rel.begin()) == rel.end()) return kRankUser;  // (a file in the folder itself)
  std::wstring first = rel.begin()->wstring();
  std::transform(first.begin(), first.end(), first.begin(), [](wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); });
  return first == L"disc" ? kRankDisc : first == L"auto" ? kRankAuto : kRankUser;
}

bool IsArchiveDir(const fs::path& dir) { return _wcsicmp(dir.filename().c_str(), L"_to_delete") == 0; }

std::vector<Source> ScanReplace(const fs::path& replaceDir, unsigned skipRanks) {
  std::unordered_map<u64, Source> found;
  std::error_code ec;
  if (fs::is_directory(replaceDir, ec))
    for (auto it = fs::recursive_directory_iterator(replaceDir, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
      if (it->is_directory(ec) && IsArchiveDir(it->path())) {
        it.disable_recursion_pending();
        continue;
      }
      if (!it->is_regular_file(ec)) continue;
      std::wstring ext = it->path().extension().wstring();
      std::transform(ext.begin(), ext.end(), ext.begin(), ::towlower);
      u64 hash = 0;
      if (ext != L".png" || !texpack::ParseName(it->path().filename().wstring(), hash)) continue;
      const fs::path rel = it->path().lexically_relative(replaceDir);
      const int rank = RankOf(rel);
      if (skipRanks & (1u << rank)) continue;
      const auto had = found.find(hash);
      if (had != found.end() && had->second.rank > rank) continue;  // (a file of a higher rank keeps the hash)
      std::error_code fec;
      const u64 size = it->file_size(fec);
      const std::int64_t time = static_cast<std::int64_t>(it->last_write_time(fec).time_since_epoch().count());
      Source& s = found[hash];  // (among equals a later file wins, as in the game)
      s.hash = hash;
      s.path = it->path().wstring();
      s.rank = rank;
      s.stamp = Stamp(rel.wstring(), size, time);
    }
  std::vector<Source> out;
  out.reserve(found.size());
  for (auto& kv : found) out.push_back(std::move(kv.second));
  std::sort(out.begin(), out.end(), [](const Source& a, const Source& b) { return a.hash < b.hash; });
  return out;
}

std::uint64_t Fingerprint(const std::vector<Source>& sources) {
  u64 h = 0xCBF29CE484222325ull;
  for (const Source& s : sources) {
    h = Fnv(h, &s.hash, sizeof s.hash);
    h = Fnv(h, &s.stamp, sizeof s.stamp);
  }
  return h;
}

fs::path CachePath(const fs::path& texRoot) {
  if (const wchar_t* dir = _wgetenv(L"HP2_TEX_CACHE_DIR"); dir && *dir) return fs::path(dir) / L"hd-pack.hp2tc";
  return texRoot / L"cache" / L"hd-pack.hp2tc";
}

bool ParseSize(const std::wstring& fileName, std::uint32_t& w, std::uint32_t& h) {
  if (fileName.size() < 20 || fileName[16] != L'-') return false;
  wchar_t* end = nullptr;
  const unsigned long a = std::wcstoul(fileName.c_str() + 17, &end, 10);
  if (!end || *end != L'x') return false;
  const unsigned long b = std::wcstoul(end + 1, &end, 10);
  if (!a || !b || a > 4096 || b > 4096) return false;
  w = static_cast<u32>(a);
  h = static_cast<u32>(b);
  return true;
}

std::size_t LevelWords(std::uint32_t format, std::uint32_t w, std::uint32_t h, std::uint32_t l) {
  const u32 lw = std::max(1u, w >> l), lh = std::max(1u, h >> l);
  return format == kBc7 ? static_cast<std::size_t>((lw + 3) / 4) * ((lh + 3) / 4) * 4 : static_cast<std::size_t>(lw) * lh;
}

std::size_t EdgeWords(std::uint32_t w, std::uint32_t h, std::uint32_t l) {
  const u32 lw = std::max(1u, w >> l), lh = std::max(1u, h >> l);
  return (static_cast<std::size_t>((lw + 3) / 4) + (lh + 3) / 4 + 1) * 4;
}

// ---- Reader ----
Reader::~Reader() { Close(); }

void Reader::Close() {
  if (file_) CloseHandle(file_);
  file_ = nullptr;
  index_.clear();
}

namespace {
bool ReadAt(void* file, u64 offset, void* to, u64 bytes) {
  auto* p = static_cast<char*>(to);
  while (bytes) {
    OVERLAPPED ov{};
    ov.Offset = static_cast<DWORD>(offset);
    ov.OffsetHigh = static_cast<DWORD>(offset >> 32);
    const DWORD want = static_cast<DWORD>(std::min<u64>(bytes, 1u << 30));
    DWORD got = 0;
    if (!ReadFile(file, p, want, &got, &ov) || got == 0) return false;
    p += got;
    offset += got;
    bytes -= got;
  }
  return true;
}
}  // namespace

bool Reader::Open(const fs::path& path) {
  Close();
  HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_FLAG_RANDOM_ACCESS, nullptr);
  if (f == INVALID_HANDLE_VALUE) return false;
  file_ = f;
  LARGE_INTEGER size{};
  GetFileSizeEx(f, &size);
  const u64 fileBytes = static_cast<u64>(size.QuadPart);
  // (layout 1 has no index checksum: every bound is compared so that no sum can wrap around)
  if (fileBytes < sizeof(Header) || !ReadAt(f, 0, &header_, sizeof header_) || std::memcmp(header_.magic, kMagic, 8) != 0 ||
      !((header_.version == kVersion && header_.encoder == kEncoderVersion) ||
        (header_.version == kOldVersion && header_.encoder == kOldEncoderVersion)) ||
      header_.indexOffset < sizeof(Header) || static_cast<u64>(header_.count) * sizeof(IndexEntry) > fileBytes ||
      header_.indexOffset != fileBytes - static_cast<u64>(header_.count) * sizeof(IndexEntry)) {
    Close();
    return false;
  }
  index_.resize(header_.count);
  if (header_.count && !ReadAt(f, header_.indexOffset, index_.data(), static_cast<u64>(header_.count) * sizeof(IndexEntry))) {
    Close();
    return false;
  }
  if (!outdated() && texpack::Hash(reinterpret_cast<const u32*>(index_.data()), static_cast<u32>(index_.size() * sizeof(IndexEntry) / 4), 1) !=
                         header_.reserved[1]) {
    Close();
    return false;
  }
  for (const IndexEntry& e : index_)
    if (e.bytes > header_.indexOffset || e.offset > header_.indexOffset - e.bytes || e.levels == 0 || e.levels > 16 || e.format > kBc7) {
      Close();
      return false;
    }
  return true;
}

const IndexEntry* Reader::Find(std::uint64_t hash) const {
  const auto it = std::lower_bound(index_.begin(), index_.end(), hash, [](const IndexEntry& e, u64 h) { return e.hash < h; });
  return it != index_.end() && it->hash == hash ? &*it : nullptr;
}

bool Reader::Read(const IndexEntry& e, std::vector<std::uint32_t>& words) const {
  if (!file_ || e.bytes % 4) return false;
  words.resize(static_cast<std::size_t>(e.bytes / 4));
  if (!ReadAt(file_, e.offset, words.data(), e.bytes)) return false;
  return texpack::Hash(words.data(), static_cast<u32>(words.size()), 1) == e.checksum;
}

// ---- Load ----
Use Load(const Reader& r, const IndexEntry& e, std::uint32_t w, std::uint32_t h, const std::uint32_t* original, std::uint32_t mipSkip,
         std::unique_ptr<texpack::Image>& out, std::wstring& note) {
  if (e.flags & kRejected) return Use::Rejected;
  if (e.flags & kNoData) return Use::Png;
  // (prepared before kWrapRule2, restored, no transparent texels: that restore was the old wrap rule, which also blended the
  // edges of pictures - the PNG path applies the current rule until the textures are prepared again)
  if ((e.flags & (kChecked | kRestored | kZeroAlpha | kWrapRule2)) == (kChecked | kRestored)) return Use::Png;
  // (cut-out art an earlier wrap rule may have blended: a faint line of the speedometer's right edge at its left)
  if ((e.flags & (kChecked | kRestored | kWrapRule3)) == (kChecked | kRestored) && original &&
      texpack::WrapRuleChanged(original, w, h, (e.flags & kWrapRule2) ? 2 : 1))
    return Use::Png;
  if (!e.scale || e.w != w * e.scale || e.h != h * e.scale) return Use::Png;  // (made for another size: the PNG path explains)
  std::vector<u32> words;
  if (!r.Read(e, words)) {
    note = L"prepared texture damaged (checksum): its PNG is used";
    return Use::Png;
  }
  // Where each level starts; the last one (the texture's own size) checks an unchecked entry against the texture.
  std::size_t at[17] = {};
  for (u32 l = 0; l < e.levels; ++l) at[l + 1] = at[l] + LevelWords(e.format, e.w, e.h, l);
  const bool edges = e.format == kBc7 && (e.flags & kEdgeBlocks);
  std::size_t edgeWords = 0;
  for (u32 l = 0; edges && l < e.levels; ++l) edgeWords += EdgeWords(e.w, e.h, l);
  if (at[e.levels] + edgeWords != words.size()) return Use::Png;
  if (!(e.flags & kChecked) && original) {
    const u32 last = e.levels - 1, lw = std::max(1u, e.w >> last), lh = std::max(1u, e.h >> last);
    texpack::Image own;
    own.w = lw;
    own.h = lh;
    own.scale = 1;
    own.texels.resize(static_cast<std::size_t>(lw) * lh);
    if (lw != w || lh != h) return Use::Png;
    if (e.format == kBc7)
      bc7::DecodeImage(reinterpret_cast<const std::uint8_t*>(words.data() + at[last]), lw, lh, own.texels.data());
    else
      std::memcpy(own.texels.data(), words.data() + at[last], own.texels.size() * 4);
    const texpack::ReplacementCheck c = texpack::CheckReplacement(own, original);
    if (c.alphaDiff > texpack::kAlphaDiffLimit) {
      note = L"prepared texture not used: its alpha differs from the texture's by " + std::to_wstring(static_cast<int>(c.alphaDiff + 0.5)) + L"/128";
      return Use::Rejected;
    }
    if ((e.flags & kZeroAlpha) && c.hiddenShare >= texpack::kHiddenShareMin && c.hiddenColourDiff > texpack::kHiddenColourLimit) return Use::Png;
    if (texpack::WrapBroken(own, original)) return Use::Png;  // (a tiling texture whose copy does not wrap: the PNG path fixes the edges)
  }
  // Mip skip: whole levels off the top; BC7 keeps a top level of whole blocks.
  u32 skip = std::min<u32>(mipSkip, e.levels - 1u);
  while (skip && e.format == kBc7 && (((e.w >> skip) & 3) || ((e.h >> skip) & 3))) --skip;
  auto img = std::make_unique<texpack::Image>();
  img->w = std::max(1u, e.w >> skip);
  img->h = std::max(1u, e.h >> skip);
  img->scale = std::max(1u, static_cast<u32>(e.scale) >> skip);
  img->levels = e.levels - skip;
  img->format = e.format;
  if (edges) {
    std::size_t from = at[e.levels];
    for (u32 l = 0; l < skip; ++l) from += EdgeWords(e.w, e.h, l);
    img->edge.assign(words.begin() + static_cast<std::ptrdiff_t>(from), words.end());
    words.resize(at[e.levels]);
  }
  if (skip) words.erase(words.begin(), words.begin() + static_cast<std::ptrdiff_t>(at[skip]));
  img->texels = std::move(words);
  out = std::move(img);
  return Use::Image;
}

std::uint64_t GeneratedProfile(const fs::path& texRoot) {
  std::FILE* f = _wfopen((texRoot / L"replace" / L"disc" / L"generated.ini").c_str(), L"rb");
  if (!f) return 0;
  char line[256];
  u64 v = 0;
  while (std::fgets(line, sizeof line, f))
    if (std::strncmp(line, "profile=", 8) == 0) {
      v = std::strtoull(line + 8, nullptr, 16);
      break;
    }
  std::fclose(f);
  return v;
}

Status Check(const fs::path& texRoot) {
  Status s;
  const std::vector<Source> sources = ScanReplace(texRoot / L"replace");
  s.sources = static_cast<u32>(sources.size());
  const fs::path file = CachePath(texRoot);
  std::error_code ec;
  s.exists = fs::is_regular_file(file, ec);
  if (!s.exists) return s;
  s.bytes = fs::file_size(file, ec);
  Reader r;
  s.valid = r.Open(file);
  if (!s.valid) return s;
  s.entries = r.header().count;
  s.outdated = r.outdated();
  for (const IndexEntry& e : r.entries())
    for (int i = 0; i < 5; ++i)
      if (e.scale == (1 << i)) ++s.byScale[i];
  for (const Source& src : sources)
    if (const IndexEntry* e = r.Find(src.hash); e && e->stamp == src.stamp) ++s.current;
  s.upToDate = !s.outdated && r.header().fingerprint == Fingerprint(sources) && s.current == s.sources && r.header().reserved[0] == GeneratedProfile(texRoot);
  return s;
}

}  // namespace texcache
