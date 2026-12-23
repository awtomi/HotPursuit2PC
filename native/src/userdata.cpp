#include "userdata.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cwchar>
#include <ctime>
#include <system_error>

#include <windows.h>
#include <io.h>

namespace userdata {
namespace {

std::string Narrow(const std::wstring& w) {
  if (w.empty()) return {};
  const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
  std::string s(static_cast<std::size_t>(n), '\0');
  WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), s.data(), n, nullptr, nullptr);
  return s;
}
std::wstring Widen(const std::string& s) {
  if (s.empty()) return {};
  const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
  std::wstring w(static_cast<std::size_t>(n), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
  return w;
}
std::wstring EnvW(const wchar_t* name) {
  const wchar_t* v = _wgetenv(name);
  return v ? v : L"";
}
void Put16(std::vector<std::uint8_t>& b, std::uint32_t v) {
  b.push_back(static_cast<std::uint8_t>(v));
  b.push_back(static_cast<std::uint8_t>(v >> 8));
}
void Put32(std::vector<std::uint8_t>& b, std::uint32_t v) {
  Put16(b, v & 0xFFFF);
  Put16(b, v >> 16);
}
std::uint32_t Get16(const std::uint8_t* p) { return static_cast<std::uint32_t>(p[0] | (p[1] << 8)); }
std::uint32_t Get32(const std::uint8_t* p) { return Get16(p) | (Get16(p + 2) << 16); }

bool HasFiles(const fs::path& dir) {
  std::error_code ec;
  if (!fs::is_directory(dir, ec)) return false;
  for (const auto& e : fs::recursive_directory_iterator(dir, ec))
    if (e.is_regular_file(ec)) return true;
  return false;
}

}  // namespace

// ---- the root ----
fs::path ResolveRoot(const RootInputs& in) {
  if (!in.envDir.empty()) return fs::path(in.envDir);
  if (in.installedFlag && !in.localAppData.empty()) return fs::path(in.localAppData) / L"HotPursuit2PC";
  return in.exeDir;
}

fs::path ExeDir() {
  std::wstring buffer(32768, L'\0');
  buffer.resize(GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size())));
  return fs::path(buffer).parent_path();
}

namespace {
// Read once: the launcher sets HP2_DATA_DIR for the game it starts, which must not change what its own process was told.
const RootInputs& ProcessInputs() {
  static const RootInputs inputs = [] {
    RootInputs in;
    in.envDir = EnvW(L"HP2_DATA_DIR");
    in.exeDir = ExeDir();
    in.localAppData = EnvW(L"LOCALAPPDATA");
    std::error_code ec;
    in.installedFlag = fs::exists(in.exeDir / L"installed.flag", ec);
    return in;
  }();
  return inputs;
}
}  // namespace

const fs::path& Root() {
  static const fs::path root = ResolveRoot(ProcessInputs());
  return root;
}
fs::path Saves() { return Root() / L"saves"; }
fs::path IniPath() { return Root() / L"hp2native.ini"; }
fs::path Textures() {
  const std::wstring t = EnvW(L"HP2_TEX_DIR");
  return t.empty() ? Root() / L"textures" : fs::path(t);
}

// ---- bytes ----
std::uint32_t Crc32(const void* data, std::size_t n, std::uint32_t crc) {
  static const auto table = [] {
    struct T {
      std::uint32_t v[256];
    } t{};
    for (std::uint32_t i = 0; i < 256; ++i) {
      std::uint32_t c = i;
      for (int k = 0; k < 8; ++k) c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
      t.v[i] = c;
    }
    return t;
  }();
  const auto* p = static_cast<const std::uint8_t*>(data);
  crc = ~crc;
  for (std::size_t i = 0; i < n; ++i) crc = table.v[(crc ^ p[i]) & 0xFF] ^ (crc >> 8);
  return ~crc;
}

bool ReadWholeFile(const fs::path& file, std::vector<std::uint8_t>& out) {
  out.clear();
  std::FILE* f = _wfopen(file.c_str(), L"rb");
  if (!f) return false;
  std::uint8_t buf[65536];
  std::size_t n;
  while ((n = std::fread(buf, 1, sizeof buf, f)) > 0) out.insert(out.end(), buf, buf + n);
  const bool ok = !std::ferror(f);
  std::fclose(f);
  return ok;
}

