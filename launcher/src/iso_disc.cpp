// Direct ISO 9660 reading for the launcher. See iso_disc.h.
#include "iso_disc.h"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <system_error>

namespace launcher {
namespace {
namespace fs = std::filesystem;

constexpr std::uint32_t kSector = 2048;
constexpr int kMaxDepth = 16;
constexpr std::size_t kMaxEntries = 100000;

std::uint32_t Le32(const unsigned char* p) {
  return static_cast<std::uint32_t>(p[0]) | (static_cast<std::uint32_t>(p[1]) << 8) | (static_cast<std::uint32_t>(p[2]) << 16) |
         (static_cast<std::uint32_t>(p[3]) << 24);
}

std::string Upper(std::string s) {
  for (char& c : s) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
  return s;
}

// "NFSHP2" , "SLUS_203.62;1" -> "SLUS_203.62". Empty: an unusable name.
std::string CleanName(const unsigned char* p, std::size_t n) {
  std::string s(reinterpret_cast<const char*>(p), n);
  if (const auto at = s.find(';'); at != std::string::npos) s.resize(at);
  if (!s.empty() && s.back() == '.') s.pop_back();
  if (s.empty() || s == "." || s == "..") return {};
  for (char c : s)
    if (static_cast<unsigned char>(c) < 0x20 || static_cast<unsigned char>(c) > 0x7E || std::strchr("\\/:*?\"<>|", c)) return {};
  return s;
}

// The boot file named by SYSTEM.CNF: "BOOT2 = cdrom0:\SLUS_203.62;1" -> "SLUS_203.62".
std::string BootCodeOf(const std::vector<unsigned char>& cnf) {
  const std::string text(cnf.begin(), cnf.end());
  const std::string up = Upper(text);
  const auto at = up.find("CDROM0:");
  if (at == std::string::npos) return {};
  std::size_t i = at + 7;
  while (i < text.size() && (text[i] == '\\' || text[i] == '/')) ++i;
  std::string code;
  while (i < text.size() && text[i] != ';' && text[i] > ' ' && code.size() < 32) code += text[i++];
  return code;
}
}  // namespace

bool IsoImage::ReadSector(std::uint64_t lba, unsigned char* out) {
  const std::uint64_t at = lba * sectorSize_ + dataOffset_;
  if (at + kSector > fileSize_) return false;
  in_.clear();
  in_.seekg(static_cast<std::streamoff>(at));
  in_.read(reinterpret_cast<char*>(out), kSector);
  return static_cast<bool>(in_);
}

bool IsoImage::ReadDirectory(const std::string& prefix, std::uint32_t lba, std::uint32_t size, int depth, IsoError& error) {
  if (depth > kMaxDepth || size == 0 || size > (64u << 20)) return error = IsoError::Corrupt, false;
  std::vector<unsigned char> dir((static_cast<std::size_t>(size) + kSector - 1) / kSector * kSector);
  for (std::size_t s = 0; s * kSector < dir.size(); ++s)
    if (!ReadSector(lba + s, dir.data() + s * kSector)) return error = IsoError::Corrupt, false;
  std::size_t pos = 0;
  while (pos < size) {
    const unsigned char len = dir[pos];
    if (len == 0) {  // records do not cross a sector: the rest of this one is padding
      pos = (pos / kSector + 1) * kSector;
      continue;
    }
    if (len < 34 || pos + len > dir.size()) return error = IsoError::Corrupt, false;
    const unsigned char* r = dir.data() + pos;
    const unsigned nameLen = r[32];
    if (33 + nameLen > len) return error = IsoError::Corrupt, false;
    const std::string name = CleanName(r + 33, nameLen);
    const bool special = nameLen == 1 && (r[33] == 0 || r[33] == 1);  // "." and ".."
    pos += len;
    if (special) continue;
    if (name.empty()) return error = IsoError::Corrupt, false;
    IsoEntry e;
    e.path = prefix + name;
    e.dir = (r[25] & 2) != 0;
    e.lba = Le32(r + 2);
    e.size = Le32(r + 10);
    if (r[25] & 0x80) return error = IsoError::Corrupt, false;  // multi-extent files are not used on game discs
    const std::uint64_t end = (e.lba + (e.size + kSector - 1) / kSector) * sectorSize_;
    if (!e.dir && e.size && end > fileSize_) return error = IsoError::Corrupt, false;  // a truncated image
    if (entries_.size() >= kMaxEntries) return error = IsoError::Corrupt, false;
    entries_.push_back(e);
    if (e.dir && !ReadDirectory(e.path + "/", static_cast<std::uint32_t>(e.lba), static_cast<std::uint32_t>(e.size), depth + 1, error))
      return false;
  }
  return true;
}

bool IsoImage::Open(const fs::path& file, IsoError& error) {
  error = IsoError::None;
  entries_.clear();
  bootCode.clear();
  in_.close();
  in_.clear();
  std::error_code ec;
  fileSize_ = fs::file_size(file, ec);
  if (ec) return error = IsoError::Unreadable, false;
  in_.open(file, std::ios::binary);
  if (!in_) return error = IsoError::Unreadable, false;
  static const std::uint32_t kLayouts[][2] = {{2048, 0}, {2352, 16}, {2352, 24}, {2336, 8}};  // sector size, user data offset
  unsigned char pvd[kSector];
  bool found = false;
  for (const auto& l : kLayouts) {
    sectorSize_ = l[0];
    dataOffset_ = l[1];
    if (ReadSector(16, pvd) && pvd[0] == 1 && std::memcmp(pvd + 1, "CD001", 5) == 0 && pvd[6] == 1) {
      found = true;
      break;
    }
  }
  if (!found) return error = IsoError::NotIso, false;
  const unsigned char* root = pvd + 156;
  if (!ReadDirectory("", Le32(root + 2), Le32(root + 10), 0, error)) return false;
  return true;
}

const IsoEntry* IsoImage::Find(const std::string& path) const {
  const std::string want = Upper(path);
  for (const IsoEntry& e : entries_)
    if (Upper(e.path) == want) return &e;
  return nullptr;
}

std::uint64_t IsoImage::TotalBytes() const {
  std::uint64_t n = 0;
  for (const IsoEntry& e : entries_)
    if (!e.dir) n += e.size;
  return n;
}

bool IsoImage::Read(const IsoEntry& e, std::uint64_t from, void* out, std::size_t n) {
  if (from + n > e.size) return false;
  auto* dst = static_cast<unsigned char*>(out);
  if (sectorSize_ == kSector) {  // contiguous: one read
    in_.clear();
    in_.seekg(static_cast<std::streamoff>(e.lba * kSector + from));
    in_.read(reinterpret_cast<char*>(dst), static_cast<std::streamsize>(n));
    return static_cast<bool>(in_);
  }
  unsigned char sector[kSector];
  while (n) {
    const std::uint64_t at = from % kSector;
    const std::size_t take = static_cast<std::size_t>(std::min<std::uint64_t>(n, kSector - at));
    if (!ReadSector(e.lba + from / kSector, sector)) return false;
    std::memcpy(dst, sector + at, take);
    dst += take;
    from += take;
    n -= take;
  }
  return true;
}

bool IsoImage::ReadAll(const IsoEntry& e, std::vector<unsigned char>& out) {
  out.resize(static_cast<std::size_t>(e.size));
  return out.empty() || Read(e, 0, out.data(), out.size());
}

bool IsoImage::OpenDisc(const fs::path& file, const std::string& expectedCode, IsoError& error) {
  if (!Open(file, error)) return false;
  const IsoEntry* cnf = Find("SYSTEM.CNF");
  if (!cnf || cnf->dir || cnf->size > 4096) return error = IsoError::NoSystemCnf, false;
  std::vector<unsigned char> text;
  if (!ReadAll(*cnf, text)) return error = IsoError::Unreadable, false;
  bootCode = BootCodeOf(text);
  if (bootCode.empty()) return error = IsoError::NoSystemCnf, false;
  if (Upper(bootCode) != Upper(expectedCode)) return error = IsoError::OtherRegion, false;
  const IsoEntry* exe = Find(bootCode);
  if (!exe || exe->dir) return error = IsoError::NoExecutable, false;
  return true;
}

IsoError IsoImage::Extract(const fs::path& to, const std::function<bool(std::uint64_t, std::uint64_t)>& progress, std::string& failed) {
  std::error_code ec;
  const std::uint64_t total = TotalBytes();
  fs::create_directories(to, ec);
  // (UTF-8, not to.string(): that throws for a letter the PC's code page does not have)
  if (ec) {
    const std::u8string u = to.u8string();
    return failed.assign(u.begin(), u.end()), IsoError::WriteFailed;
  }
  // Files a stopped run left here are written over, so they count as room.
  std::uint64_t present = 0;
  for (const IsoEntry& e : entries_) {
    std::error_code e2;
    if (e.dir) continue;
    const std::uint64_t size = fs::file_size(to / fs::path(e.path), e2);
    if (!e2) present += size < e.size ? size : e.size;
  }
  const fs::space_info sp = fs::space(to, ec);
  if (!ec && sp.available < total - present) return IsoError::NoSpace;
  std::uint64_t done = 0;
  std::vector<unsigned char> buffer(1 << 20);
  for (const IsoEntry& e : entries_) {
    const fs::path target = to / fs::path(e.path);  // '/' is accepted as a separator
    if (e.dir) {
      fs::create_directories(target, ec);
      if (ec) return failed = e.path, IsoError::WriteFailed;
      continue;
    }
    fs::create_directories(target.parent_path(), ec);
    std::ofstream out(target, std::ios::binary | std::ios::trunc);
    if (!out) return failed = e.path, IsoError::WriteFailed;
    for (std::uint64_t at = 0; at < e.size;) {
      const std::size_t n = static_cast<std::size_t>(std::min<std::uint64_t>(buffer.size(), e.size - at));
      if (!Read(e, at, buffer.data(), n)) return failed = e.path, IsoError::Unreadable;
      out.write(reinterpret_cast<const char*>(buffer.data()), static_cast<std::streamsize>(n));
      if (!out) return failed = e.path, IsoError::WriteFailed;
      at += n;
      done += n;
      if (progress && !progress(done, total)) return IsoError::Cancelled;
    }
  }
  return IsoError::None;
}

}  // namespace launcher
