// texpack_import.h
#include "texpack_import.h"

#include "disk_need.h"
#include "esrgan_import.h"

#include <windows.h>

#include <cctype>
#include <cstdio>
#include <set>

namespace hp2texpack {
namespace {

bool Digits(std::string_view s, unsigned& out) {
  if (s.empty() || s.size() > 4) return false;
  out = 0;
  for (const char c : s) {
    if (c < '0' || c > '9') return false;
    out = out * 10 + static_cast<unsigned>(c - '0');
  }
  return out >= 1 && out <= 4096;
}

std::wstring Widen(std::string_view s) { return std::wstring(s.begin(), s.end()); }  // (texture names are ASCII)

std::wstring Stamp() {
  SYSTEMTIME t{};
  GetLocalTime(&t);
  wchar_t s[32];
  swprintf(s, 32, L"%04u%02u%02u-%02u%02u%02u", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
  return s;
}

}  // namespace

bool ParseName(std::string_view name, unsigned* w, unsigned* h) {
  if (name.size() < 24 || name[16] != '-') return false;
  for (std::size_t i = 0; i < 16; ++i)
    if (!std::isxdigit(static_cast<unsigned char>(name[i]))) return false;
  const std::string_view ext = name.substr(name.size() - 4);
  if (ext[0] != '.' || std::tolower(static_cast<unsigned char>(ext[1])) != 'p' || std::tolower(static_cast<unsigned char>(ext[2])) != 'n' ||
      std::tolower(static_cast<unsigned char>(ext[3])) != 'g')
    return false;
  const std::string_view size = name.substr(17, name.size() - 21);
  const std::size_t x = size.find('x');
  unsigned a = 0, b = 0;
  if (x == std::string_view::npos || !Digits(size.substr(0, x), a) || !Digits(size.substr(x + 1), b)) return false;
  if (w) *w = a;
  if (h) *h = b;
  return true;
}

bool PngMatches(const fs::path& file, unsigned w, unsigned h) {
  std::FILE* f = _wfopen(file.c_str(), L"rb");
  if (!f) return false;
  unsigned char b[24] = {};
  const bool read = std::fread(b, 1, sizeof b, f) == sizeof b;
  std::fclose(f);
  static const unsigned char sig[8] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
  if (!read || std::memcmp(b, sig, 8) != 0 || std::memcmp(b + 12, "IHDR", 4) != 0 || !w || !h) return false;
  const auto be = [&](int at) { return static_cast<unsigned>(b[at]) << 24 | static_cast<unsigned>(b[at + 1]) << 16 | static_cast<unsigned>(b[at + 2]) << 8 | b[at + 3]; };
  const unsigned pw = be(16), ph = be(20), k = pw / w;
  return k >= 1 && k <= 8 && pw == w * k && ph == h * k;
}

Result Import(const Options& o) {
  Result r;
  const auto fail = [&](Status s, std::wstring d = {}) {
    r.status = s;
    r.detail = std::move(d);
    return r;
  };
  const auto running = [&] { return o.gameRunning && o.gameRunning(); };
  const auto cancelled = [&] { return o.cancel && o.cancel->load(); };
  if (running()) return fail(Status::GameRunning);

  std::error_code ec;
  fs::create_directories(o.textures, ec);
  const fs::path staging = o.textures / L".import-staging";  // beside replace\: the game never reads it
  const auto discard = [&] {                                // this run's own unfinished files
    std::error_code e2;
    fs::remove_all(staging, e2);
  };

  // Judged by the zip reader before anything is written: every entry, then (below) the room on the drive.
  std::set<std::string> names;
  std::uint64_t total = 0;
  std::wstring bad;
  Status why = Status::Ok;
  hp2esrgan::Limits limits;
  limits.maxEntries = kMaxEntries;
  limits.maxEntry = kMaxEntry;
  limits.maxTotal = kMaxTotal;
  hp2esrgan::Judge judge;
  judge.entry = [&](std::string& rel, std::uint64_t size) {
    const std::size_t slash = rel.find('/');
    const std::string leaf = slash == std::string::npos ? rel : rel.substr(slash + 1);
    std::string low = leaf;
    for (char& c : low) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (leaf.find('/') != std::string::npos || !ParseName(leaf) || !names.insert(low).second) {
      why = Status::BadName;
      bad = Widen(rel);
      return false;
    }
    total += size;
    rel = leaf;  // (the folder in the zip, if any, is dropped)
    return true;
  };
  judge.accepted = [&] {
    if (names.empty()) return why = Status::Empty, false;
    // the files themselves, then the prepared copy made from them (never larger), and some air
    r.need = total * 2 + kSpareBytes;
    const std::uint64_t free = o.freeBytes != kAskDisk ? o.freeBytes : diskneed::FreeAt(o.textures);
    if (!diskneed::Fits(free, r.need)) return why = Status::NoSpace, false;
    return true;
  };

  unsigned files = 0;
  std::wstring detail;
  const auto progress = [&](double f, const std::wstring& file) {
    if (o.progress) o.progress(f, file);
  };
  const hp2esrgan::Status z = hp2esrgan::ExtractZip(o.zip, staging, o.textures, limits, o.cancel, progress, &files, &detail, &judge);
  if (why != Status::Ok) return fail(why, bad);
  switch (z) {
    case hp2esrgan::Status::Ok: break;
    case hp2esrgan::Status::Cancelled: return fail(Status::Cancelled);
    case hp2esrgan::Status::OpenFailed: return fail(Status::OpenFailed);
    case hp2esrgan::Status::Unsupported: return fail(Status::Unsupported, detail);
    case hp2esrgan::Status::Unsafe: return fail(Status::Unsafe, detail);
    case hp2esrgan::Status::TooBig: return fail(Status::TooBig, detail);
    case hp2esrgan::Status::WriteFailed: return fail(Status::WriteFailed, detail);
    default: return fail(Status::Corrupt, detail);
  }

  for (fs::directory_iterator it(staging, ec), end; !ec && it != end; it.increment(ec)) {
    if (cancelled()) return discard(), fail(Status::Cancelled);
    if (it->is_directory(ec)) continue;  // (an empty folder entry of the zip)
    const std::string leaf = it->path().filename().string();
    unsigned w = 0, h = 0;
    if (!ParseName(leaf, &w, &h) || !PngMatches(it->path(), w, h)) {
      const std::wstring name = it->path().filename().wstring();
      return discard(), fail(Status::BadImage, name);
    }
  }
  if (ec) return discard(), fail(Status::WriteFailed, staging.wstring());
  if (cancelled()) return discard(), fail(Status::Cancelled);
  if (running()) return discard(), fail(Status::GameRunning);

  // The swap: the earlier import aside (moved, never deleted), the new one in; a failure puts the earlier one back.
  const fs::path target = o.textures / L"replace" / kFolder;
  fs::create_directories(target.parent_path(), ec);
  if (ec) return discard(), fail(Status::WriteFailed, target.parent_path().wstring());
  fs::path aside;
  if (fs::exists(target, ec)) {
    const fs::path bin = o.textures / L"_to_delete";
    fs::create_directories(bin, ec);
    const std::wstring base = std::wstring(kFolder) + L"-" + Stamp();
    aside = bin / base;
    for (int n = 2; fs::exists(aside, ec); ++n) aside = bin / (base + L"-" + std::to_wstring(n));
    hp2esrgan::RenameRetry(target, aside, ec);
    if (ec) return discard(), fail(Status::WriteFailed, target.wstring());
  }
  hp2esrgan::RenameRetry(staging, target, ec);
  if (ec) {
    std::error_code back;
    if (!aside.empty()) hp2esrgan::RenameRetry(aside, target, back);
    return discard(), fail(Status::WriteFailed, target.wstring());
  }
  r.files = files;
  r.previous = aside;
  return r;
}

}  // namespace hp2texpack
