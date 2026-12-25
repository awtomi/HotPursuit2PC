#include "esrgan_import.h"

#include <windows.h>
#include <bcrypt.h>
#include <shlobj.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cstring>
#include <cwctype>
#include <fstream>
#include <vector>

#include "recycle.h"
#include "storage.h"

namespace hp2esrgan {
namespace {

// SHA-256 of the official realesrgan-ncnn-vulkan-*-windows.zip builds. Deliberately EMPTY: no hash is pinned until it has been
// checked against the project's release page. Every zip is then "unknown build" and the player confirms the import (the hash is
// shown). To pin a release, add its lower-case hex digest here.
constexpr std::array<std::string_view, 0> kOfficialSha256 = {};

// ---- CRC-32 ----
std::uint32_t Crc32(const std::uint8_t* p, std::size_t n, std::uint32_t crc = 0) {
  static const auto table = [] {
    std::array<std::uint32_t, 256> t{};
    for (std::uint32_t i = 0; i < 256; ++i) {
      std::uint32_t c = i;
      for (int k = 0; k < 8; ++k) c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
      t[i] = c;
    }
    return t;
  }();
  crc = ~crc;
  for (std::size_t i = 0; i < n; ++i) crc = table[(crc ^ p[i]) & 0xFF] ^ (crc >> 8);
  return ~crc;
}

// The decompression routine below (up to the end of the inflate code) is an altered version of zlib's puff.c, rewritten in
// C++ for this launcher; it is not the original software. puff's notice:
//
//   Copyright (C) 2002-2013 Mark Adler, all rights reserved
//   version 2.3, 21 Jan 2013
//
//   This software is provided 'as-is', without any express or implied
//   warranty.  In no event will the author be held liable for any damages
//   arising from the use of this software.
//
//   Permission is granted to anyone to use this software for any purpose,
//   including commercial applications, and to alter it and redistribute it
//   freely, subject to the following restrictions:
//
//   1. The origin of this software must not be misrepresented; you must not
//      claim that you wrote the original software. If you use this software
//      in a product, an acknowledgment in the product documentation would be
//      appreciated but is not required.
//   2. Altered source versions must be plainly marked as such, and must not be
//      misrepresented as being the original software.
//   3. This notice may not be removed or altered from any source distribution.
//
//   Mark Adler    madler@alumni.caltech.edu
// ---- inflate (RFC 1951), after zlib's puff.c: bit by bit, small and strict ----
struct Huff {
  std::uint16_t count[16];
  std::uint16_t symbol[320];
};

int Construct(Huff& h, const std::uint8_t* length, int n) {
  for (int i = 0; i < 16; ++i) h.count[i] = 0;
  for (int s = 0; s < n; ++s) ++h.count[length[s]];
  if (h.count[0] == n) return 0;
  int left = 1;
  for (int len = 1; len <= 15; ++len) {
    left <<= 1;
    left -= h.count[len];
    if (left < 0) return left;
  }
  std::uint16_t offs[16];
  offs[1] = 0;
  for (int len = 1; len < 15; ++len) offs[len + 1] = static_cast<std::uint16_t>(offs[len] + h.count[len]);
  for (int s = 0; s < n; ++s)
    if (length[s] != 0) h.symbol[offs[length[s]]++] = static_cast<std::uint16_t>(s);
  return left;
}

class Inflater {
 public:
  Inflater(const std::uint8_t* in, std::size_t n, std::vector<std::uint8_t>& out, std::size_t limit) : in_(in), n_(n), out_(out), limit_(limit) {}

  bool Run() {
    int last;
    do {
      last = static_cast<int>(Bits(1));
      const unsigned type = Bits(2);
      if (bad_) return false;
      bool ok = false;
      if (type == 0) ok = Stored();
      else if (type == 1) ok = Fixed();
      else if (type == 2) ok = Dynamic();
      if (!ok || bad_) return false;
    } while (!last);
    return true;
  }

 private:
  unsigned Bits(int need) {
    while (cnt_ < need) {
      if (pos_ >= n_) {
        bad_ = true;
        return 0;
      }
      buf_ |= static_cast<std::uint32_t>(in_[pos_++]) << cnt_;
      cnt_ += 8;
    }
    const unsigned v = buf_ & ((1u << need) - 1);
    buf_ >>= need;
    cnt_ -= need;
    return v;
  }