namespace {
bool SameBytes(const fs::path& file, const std::vector<std::uint8_t>& other) {
  std::error_code ec;
  if (!fs::is_regular_file(file, ec) || fs::file_size(file, ec) != other.size()) return false;
  std::vector<std::uint8_t> cur;
  return ReadWholeFile(file, cur) && cur == other;
}
// A scanner (antivirus, indexer) can hold a fresh file or folder for a moment: ACCESS_DENIED / SHARING_VIOLATION is retried briefly.
bool Transient(const std::error_code& ec) { return ec.value() == ERROR_ACCESS_DENIED || ec.value() == ERROR_SHARING_VIOLATION; }
bool Replace(const fs::path& temp, const fs::path& target) {
  for (int attempt = 0; attempt < 40; ++attempt) {
    if (MoveFileExW(temp.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0) return true;
    const DWORD err = GetLastError();
    if (err != ERROR_ACCESS_DENIED && err != ERROR_SHARING_VIOLATION) return false;
    Sleep(25);
  }
  return false;
}
void RenameRetry(const fs::path& from, const fs::path& to, std::error_code& ec) {
  for (int attempt = 0; attempt < 40; ++attempt) {
    fs::rename(from, to, ec);
    if (!ec || !Transient(ec)) return;
    Sleep(25);
  }
}
}  // namespace

bool AtomicWrite(const fs::path& file, const void* data, std::size_t n, bool* changed) {
  if (changed) *changed = false;
  std::error_code ec;
  const auto* p = static_cast<const std::uint8_t*>(data);
  if (SameBytes(file, std::vector<std::uint8_t>(p, p + n))) return true;
  if (!file.parent_path().empty()) fs::create_directories(file.parent_path(), ec);
  fs::path temp = file;
  temp += L".tmp";
  std::FILE* f = _wfopen(temp.c_str(), L"wb");
  if (!f) return false;
  bool ok = n == 0 || std::fwrite(data, 1, n, f) == n;
  ok = ok && std::fflush(f) == 0 && _commit(_fileno(f)) == 0;
  ok = (std::fclose(f) == 0) && ok;
  if (!ok || !Replace(temp, file)) {
    fs::remove(temp, ec);
    return false;
  }
  if (changed) *changed = true;
  return true;
}

bool ReplaceIfChanged(const fs::path& target, const fs::path& temp, bool* changed) {
  if (changed) *changed = false;
  std::error_code ec;
  std::vector<std::uint8_t> now;
  if (!ReadWholeFile(temp, now)) return false;
  if (SameBytes(target, now)) {
    fs::remove(temp, ec);
    return true;
  }
  if (!Replace(temp, target)) return false;
  if (changed) *changed = true;
  return true;
}

// ---- zip ----
bool WriteZip(const fs::path& zip, const std::vector<ZipSource>& files, std::wstring& error) {
  std::error_code ec;
  if (files.size() > 0xFFFF) {
    error = L"Too many files for a zip.";
    return false;
  }
  if (!zip.parent_path().empty()) fs::create_directories(zip.parent_path(), ec);
  fs::path temp = zip;
  temp += L".tmp";
  std::FILE* f = _wfopen(temp.c_str(), L"wb");
  if (!f) {
    error = L"The zip file could not be created.";
    return false;
  }
  std::vector<std::uint8_t> central, head;
  std::uint64_t pos = 0;
  bool ok = true;
  auto fail = [&](const wchar_t* why) {
    error = why;
    ok = false;
  };
  for (const ZipSource& s : files) {
    std::vector<std::uint8_t> data;
    if (!ReadWholeFile(s.file, data)) {
      fail(L"A file could not be read.");
      break;
    }
    if (data.size() > 0x7FFFFFFFull || pos > 0x7FFFFFFFull) {
      fail(L"The files are too big for a zip.");
      break;
    }
    WORD dd = 0, dt = 0;  // DOS time of the file's last change
    {
      WIN32_FILE_ATTRIBUTE_DATA a{};
      FILETIME local{};
      if (GetFileAttributesExW(s.file.c_str(), GetFileExInfoStandard, &a) && FileTimeToLocalFileTime(&a.ftLastWriteTime, &local))
        FileTimeToDosDateTime(&local, &dd, &dt);
      if (dd == 0) dd = static_cast<WORD>((1 << 5) | 1 | (20 << 9));  // 1980-01-01 when unknown
    }
    const std::uint32_t crc = Crc32(data.data(), data.size());
    const auto size = static_cast<std::uint32_t>(data.size());
    head.clear();
    Put32(head, 0x04034B50);
    Put16(head, 20);
    Put16(head, 0x0800);  // flags: UTF-8 names
    Put16(head, 0);       // method 0 = stored
    Put16(head, dt);
    Put16(head, dd);
    Put32(head, crc);
    Put32(head, size);
    Put32(head, size);
    Put16(head, static_cast<std::uint32_t>(s.name.size()));
    Put16(head, 0);
    head.insert(head.end(), s.name.begin(), s.name.end());
    if (std::fwrite(head.data(), 1, head.size(), f) != head.size() || (size && std::fwrite(data.data(), 1, size, f) != size)) {
      fail(L"The zip file could not be written.");
      break;
    }
    Put32(central, 0x02014B50);  // central directory record
    Put16(central, 20);
    Put16(central, 20);
    Put16(central, 0x0800);
    Put16(central, 0);
    Put16(central, dt);
    Put16(central, dd);
    Put32(central, crc);
    Put32(central, size);
    Put32(central, size);
    Put16(central, static_cast<std::uint32_t>(s.name.size()));
    Put16(central, 0);  // extra
    Put16(central, 0);  // comment
    Put16(central, 0);  // disk
    Put16(central, 0);  // internal attributes
    Put32(central, 0);  // external attributes
    Put32(central, static_cast<std::uint32_t>(pos));
    central.insert(central.end(), s.name.begin(), s.name.end());
    pos += head.size() + size;
  }
  if (ok) {
    std::vector<std::uint8_t> end;
    Put32(end, 0x06054B50);
    Put16(end, 0);
    Put16(end, 0);
    Put16(end, static_cast<std::uint32_t>(files.size()));
    Put16(end, static_cast<std::uint32_t>(files.size()));
    Put32(end, static_cast<std::uint32_t>(central.size()));
    Put32(end, static_cast<std::uint32_t>(pos));
    Put16(end, 0);
    if (std::fwrite(central.data(), 1, central.size(), f) != central.size() || std::fwrite(end.data(), 1, end.size(), f) != end.size() ||
        std::fflush(f) != 0 || _commit(_fileno(f)) != 0)
      fail(L"The zip file could not be written.");
  }
  std::fclose(f);
  if (ok && !Replace(temp, zip)) fail(L"The zip file could not be put in place.");
  if (!ok) fs::remove(temp, ec);
  return ok;
}

bool ReadZipDirectory(const fs::path& zip, std::vector<ZipEntry>& out, std::wstring& error) {
  out.clear();
  std::vector<std::uint8_t> b;
  if (!ReadWholeFile(zip, b) || b.size() < 22) {
    error = L"That is not a zip file.";
    return false;
  }
  std::size_t e = b.size() - 22;
  for (;; --e) {  // the end-of-central-directory record (ours has no comment, other tools may add one)
    if (Get32(&b[e]) == 0x06054B50) break;
    if (e == 0 || b.size() - e > 22 + 0xFFFF) {
      error = L"That is not a zip file.";
      return false;
    }
  }
  const std::uint32_t count = Get16(&b[e + 10]), cdSize = Get32(&b[e + 12]), cdOff = Get32(&b[e + 16]);
  if (static_cast<std::uint64_t>(cdOff) + cdSize > b.size()) {
    error = L"The zip file is damaged.";
    return false;
  }
  std::size_t p = cdOff;
  for (std::uint32_t i = 0; i < count; ++i) {
    if (p + 46 > b.size() || Get32(&b[p]) != 0x02014B50) {
      error = L"The zip file is damaged.";
      return false;
    }
    if (Get16(&b[p + 10]) != 0) {
      error = L"Only zip files made by this launcher (stored, not compressed) can be restored.";
      return false;
    }
    ZipEntry z;
    z.crc = Get32(&b[p + 16]);
    z.size = Get32(&b[p + 24]);
    const std::uint32_t nl = Get16(&b[p + 28]), xl = Get16(&b[p + 30]), cl = Get16(&b[p + 32]);
    z.offset = Get32(&b[p + 42]);
    if (p + 46 + nl > b.size()) {
      error = L"The zip file is damaged.";
      return false;
    }
    z.name.assign(reinterpret_cast<const char*>(&b[p + 46]), nl);
    out.push_back(z);
    p += 46 + static_cast<std::size_t>(nl) + xl + cl;
  }
  return true;
}

namespace {
bool SafeName(const std::string& n) {
  if (n.empty() || n[0] == '/' || n[0] == 0x5C || n.find(':') != std::string::npos) return false;
  std::size_t i = 0;
  while (i <= n.size()) {
    std::size_t j = n.find_first_of("/\x5C", i);
    if (j == std::string::npos) j = n.size();
    if (n.compare(i, j - i, "..") == 0) return false;
    i = j + 1;
  }
  return true;
}
}  // namespace

bool ExtractZip(const fs::path& zip, const fs::path& dest, std::wstring& error) {
  std::vector<ZipEntry> dir;
  if (!ReadZipDirectory(zip, dir, error)) return false;
  std::vector<std::uint8_t> b;
  if (!ReadWholeFile(zip, b)) {
    error = L"The zip file could not be read.";
    return false;
  }
  std::error_code ec;
  for (const ZipEntry& z : dir) {  // check everything first: nothing is written from a damaged zip
    if (!SafeName(z.name)) {
      error = L"The zip file holds a path that is not allowed.";
      return false;
    }
    if (static_cast<std::uint64_t>(z.offset) + 30 > b.size() || Get32(&b[z.offset]) != 0x04034B50) {
      error = L"The zip file is damaged.";
      return false;
    }
    const std::size_t data = z.offset + 30 + Get16(&b[z.offset + 26]) + Get16(&b[z.offset + 28]);
    if (data + z.size > b.size() || Crc32(b.data() + data, z.size) != z.crc) {
      error = L"The zip file is damaged (a checksum does not match).";
      return false;
    }
  }
  for (const ZipEntry& z : dir) {
    if (z.name.back() == '/') continue;  // a folder entry
    const std::size_t data = z.offset + 30 + Get16(&b[z.offset + 26]) + Get16(&b[z.offset + 28]);
    const fs::path out = dest / fs::path(Widen(z.name));
    fs::create_directories(out.parent_path(), ec);
    std::FILE* f = _wfopen(out.c_str(), L"wb");
    if (!f || (z.size && std::fwrite(b.data() + data, 1, z.size, f) != z.size)) {
      if (f) std::fclose(f);
      error = L"A file could not be written.";
      return false;
    }
    std::fclose(f);
  }
  return true;
}

// ---- folders and backups ----
std::wstring Stamp() {
  const std::time_t now = std::time(nullptr);
  std::tm t = {};
  localtime_s(&t, &now);
  wchar_t s[32];
  wcsftime(s, 32, L"%Y-%m-%d %H-%M-%S", &t);
  return s;
}

std::vector<fs::path> TreeFiles(const fs::path& dir) {
  std::vector<fs::path> out;
  std::error_code ec;
  for (const auto& e : fs::recursive_directory_iterator(dir, ec))
    if (e.is_regular_file(ec)) out.push_back(fs::relative(e.path(), dir, ec));
  std::sort(out.begin(), out.end());
  return out;
}

bool CopyTreeVerified(const fs::path& src, const fs::path& dst, std::wstring& error) {
  std::error_code ec;
  if (fs::exists(dst, ec)) {
    error = L"The destination already exists.";
    return false;
  }
  fs::path part = dst;
  part += L".part";
  fs::remove_all(part, ec);
  fs::create_directories(part, ec);
  const std::vector<fs::path> files = TreeFiles(src);
  for (const fs::path& rel : files) {
    fs::create_directories((part / rel).parent_path(), ec);
    fs::copy_file(src / rel, part / rel, fs::copy_options::overwrite_existing, ec);
    if (ec) {
      error = Widen(ec.message());
      fs::remove_all(part, ec);
      return false;
    }
  }
  for (const fs::path& rel : files) {  // verify: size and CRC of every copy
    std::vector<std::uint8_t> a, b;
    if (!ReadWholeFile(src / rel, a) || !ReadWholeFile(part / rel, b) || a.size() != b.size() || Crc32(a.data(), a.size()) != Crc32(b.data(), b.size())) {
      error = L"A copy does not match its original: " + rel.wstring();
      fs::remove_all(part, ec);
      return false;
    }
  }
  fs::create_directories(dst.parent_path(), ec);
  RenameRetry(part, dst, ec);
  if (ec) {
    error = Widen(ec.message());
    fs::remove_all(part, ec);
    return false;
  }
  return true;
}

namespace {
// 0 (before restoring), 1 (before saving), -1 not an automatic backup.
int AutomaticKind(const std::wstring& name) {
  std::wstring n = name;
  if (n.size() > 4 && _wcsicmp(n.c_str() + n.size() - 4, L".zip") == 0) n.resize(n.size() - 4);
  int kind = 0;
  for (const std::wstring tag : {std::wstring(kBeforeRestoring), std::wstring(kBeforeSaving)}) {
    if (n.size() > tag.size() && n.compare(n.size() - tag.size(), tag.size(), tag) == 0) return kind;
    ++kind;
  }
  return -1;
}
}  // namespace

bool IsAutomaticBackup(const std::wstring& name) { return AutomaticKind(name) >= 0; }

int RotateAutomatic(const fs::path& backupsDir, int keep) {
  std::error_code ec;
  std::vector<fs::path> autos[2];
  for (const auto& e : fs::directory_iterator(backupsDir, ec))
    if (const int kind = AutomaticKind(e.path().filename().wstring()); kind >= 0) autos[kind].push_back(e.path());
  int removed = 0;
  for (auto& list : autos) {  // a kind that comes every run never pushes out the other
    std::sort(list.begin(), list.end(), [](const fs::path& a, const fs::path& b) { return a.filename() > b.filename(); });  // newest first
    for (std::size_t i = static_cast<std::size_t>(std::max(keep, 0)); i < list.size(); ++i) {
      fs::remove_all(list[i], ec);
      if (!ec) ++removed;
    }
  }
  return removed;
}

// ---- the memory card ----
bool ExportCard(const fs::path& saves, fs::path& zipOut, std::wstring& error) {
  const fs::path card = saves / L"mc0";
  const std::vector<fs::path> files = TreeFiles(card);
  if (files.empty()) {
    error = L"The memory card is empty: nothing to export.";
    return false;
  }
  std::vector<ZipSource> list;
  for (const fs::path& rel : files) {
    std::wstring name = (fs::path(L"mc0") / rel).generic_wstring();
    list.push_back({Narrow(name), card / rel});
  }
  zipOut = saves / L"exports" / (L"HP2-saves-" + Stamp() + L".zip");
  return WriteZip(zipOut, list, error);
}

bool RestoreCard(const fs::path& saves, const fs::path& source, std::wstring& keptAs, std::wstring& error) {
  std::error_code ec;
  keptAs.clear();
  const bool isZip = fs::is_regular_file(source, ec);
  // 1. the new card, complete and checked, next to the old one
  const fs::path incoming = saves / L"restore.part";
  fs::remove_all(incoming, ec);
  if (isZip) {
    if (!ExtractZip(source, incoming, error)) {
      fs::remove_all(incoming, ec);
      return false;
    }
  } else {
    if (!CopyTreeVerified(source / L"mc0", incoming / L"mc0", error)) {
      fs::remove_all(incoming, ec);
      return false;
    }
  }
  if (!HasFiles(incoming / L"mc0")) {
    error = L"That backup does not hold a memory card.";
    fs::remove_all(incoming, ec);
    return false;
  }
  // 2. the current card is kept as an automatic backup
  const fs::path card = saves / L"mc0";
  fs::path kept;
  if (fs::exists(card, ec)) {
    if (HasFiles(card)) {
      const std::wstring stamp = Stamp();
      keptAs = stamp + kBeforeRestoring;
      for (int n = 2; fs::exists(saves / L"backups" / keptAs, ec); ++n) keptAs = stamp + (n < 10 ? L"-0" : L"-") + std::to_wstring(n) + kBeforeRestoring;  // (two in a second)
      kept = saves / L"backups" / keptAs;
      fs::create_directories(kept, ec);
      RenameRetry(card, kept / L"mc0", ec);
      if (ec) {
        error = L"The memory card could not be moved aside: " + Widen(ec.message());
        keptAs.clear();
        fs::remove_all(incoming, ec);
        return false;
      }
    } else {
      fs::remove_all(card, ec);  // no file in it: nothing to keep
    }
  }
  // 3. swap in; on failure the old card comes back
  RenameRetry(incoming / L"mc0", card, ec);
  if (ec) {
    error = L"The restored card could not be put in place: " + Widen(ec.message());
    if (!kept.empty()) {
      std::error_code back;
      RenameRetry(kept / L"mc0", card, back);
      if (!back) fs::remove_all(kept, back);
      keptAs.clear();
    }
    fs::remove_all(incoming, ec);
    return false;
  }
  fs::remove_all(incoming, ec);
  RotateAutomatic(saves / L"backups", kKeepAutomaticBackups);
  return true;
}

// ---- migration ----
namespace {
const wchar_t* const kSettingsFiles[] = {L"hp2native.ini", L"launcher.ini"};
bool CopySettingsIfAbsent(const fs::path& from, const fs::path& to, std::string& log) {  // never overwrites
  std::error_code ec;
  bool copied = false;
  for (const wchar_t* ini : kSettingsFiles) {
    if (!fs::exists(from / ini, ec) || fs::exists(to / ini, ec)) continue;
    fs::create_directories(to, ec);
    fs::copy_file(from / ini, to / ini, ec);
    if (ec) continue;
    copied = true;
    log += std::string("migration: copied ") + Narrow(ini) + "\n";
  }
  return copied;
}
}  // namespace

bool MigrateFirstRun(const fs::path& newRoot, const std::vector<fs::path>& candidates, std::string& log) {
  std::error_code ec;
  if (HasFiles(newRoot / L"saves" / L"mc0")) return false;  // the data root already has its saves
  for (const fs::path& c : candidates) {
    if (c.empty() || fs::equivalent(c, newRoot, ec)) continue;
    const fs::path from = c / L"saves" / L"mc0";
    if (!HasFiles(from)) {
      log += "migration: no saves in " + Narrow(c.wstring()) + "\n";
      continue;
    }
    const fs::path to = newRoot / L"saves" / L"mc0";
    if (fs::exists(to, ec)) fs::remove_all(to, ec);  // only an empty tree can be here (HasFiles said there is no file in it)
    std::wstring error;
    if (!CopyTreeVerified(from, to, error)) {
      log += "migration: copy from " + Narrow(c.wstring()) + " failed: " + Narrow(error) + "\n";
      continue;
    }
    log += "migration: copied " + std::to_string(TreeFiles(to).size()) + " file(s) of saves/mc0 from " + Narrow(c.wstring()) +
           " (verified by size and CRC; the originals are untouched)\n";
    CopySettingsIfAbsent(c, newRoot, log);
    return true;
  }
  bool settings = false;  // a player with an empty card still keeps the settings
  for (const fs::path& c : candidates)
    if (!c.empty() && !fs::equivalent(c, newRoot, ec)) settings |= CopySettingsIfAbsent(c, newRoot, log);
  return settings;
}

namespace {
// Keeps a copy of `file` under a name nothing has yet (.before-import, then .before-import-2, ...), so no earlier one is lost.
bool KeepAside(const fs::path& file, fs::path& kept) {
  std::error_code ec;
  for (int n = 1; n <= 999; ++n) {
    kept = file;
    kept += n == 1 ? std::wstring(L".before-import") : L".before-import-" + std::to_wstring(n);
    if (!fs::exists(kept, ec)) return fs::copy_file(file, kept, ec) && !ec;
  }
  return false;
}
}  // namespace

bool BringData(const fs::path& from, const fs::path& to, std::string& log) {
  std::error_code ec;
  const fs::path card = from / L"saves" / L"mc0", mine = to / L"saves" / L"mc0";
  // Everything that can fail runs before this copy's settings are touched; the files are then replaced, never taken away.
  struct Setting {
    fs::path ini, part, kept;
    bool had = false, replaced = false;
  };
  std::vector<Setting> settings;
  bool cardCopied = false;
  const auto fail = [&](const std::string& why) {
    std::error_code e;
    for (Setting& s : settings) {
      if (s.replaced) {  // put this copy's own file back
        if (!s.had) fs::remove(s.ini, e);
        else if (!fs::copy_file(s.kept, s.part, fs::copy_options::overwrite_existing, e) || !Replace(s.part, s.ini))
          log += "import: " + Narrow(s.ini.filename().wstring()) + " is kept as " + Narrow(s.kept.filename().wstring()) + "\n";
      }
      fs::remove(s.part, e);
    }
    if (cardCopied) fs::remove_all(mine, e);  // the copy just made (the card was empty), so that it can be tried again
    log += "import: " + why + "\n";
    return false;
  };
  for (const wchar_t* ini : kSettingsFiles) {
    if (!fs::exists(from / ini, ec)) continue;
    fs::create_directories(to, ec);
    Setting s;
    s.ini = to / ini;
    s.part = s.ini;
    s.part += L".part";
    settings.push_back(s);
    if (!fs::copy_file(from / ini, s.part, fs::copy_options::overwrite_existing, ec) || ec) return fail(Narrow(ini) + " could not be copied");
  }
  if (HasFiles(card) && !HasFiles(mine)) {
    fs::remove_all(mine, ec);  // only an empty tree can be here
    std::wstring error;
    if (!CopyTreeVerified(card, mine, error)) return fail("copy from " + Narrow(from.wstring()) + " failed: " + Narrow(error));
    cardCopied = true;
    log += "import: copied saves/mc0 from " + Narrow(from.wstring()) + "\n";
  }
  for (Setting& s : settings) {
    s.had = fs::exists(s.ini, ec);
    if (s.had && !KeepAside(s.ini, s.kept)) return fail(Narrow(s.ini.filename().wstring()) + " could not be kept aside");
  }
  for (Setting& s : settings) {
    if (!Replace(s.part, s.ini)) return fail(Narrow(s.ini.filename().wstring()) + " could not be replaced");
    s.replaced = true;
  }
  return true;
}

bool MigrateFirstRun(const RootInputs& in, const std::vector<fs::path>& candidates, std::string& log) {
  if (!in.envDir.empty()) return false;  // a folder named by HP2_DATA_DIR gets nothing from anywhere else
  return MigrateFirstRun(ResolveRoot(in), candidates, log);
}

bool MigrateFirstRun(std::string& log) {
  if (!ProcessInputs().envDir.empty()) return false;  // (not even the registry is read)
  const fs::path& root = Root();
  const fs::path exe = ExeDir();
  std::error_code ec;
  if (fs::equivalent(root, exe, ec)) return false;  // portable: nothing to move
  std::vector<fs::path> cands;
  for (HKEY hive : {HKEY_CURRENT_USER, HKEY_LOCAL_MACHINE}) {  // HKA: the per-user key first, then the machine one
    wchar_t v[MAX_PATH] = {};
    DWORD size = sizeof v;
    if (RegGetValueW(hive, L"Software\\HotPursuit2PC", L"InstallPath", RRF_RT_REG_SZ, nullptr, v, &size) == ERROR_SUCCESS && v[0]) cands.emplace_back(v);
  }
  cands.push_back(exe);
  return MigrateFirstRun(ProcessInputs(), cands, log);
}

}  // namespace userdata