  int Decode(const Huff& h) {
    int code = 0, first = 0, index = 0;
    for (int len = 1; len <= 15; ++len) {
      code |= static_cast<int>(Bits(1));
      if (bad_) return -1;
      const int count = h.count[len];
      if (code - count < first) return h.symbol[index + (code - first)];
      index += count;
      first += count;
      first <<= 1;
      code <<= 1;
    }
    return -1;
  }

  bool Stored() {
    buf_ = 0;
    cnt_ = 0;
    if (pos_ + 4 > n_) return false;
    const unsigned len = in_[pos_] | (in_[pos_ + 1] << 8), nlen = in_[pos_ + 2] | (in_[pos_ + 3] << 8);
    pos_ += 4;
    if (len != (~nlen & 0xFFFFu)) return false;
    if (pos_ + len > n_ || out_.size() + len > limit_) return false;
    out_.insert(out_.end(), in_ + pos_, in_ + pos_ + len);
    pos_ += len;
    return true;
  }

  bool Codes(const Huff& lc, const Huff& dc) {
    static const std::uint16_t lens[29] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
    static const std::uint16_t lext[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
    static const std::uint16_t dists[30] = {1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
    static const std::uint16_t dext[30] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};
    for (;;) {
      int sym = Decode(lc);
      if (sym < 0) return false;
      if (sym < 256) {
        if (out_.size() >= limit_) return false;
        out_.push_back(static_cast<std::uint8_t>(sym));
      } else if (sym == 256) {
        return true;
      } else {
        sym -= 257;
        if (sym >= 29) return false;
        const std::size_t len = lens[sym] + Bits(lext[sym]);
        const int ds = Decode(dc);
        if (ds < 0 || ds >= 30) return false;
        const std::size_t dist = dists[ds] + Bits(dext[ds]);
        if (bad_ || dist > out_.size() || out_.size() + len > limit_) return false;
        const std::size_t from = out_.size() - dist;
        for (std::size_t i = 0; i < len; ++i) out_.push_back(out_[from + i]);
      }
    }
  }

  bool Fixed() {
    static Huff lc, dc;
    static const bool built = [] {
      std::uint8_t l[288];
      int s = 0;
      for (; s < 144; ++s) l[s] = 8;
      for (; s < 256; ++s) l[s] = 9;
      for (; s < 280; ++s) l[s] = 7;
      for (; s < 288; ++s) l[s] = 8;
      Construct(lc, l, 288);
      std::uint8_t d[30];
      for (int i = 0; i < 30; ++i) d[i] = 5;
      Construct(dc, d, 30);
      return true;
    }();
    (void)built;
    return Codes(lc, dc);
  }

  bool Dynamic() {
    static const std::uint8_t order[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
    const int nlen = static_cast<int>(Bits(5)) + 257, ndist = static_cast<int>(Bits(5)) + 1, ncode = static_cast<int>(Bits(4)) + 4;
    if (bad_ || nlen > 286 || ndist > 30) return false;
    std::uint8_t lengths[320] = {};
    int index = 0;
    for (; index < ncode; ++index) lengths[order[index]] = static_cast<std::uint8_t>(Bits(3));
    for (; index < 19; ++index) lengths[order[index]] = 0;
    Huff lencode, distcode;
    if (Construct(lencode, lengths, 19) != 0) return false;
    index = 0;
    while (index < nlen + ndist) {
      int sym = Decode(lencode);
      if (sym < 0) return false;
      if (sym < 16) {
        lengths[index++] = static_cast<std::uint8_t>(sym);
      } else {
        int len = 0;
        if (sym == 16) {
          if (index == 0) return false;
          len = lengths[index - 1];
          sym = 3 + static_cast<int>(Bits(2));
        } else if (sym == 17) {
          sym = 3 + static_cast<int>(Bits(3));
        } else {
          sym = 11 + static_cast<int>(Bits(7));
        }
        if (bad_ || index + sym > nlen + ndist) return false;
        while (sym--) lengths[index++] = static_cast<std::uint8_t>(len);
      }
    }
    if (lengths[256] == 0) return false;
    int err = Construct(lencode, lengths, nlen);
    if (err < 0 || (err > 0 && nlen - lencode.count[0] != 1)) return false;
    err = Construct(distcode, lengths + nlen, ndist);
    if (err < 0 || (err > 0 && ndist - distcode.count[0] != 1)) return false;
    return Codes(lencode, distcode);
  }

  const std::uint8_t* in_;
  std::size_t n_, pos_ = 0;
  std::vector<std::uint8_t>& out_;
  std::size_t limit_;
  std::uint32_t buf_ = 0;
  int cnt_ = 0;
  bool bad_ = false;
};

// ---- zip directory ----
struct Entry {
  std::string name;
  std::uint16_t flags = 0, method = 0, madeBy = 0;
  std::uint32_t crc = 0, extAttr = 0;
  std::uint64_t csize = 0, usize = 0, localOff = 0;
  std::string rel;  // normalised safe relative path
  bool dir = false;
};

std::uint16_t U16(const std::vector<std::uint8_t>& b, std::size_t o) { return static_cast<std::uint16_t>(b[o] | (b[o + 1] << 8)); }
std::uint32_t U32(const std::vector<std::uint8_t>& b, std::size_t o) {
  return static_cast<std::uint32_t>(b[o]) | (static_cast<std::uint32_t>(b[o + 1]) << 8) | (static_cast<std::uint32_t>(b[o + 2]) << 16) | (static_cast<std::uint32_t>(b[o + 3]) << 24);
}

std::wstring Widen(const std::string& s, bool utf8, bool* ok = nullptr) {
  if (ok) *ok = true;
  if (s.empty()) return {};
  const UINT cp = utf8 ? CP_UTF8 : 437;
  const DWORD fl = utf8 ? MB_ERR_INVALID_CHARS : 0;
  const int n = MultiByteToWideChar(cp, fl, s.data(), static_cast<int>(s.size()), nullptr, 0);
  if (n <= 0) {
    if (ok) *ok = false;
    return {};
  }
  std::wstring w(static_cast<std::size_t>(n), L'\0');
  MultiByteToWideChar(cp, fl, s.data(), static_cast<int>(s.size()), w.data(), n);
  return w;
}

bool ReadAt(std::ifstream& in, std::uint64_t off, void* dst, std::size_t n) {
  in.clear();
  in.seekg(static_cast<std::streamoff>(off));
  in.read(static_cast<char*>(dst), static_cast<std::streamsize>(n));
  return in.gcount() == static_cast<std::streamsize>(n);
}

bool ReadDirectory(std::ifstream& in, std::uint64_t fileSize, std::vector<Entry>& out, Status& st, std::wstring& detail) {
  const std::uint64_t tailLen = std::min<std::uint64_t>(fileSize, 22 + 65535);
  if (tailLen < 22) return st = Status::Corrupt, false;
  std::vector<std::uint8_t> tail(static_cast<std::size_t>(tailLen));
  if (!ReadAt(in, fileSize - tailLen, tail.data(), tail.size())) return st = Status::OpenFailed, false;
  std::size_t e = std::string::npos;
  for (std::size_t i = tail.size() - 22 + 1; i-- > 0;) {
    if (U32(tail, i) == 0x06054b50u && i + 22 + U16(tail, i + 20) <= tail.size()) {
      e = i;
      break;
    }
  }
  if (e == std::string::npos) return st = Status::Corrupt, false;
  const std::uint32_t count = U16(tail, e + 10), cdSize = U32(tail, e + 12), cdOff = U32(tail, e + 16);
  if (U16(tail, e + 4) != 0 || U16(tail, e + 6) != 0 || U16(tail, e + 8) != count) return st = Status::Unsupported, detail = L"multi-part zip", false;
  if (count == 0xFFFF || cdSize == 0xFFFFFFFFu || cdOff == 0xFFFFFFFFu) return st = Status::Unsupported, detail = L"zip64", false;
  if (static_cast<std::uint64_t>(cdOff) + cdSize > fileSize || cdSize > (16u << 20)) return st = Status::Corrupt, false;
  std::vector<std::uint8_t> cd(cdSize);
  if (cdSize && !ReadAt(in, cdOff, cd.data(), cd.size())) return st = Status::Corrupt, false;
  std::size_t p = 0;
  for (std::uint32_t i = 0; i < count; ++i) {
    if (p + 46 > cd.size() || U32(cd, p) != 0x02014b50u) return st = Status::Corrupt, false;
    Entry en;
    en.madeBy = U16(cd, p + 4);
    en.flags = U16(cd, p + 8);
    en.method = U16(cd, p + 10);
    en.crc = U32(cd, p + 16);
    en.csize = U32(cd, p + 20);
    en.usize = U32(cd, p + 24);
    const std::size_t nl = U16(cd, p + 28), xl = U16(cd, p + 30), cl = U16(cd, p + 32);
    en.extAttr = U32(cd, p + 38);
    en.localOff = U32(cd, p + 42);
    if (p + 46 + nl + xl + cl > cd.size()) return st = Status::Corrupt, false;
    en.name.assign(reinterpret_cast<const char*>(cd.data() + p + 46), nl);
    out.push_back(std::move(en));
    p += 46 + nl + xl + cl;
  }
  return true;
}

bool EqNoCase(const std::string& a, const char* b) {
  const std::size_t n = std::strlen(b);
  if (a.size() != n) return false;
  for (std::size_t i = 0; i < n; ++i)
    if (std::toupper(static_cast<unsigned char>(a[i])) != b[i]) return false;
  return true;
}

bool IsDeviceName(const std::string& comp) {
  std::string stem = comp.substr(0, comp.find('.'));
  while (!stem.empty() && stem.back() == ' ') stem.pop_back();
  for (const char* d : {"CON", "PRN", "AUX", "NUL", "CONIN$", "CONOUT$"})
    if (EqNoCase(stem, d)) return true;
  if (stem.size() == 4 && (EqNoCase(stem.substr(0, 3), "COM") || EqNoCase(stem.substr(0, 3), "LPT")) && stem[3] >= '0' && stem[3] <= '9') return true;
  return false;
}

std::string Hex(const unsigned char* d, std::size_t n) {
  static const char* k = "0123456789abcdef";
  std::string s;
  for (std::size_t i = 0; i < n; ++i) s += k[d[i] >> 4], s += k[d[i] & 15];
  return s;
}

std::wstring Stamp() {
  const auto t = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
  return std::to_wstring(t);
}

// Renaming a folder fails with "access denied" while anything holds a handle on a file inside it, and a virus scanner or the
// search indexer does for a moment after the files were written. A short retry makes that transient state invisible.
void RenameRetry(const fs::path& from, const fs::path& to, std::error_code& ec) {
  for (int attempt = 0; attempt < 40; ++attempt) {
    fs::rename(from, to, ec);
    if (!ec || (ec.value() != ERROR_ACCESS_DENIED && ec.value() != ERROR_SHARING_VIOLATION)) return;
    Sleep(50);
  }
}

void Remove(const fs::path& root, const fs::path& dir) {  // our own staging folder only
  std::error_code ec;
  if (hp2storage::IsInsideRoot(root, dir)) fs::remove_all(dir, ec);
}

}  // namespace

bool Sha256Hex(const fs::path& file, std::string& hex) {
  std::ifstream in(file, std::ios::binary);
  if (!in) return false;
  BCRYPT_ALG_HANDLE alg = nullptr;
  BCRYPT_HASH_HANDLE h = nullptr;
  if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) != 0) return false;
  bool ok = BCryptCreateHash(alg, &h, nullptr, 0, nullptr, 0, 0) == 0;
  std::vector<char> buf(1 << 20);
  while (ok && in) {
    in.read(buf.data(), static_cast<std::streamsize>(buf.size()));
    const std::streamsize n = in.gcount();
    if (n > 0) ok = BCryptHashData(h, reinterpret_cast<PUCHAR>(buf.data()), static_cast<ULONG>(n), 0) == 0;
  }
  unsigned char digest[32] = {};
  ok = ok && in.eof() && BCryptFinishHash(h, digest, sizeof digest, 0) == 0;
  if (h) BCryptDestroyHash(h);
  BCryptCloseAlgorithmProvider(alg, 0);
  if (ok) hex = Hex(digest, sizeof digest);
  return ok;
}

bool IsKnownOfficial(std::string_view sha256Hex) {
  for (const std::string_view k : kOfficialSha256)
    if (k == sha256Hex) return true;
  return false;
}

bool IsSafeEntryName(std::string_view name, std::string* relative) {
  if (name.empty() || name.front() == '/' || name.front() == '\\') return false;
  std::string norm(name);
  for (char& c : norm) {
    const unsigned char u = static_cast<unsigned char>(c);
    if (u < 0x20 || std::strchr(":*?\"<>|", c)) return false;  // control, drive letters / ADS, wildcards
    if (c == '\\') c = '/';
  }
  std::string rel;
  std::size_t pos = 0;
  while (pos <= norm.size()) {
    const std::size_t next = norm.find('/', pos);
    const std::string comp = norm.substr(pos, next == std::string::npos ? std::string::npos : next - pos);
    const bool lastComp = next == std::string::npos;
    if (comp.empty()) {
      if (!lastComp) return false;  // "a//b"
    } else if (comp == ".") {
      // skipped
    } else {
      if (comp == ".." || comp.back() == '.' || comp.back() == ' ' || IsDeviceName(comp)) return false;
      if (!rel.empty()) rel += '/';
      rel += comp;
    }
    if (lastComp) break;
    pos = next + 1;
  }
  if (rel.empty()) return false;
  if (relative) *relative = rel;
  return true;
}

bool ValidateInstall(const fs::path& dir, std::wstring* missing) {
  std::error_code ec;
  const fs::path items[] = {fs::path(L"realesrgan-ncnn-vulkan.exe"), fs::path(L"models") / L"realesrgan-x4plus.param", fs::path(L"models") / L"realesrgan-x4plus.bin"};
  for (const fs::path& it : items) {
    const fs::path f = dir / it;
    if (!fs::is_regular_file(f, ec) || fs::file_size(f, ec) == 0) {
      if (missing) *missing = it.wstring();
      return false;
    }
  }
  return true;
}

bool IsRarPath(const fs::path& p) {
  std::wstring e = p.extension().wstring();
  for (wchar_t& c : e) c = static_cast<wchar_t>(std::towlower(c));
  return e == L".rar";
}

namespace {
// Runs `exe` with `args` (already quoted), hidden, in `cwd`; waits up to timeoutMs, polling `cancel`. Exit code in `code`.
// A child that outlives the cap or the cancel is terminated: it is our own process.
enum class Wait { Exited, TimedOut, Cancelled, StartFailed };
Wait RunHidden(const fs::path& exe, const std::wstring& args, const fs::path& cwd, DWORD timeoutMs, std::atomic<bool>* cancel, DWORD& code) {
  std::wstring cmd = L"\"" + exe.wstring() + L"\" " + args;
  STARTUPINFOW si{};
  si.cb = sizeof si;
  si.dwFlags = STARTF_USESHOWWINDOW;
  si.wShowWindow = SW_HIDE;
  PROCESS_INFORMATION pi{};
  if (!CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, cwd.empty() ? nullptr : cwd.c_str(), &si, &pi))
    return Wait::StartFailed;
  Wait w = Wait::TimedOut;
  const ULONGLONG t0 = GetTickCount64();
  for (;;) {
    const DWORD r = WaitForSingleObject(pi.hProcess, 100);
    if (r == WAIT_OBJECT_0) {
      w = Wait::Exited;
      break;
    }
    if (cancel && cancel->load()) {
      w = Wait::Cancelled;
      break;
    }
    if (GetTickCount64() - t0 >= timeoutMs) break;
  }
  code = 0;
  if (w == Wait::Exited) GetExitCodeProcess(pi.hProcess, &code);
  else if (TerminateProcess(pi.hProcess, 1)) WaitForSingleObject(pi.hProcess, 3000);  // (let it really end: it may hold files of the staging folder)
  CloseHandle(pi.hThread);
  CloseHandle(pi.hProcess);
  return w;
}

std::string Utf8(const std::wstring& w) {
  if (w.empty()) return {};
  const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
  std::string s(static_cast<std::size_t>(std::max(n, 0)), '\0');
  if (n > 0) WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), s.data(), n, nullptr, nullptr);
  return s;
}
}  // namespace

bool SystemTarExtract(const fs::path& archive, const fs::path& dest, std::atomic<bool>* cancel, std::wstring& err) {
  wchar_t sys[MAX_PATH] = {};
  const UINT n = GetSystemDirectoryW(sys, MAX_PATH);
  if (n == 0 || n >= MAX_PATH) {
    err = L"tar.exe";
    return false;
  }
  const fs::path tar = fs::path(sys) / L"tar.exe";  // absolute System32 path: no PATH lookup
  std::error_code ec;
  if (!fs::is_regular_file(tar, ec)) {
    err = L"tar.exe not found";
    return false;
  }
  DWORD code = 0;
  // (absolute paths: the child runs with `dest` as its working folder, so a relative archive path would resolve there)
  const fs::path absArchive = fs::absolute(archive, ec), absDest = fs::absolute(dest, ec);
  const Wait w = RunHidden(tar, L"-xf \"" + absArchive.wstring() + L"\" -C \"" + absDest.wstring() + L"\"", absDest, 5 * 60 * 1000, cancel, code);
  if (w == Wait::Exited && code == 0) return true;
  err = w == Wait::TimedOut ? L"tar.exe timed out" : w == Wait::StartFailed ? L"tar.exe could not start" : w == Wait::Cancelled ? L"" : L"tar.exe cannot read this archive";
  return false;
}

bool RunHelp(const fs::path& dir) {
  DWORD code = 0;
  if (RunHidden(dir / L"realesrgan-ncnn-vulkan.exe", L"-h", dir, 15000, nullptr, code) != Wait::Exited) return false;
  return code < 0xC0000000u;  // (the tool exits non-zero after printing usage; only a crash / missing DLL status counts as failure)
}

Status ValidateStagedTree(const fs::path& dir, const Limits& limits, unsigned* files, std::wstring* detail) {
  auto bad = [&](Status s, const fs::path& rel) {
    if (detail) *detail = rel.wstring();
    return s;
  };
  std::error_code ec;
  unsigned count = 0, entries = 0;
  std::uint64_t total = 0;
  for (fs::recursive_directory_iterator it(dir, fs::directory_options::none, ec), end; !ec && it != end; it.increment(ec)) {
    const fs::path rel = it->path().lexically_relative(dir);
    const DWORD attr = GetFileAttributesW(it->path().c_str());
    if (attr == INVALID_FILE_ATTRIBUTES || (attr & FILE_ATTRIBUTE_REPARSE_POINT) || it->is_symlink(ec)) return bad(Status::Unsafe, rel);
    if (!IsSafeEntryName(Utf8(rel.generic_wstring()))) return bad(Status::Unsafe, rel);
    if (++entries > limits.maxEntries) return bad(Status::TooBig, L"entries");
    if (it->is_directory(ec)) continue;
    if (!it->is_regular_file(ec)) return bad(Status::Unsafe, rel);
    const std::uint64_t sz = it->file_size(ec);
    if (ec || sz > limits.maxEntry) return bad(Status::TooBig, rel);
    total += sz;
    if (total > limits.maxTotal) return bad(Status::TooBig, L"total size");
    ++count;
  }
  if (ec) return bad(Status::Unsafe, L"(unreadable folder)");
  if (files) *files = count;
  return Status::Ok;
}

fs::path DownloadsFolder() {
  PWSTR p = nullptr;
  fs::path out;
  if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Downloads, 0, nullptr, &p)) && p) out = p;
  CoTaskMemFree(p);
  return out;
}

bool RecycleArchive(const fs::path& archive) {
  std::error_code ec;
  if (archive.empty() || !archive.is_absolute() || !archive.has_filename()) return false;
  const fs::path ext = archive.extension();
  if (_wcsicmp(ext.c_str(), L".zip") != 0 && _wcsicmp(ext.c_str(), L".rar") != 0) return false;
  if (!fs::is_regular_file(archive, ec) || fs::is_symlink(archive, ec)) return false;
  const DWORD attr = GetFileAttributesW(archive.c_str());
  if (attr == INVALID_FILE_ATTRIBUTES || (attr & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY))) return false;
  // The Recycle guard wants a root: its own folder, so exactly this one file can be named (nothing else is passed).
  const hp2recycle::Result rr = hp2recycle::Recycle(archive.parent_path(), {archive}, false);
  return rr.status == hp2recycle::Status::Ok;
}

// Reads `zip` (stored + deflate), judges every entry first (names, links, encryption, size caps), then extracts into `staging` (created
// here after the judging, removed again on any failure). Shared by Import and the model import (upscale_models.cpp).
Status ExtractZip(const fs::path& zip, const fs::path& staging, const fs::path& root, const Limits& limits, std::atomic<bool>* cancel,
                  const std::function<void(double, const std::wstring&)>& progress, unsigned* files, std::wstring* detailOut) {
  const auto cancelled = [&] { return cancel && cancel->load(); };
  const auto report = [&](double f, const std::wstring& w) {
    if (progress) progress(f, w);
  };
  const auto fail = [&](Status s, std::wstring d = {}) {
    if (detailOut) *detailOut = std::move(d);
    return s;
  };
  std::error_code ec;
  const std::uint64_t zipSize = fs::file_size(zip, ec);
  if (ec) return fail(Status::OpenFailed);
  std::ifstream in(zip, std::ios::binary);
  if (!in) return fail(Status::OpenFailed);
  std::vector<Entry> entries;
  Status st = Status::Ok;
  std::wstring detail;
  if (!ReadDirectory(in, zipSize, entries, st, detail)) return fail(st, detail);

  // Pass 1: every entry judged before anything is written.
  if (entries.size() > limits.maxEntries) return fail(Status::TooBig, L"entries");
  std::uint64_t total = 0;
  for (Entry& e : entries) {
    const std::wstring shown = Widen(e.name, (e.flags & 0x800) != 0);
    bool okName = true;
    if (e.flags & 0x800) Widen(e.name, true, &okName);
    if (!okName || !IsSafeEntryName(e.name, &e.rel)) return fail(Status::Unsafe, shown.empty() ? Widen(e.name, false) : shown);
    e.dir = e.name.back() == '/' || e.name.back() == '\\';
    if ((e.madeBy >> 8) == 3 && ((e.extAttr >> 16) & 0170000) == 0120000) return fail(Status::Unsafe, shown);  // a symlink
    if (e.flags & 1) return fail(Status::Unsupported, shown);
    if (e.method != 0 && e.method != 8) return fail(Status::Unsupported, shown);
    if (e.dir) continue;
    if (e.usize > limits.maxEntry || e.csize > limits.maxEntry) return fail(Status::TooBig, shown);
    if (e.usize > limits.ratioFloor && e.usize / std::max<std::uint64_t>(e.csize, 1) > limits.maxRatio) return fail(Status::TooBig, shown);
    if (e.method == 0 && e.csize != e.usize) return fail(Status::Corrupt, shown);
    total += e.usize;
    if (total > limits.maxTotal) return fail(Status::TooBig, L"total size");
  }

  // Pass 2: extract into the staging folder.
  fs::create_directories(staging.parent_path(), ec);
  if (ec) return fail(Status::WriteFailed, staging.parent_path().wstring());
  Remove(root, staging);
  fs::create_directories(staging, ec);
  if (ec) return fail(Status::WriteFailed, staging.wstring());
  const auto bail = [&](Status s, std::wstring d = {}) {
    in.close();
    Remove(root, staging);
    return fail(s, std::move(d));
  };

  std::uint64_t done = 0;
  std::vector<std::uint8_t> comp, data;
  for (const Entry& e : entries) {
    if (cancelled()) return bail(Status::Cancelled);
    const std::wstring shown = Widen(e.rel, (e.flags & 0x800) != 0);
    const fs::path out = staging / fs::path(shown);
    if (!hp2storage::IsInsideRoot(staging, out)) return bail(Status::Unsafe, shown);
    if (e.dir) {
      fs::create_directories(out, ec);
      if (ec) return bail(Status::WriteFailed, shown);
      continue;
    }
    report(0.05 + 0.9 * static_cast<double>(done) / static_cast<double>(std::max<std::uint64_t>(total, 1)), shown);
    std::uint8_t lh[30];
    if (e.localOff + 30 > zipSize || !ReadAt(in, e.localOff, lh, sizeof lh)) return bail(Status::Corrupt, shown);
    if (lh[0] != 'P' || lh[1] != 'K' || lh[2] != 3 || lh[3] != 4) return bail(Status::Corrupt, shown);
    const std::uint64_t dataOff = e.localOff + 30 + (lh[26] | (lh[27] << 8)) + (lh[28] | (lh[29] << 8));
    if (dataOff + e.csize > zipSize) return bail(Status::Corrupt, shown);  // truncated
    comp.resize(static_cast<std::size_t>(e.csize));
    if (e.csize && !ReadAt(in, dataOff, comp.data(), comp.size())) return bail(Status::Corrupt, shown);
    data.clear();
    if (e.method == 0) {
      data = comp;
    } else {
      data.reserve(static_cast<std::size_t>(e.usize));
      Inflater inf(comp.data(), comp.size(), data, static_cast<std::size_t>(e.usize));
      if (!inf.Run()) return bail(Status::Corrupt, shown);
    }
    if (data.size() != e.usize || Crc32(data.data(), data.size()) != e.crc) return bail(Status::Corrupt, shown);
    fs::create_directories(out.parent_path(), ec);
    if (ec) return bail(Status::WriteFailed, shown);
    {
      std::ofstream f(out, std::ios::binary | std::ios::trunc);
      if (!f) return bail(Status::WriteFailed, shown);
      f.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
      f.flush();
      if (!f) return bail(Status::WriteFailed, shown);
    }
    if (fs::file_size(out, ec) != e.usize || ec) return bail(Status::WriteFailed, shown);  // size on disk vs the archive
    done += e.usize;
    if (files) ++*files;
  }
  in.close();
  return fail(Status::Ok);
}

Result Import(const Options& o) {
  Result r;
  auto fail = [&](Status s, std::wstring d = {}) {
    r.status = s;
    r.detail = std::move(d);
    return r;
  };
  auto cancelled = [&] { return o.cancel && o.cancel->load(); };
  auto report = [&](double f, const std::wstring& w) {
    if (o.progress) o.progress(f, w);
  };

  if (!hp2storage::IsInsideRoot(o.root, o.installDir) || o.installDir.filename().empty()) return fail(Status::WriteFailed, L"install folder");
  std::error_code ec;
  if (!fs::is_regular_file(o.zip, ec)) return fail(Status::OpenFailed);
  report(0.0, L"Hashing");
  if (!Sha256Hex(o.zip, r.sha256)) return fail(Status::OpenFailed);
  r.official = IsKnownOfficial(r.sha256);
  if (cancelled()) return fail(Status::Cancelled);

  const bool rar = IsRarPath(o.zip);  // .rar: tar.exe extracts into the staging folder; the zip reader is skipped
  r.viaTar = rar;
  const fs::path parent = o.installDir.parent_path();
  const fs::path staging = parent / (L".realesrgan-import-" + std::to_wstring(GetCurrentProcessId()) + L"-" + Stamp());
  auto bail = [&](Status s, std::wstring d = {}) {
    Remove(o.root, staging);
    return fail(s, std::move(d));
  };
  if (!rar) {
    std::wstring zipDetail;
    const Status zs = ExtractZip(o.zip, staging, o.root, o.limits, o.cancel, o.progress, &r.files, &zipDetail);
    if (zs != Status::Ok) return fail(zs, zipDetail);
  } else {
    fs::create_directories(parent, ec);
    if (ec) return fail(Status::WriteFailed, parent.wstring());
    Remove(o.root, staging);
    fs::create_directories(staging, ec);
    if (ec) return fail(Status::WriteFailed, staging.wstring());
    std::wstring err;
    const RarExtractFn extract = o.extractRar ? o.extractRar : RarExtractFn(SystemTarExtract);
    report(0.05, L"Extracting");
    if (!extract(o.zip, staging, o.cancel, err)) return bail(cancelled() ? Status::Cancelled : Status::Unsupported, err.empty() ? L"tar.exe" : err);
    if (cancelled()) return bail(Status::Cancelled);
    std::wstring bad;
    const Status vs = ValidateStagedTree(staging, o.limits, &r.files, &bad);
    if (vs != Status::Ok) return bail(vs, bad);
  }

  // Validate: the build is at the top of the zip or inside one folder.
  fs::path payload = staging;
  std::wstring missing;
  if (!ValidateInstall(payload, &missing)) {
    std::vector<fs::path> subs;
    for (const auto& d : fs::directory_iterator(staging, ec))
      if (d.is_directory(ec)) subs.push_back(d.path());
    std::size_t files = 0;
    for (const auto& d : fs::directory_iterator(staging, ec)) files += d.is_directory(ec) ? 0 : 1;
    if (subs.size() == 1 && files == 0) {
      std::wstring m2;
      if (ValidateInstall(subs[0], &m2)) payload = subs[0];
      else missing = m2;
    }
  }
  if (payload == staging && !ValidateInstall(payload, nullptr)) return bail(Status::Incomplete, missing);
  if (o.runQuickCheck) {  // the tool must at least start (-h); failing is a warning only
    const QuickRunFn run = o.quickRun ? o.quickRun : QuickRunFn(RunHelp);
    report(0.96, L"Checking");
    r.quickRunWarning = !run(payload);
  }
  report(0.97, L"Installing");

  // Swap: previous install renamed aside, staged build renamed in; any failure puts the previous one back.
  fs::path old = parent / (o.installDir.filename().wstring() + L".old-" + Stamp());
  for (int k = 2; fs::exists(old, ec); ++k) old = parent / (o.installDir.filename().wstring() + L".old-" + Stamp() + L"-" + std::to_wstring(k));
  const bool hadPrevious = fs::exists(o.installDir, ec);
  if (hadPrevious) {
    RenameRetry(o.installDir, old, ec);
    if (ec) return bail(Status::WriteFailed, L"previous install in use");
  }
  std::error_code ren;
  if (o.testFailSwap) ren = std::make_error_code(std::errc::permission_denied);
  else RenameRetry(payload, o.installDir, ren);
  if (ren) {
    if (hadPrevious) RenameRetry(old, o.installDir, ec);
    return bail(Status::WriteFailed, L"swap");
  }
  Remove(o.root, staging);  // what is left of the staging folder (the wrapper folder, if any)
  if (hadPrevious) {
    if (!o.keepPrevious) {
      const hp2recycle::Result rr = hp2recycle::Recycle(o.root, {old});
      r.previousRecycled = rr.status == hp2recycle::Status::Ok;
    }
    if (!r.previousRecycled) r.backup = old;  // no Recycle Bin, a failure or keepPrevious: the previous install stays recoverable
  }
  if (o.recycleArchive) r.archiveRecycled = RecycleArchive(o.zip);
  report(1.0, L"Done");
  r.status = Status::Ok;
  return r;
}

}  // namespace hp2esrgan
