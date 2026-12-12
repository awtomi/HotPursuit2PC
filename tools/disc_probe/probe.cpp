#include "probe.h"

#include <algorithm>
#include <cctype>
#include <format>
#include <optional>

#include "hp2/io.h"
#include "hp2/patch_guard.h"

namespace hp2probe {
namespace {

std::string Lower(std::string_view s) {
  std::string r(s);
  for (char& c : r) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return r;
}
std::string_view Trim(std::string_view s) {
  while (!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\r' || s.front() == '\n')) s.remove_prefix(1);
  while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r' || s.back() == '\n')) s.remove_suffix(1);
  return s;
}
// Text that came from the disc, made safe for a report: printable ASCII only, at most `max` characters.
std::string Clean(std::string_view s, std::size_t max = 64) {
  std::string r;
  for (char c : s) {
    if (r.size() >= max) break;
    r.push_back(c >= 32 && c < 127 ? c : '?');
  }
  return r;
}
std::uint32_t U16(std::span<const std::uint8_t> b, std::size_t at) { return static_cast<std::uint32_t>(b[at]) | static_cast<std::uint32_t>(b[at + 1]) << 8; }
std::uint32_t U32(std::span<const std::uint8_t> b, std::size_t at) {
  return static_cast<std::uint32_t>(b[at]) | static_cast<std::uint32_t>(b[at + 1]) << 8 | static_cast<std::uint32_t>(b[at + 2]) << 16 |
         static_cast<std::uint32_t>(b[at + 3]) << 24;
}
const DiscFile* FindFile(const std::vector<DiscFile>& files, std::string_view path) {
  const std::string want = Lower(path);
  for (const DiscFile& f : files)
    if (Lower(f.path) == want) return &f;
  return nullptr;
}
std::string Hex(std::uint32_t v) { return std::format("{:08X}", v); }

}  // namespace

SystemCnf ParseSystemCnf(std::string_view text) {
  SystemCnf r;
  std::size_t pos = 0;
  while (pos < text.size()) {
    std::size_t end = text.find_first_of("\r\n", pos);
    if (end == std::string_view::npos) end = text.size();
    const std::string_view line = text.substr(pos, end - pos);
    pos = end + 1;
    const std::size_t eq = line.find('=');
    if (eq == std::string_view::npos) continue;
    const std::string key = Lower(Trim(line.substr(0, eq)));
    const std::string_view value = Trim(line.substr(eq + 1));
    if (key == "boot2") {
      r.boot2 = Clean(value);
      std::string_view v = value;
      if (const std::size_t colon = v.find(':'); colon != std::string_view::npos) v.remove_prefix(colon + 1);
      while (!v.empty() && (v.front() == '\\' || v.front() == '/')) v.remove_prefix(1);
      if (const std::size_t semi = v.find(';'); semi != std::string_view::npos) v = v.substr(0, semi);
      if (const std::size_t slash = v.find_last_of("\\/"); slash != std::string_view::npos) v.remove_prefix(slash + 1);
      r.bootFile = Clean(Trim(v));
      r.ok = !r.bootFile.empty();
    } else if (key == "ver") {
      r.ver = Clean(value, 16);
    } else if (key == "vmode") {
      r.vmode = Clean(value, 16);
    }
  }
  // "SLUS_203.62" -> "SLUS-20362"
  const std::string& b = r.bootFile;
  const auto digit = [&](std::size_t i) { return std::isdigit(static_cast<unsigned char>(b[i])) != 0; };
  if (b.size() == 11 && std::isupper(static_cast<unsigned char>(b[0])) && std::isupper(static_cast<unsigned char>(b[1])) &&
      std::isupper(static_cast<unsigned char>(b[2])) && std::isupper(static_cast<unsigned char>(b[3])) && b[4] == '_' && digit(5) && digit(6) &&
      digit(7) && b[8] == '.' && digit(9) && digit(10))
    r.serial = b.substr(0, 4) + "-" + b.substr(5, 3) + b.substr(9, 2);
  return r;
}

ElfInfo ParseElfHeader(std::span<const std::uint8_t> b) {
  ElfInfo r;
  if (b.size() < 52) {
    r.error = "too short for an ELF header";
    return r;
  }
  if (b[0] != 0x7F || b[1] != 'E' || b[2] != 'L' || b[3] != 'F') {
    r.error = "not an ELF file";
    return r;
  }
  if (b[4] != 1 || b[5] != 1) {
    r.error = "not a 32-bit little-endian ELF";
    return r;
  }
  r.machine = static_cast<std::uint16_t>(U16(b, 18));
  r.entry = U32(b, 24);
  r.flags = U32(b, 36);
  const std::uint64_t phoff = U32(b, 28);
  const std::uint32_t phentsize = U16(b, 42), phnum = U16(b, 44);
  if (phnum > 64) {
    r.error = "too many program headers";
    return r;
  }
  if (phnum != 0 && phentsize < 32) {
    r.error = "program header entries too small";
    return r;
  }
  if (phoff + static_cast<std::uint64_t>(phnum) * phentsize > b.size()) {
    r.error = "program headers outside the file";
    return r;
  }
  for (std::uint32_t i = 0; i < phnum; ++i) {
    const std::size_t at = static_cast<std::size_t>(phoff) + static_cast<std::size_t>(i) * phentsize;
    ElfSegment s;
    s.type = U32(b, at);
    s.offset = U32(b, at + 4);
    s.vaddr = U32(b, at + 8);
    s.filesz = U32(b, at + 16);
    s.memsz = U32(b, at + 20);
    s.flags = U32(b, at + 24);
    r.segments.push_back(s);
  }
  r.ok = true;
  return r;
}

bool ReadGuestWord(std::span<const std::uint8_t> elf, const ElfInfo& info, std::uint32_t address, std::uint32_t size, std::uint32_t& value) {
  if (!info.ok || (size != 1 && size != 2 && size != 4)) return false;
  const std::uint64_t a = address & 0x1FFFFFFFu;
  for (const ElfSegment& s : info.segments) {
    if (s.type != 1 || s.filesz == 0) continue;
    const std::uint64_t base = s.vaddr & 0x1FFFFFFFu;
    if (a < base || a + size > base + s.filesz) continue;
    const std::uint64_t off = static_cast<std::uint64_t>(s.offset) + (a - base);
    if (off + size > elf.size()) return false;
    std::uint32_t v = 0;
    for (std::uint32_t i = 0; i < size; ++i) v |= static_cast<std::uint32_t>(elf[static_cast<std::size_t>(off) + i]) << (8 * i);
    value = v;
    return true;
  }
  return false;
}

std::vector<Profile> ParseProfiles(std::string_view tsv, int* malformed) {
  std::vector<Profile> out;
  int bad = 0;
  std::size_t pos = 0;
  while (pos < tsv.size()) {
    std::size_t end = tsv.find('\n', pos);
    if (end == std::string_view::npos) end = tsv.size();
    std::string_view line = Trim(tsv.substr(pos, end - pos));
    pos = end + 1;
    if (line.empty() || line.front() == '#') continue;
    std::vector<std::string_view> f;
    for (std::size_t p = 0;;) {
      const std::size_t t = line.find('\t', p);
      if (t == std::string_view::npos) {
        f.push_back(line.substr(p));
        break;
      }
      f.push_back(line.substr(p, t - p));
      p = t + 1;
    }
    Profile pr;
    bool ok = f.size() == 5 && !f[0].empty() && f[1].size() == 64 && !f[3].empty() && !f[4].empty();
    for (char c : f.size() > 1 ? f[1] : std::string_view()) ok = ok && std::isxdigit(static_cast<unsigned char>(c)) != 0;
    if (ok) {
      std::uint64_t size = 0;
      for (char c : f[2]) {
        if (c < '0' || c > '9' || size > (~0ull - 9) / 10) { ok = false; break; }
        size = size * 10 + static_cast<std::uint64_t>(c - '0');
      }
      ok = ok && !f[2].empty();
      pr.elfSize = size;
    }
    if (!ok) {
      ++bad;
      continue;
    }
    pr.serial = std::string(f[0]);
    pr.elfSha256 = Lower(f[1]);
    pr.name = std::string(f[3]);
    pr.status = std::string(f[4]);
    out.push_back(std::move(pr));
  }
  if (malformed) *malformed = bad;
  return out;
}

Match MatchProfile(const std::vector<Profile>& profiles, std::string_view serial, std::string_view elfSha256, std::uint64_t elfSize) {
  Match m;
  const std::string sha = Lower(elfSha256);
  for (const Profile& p : profiles)
    if (!sha.empty() && p.elfSha256 == sha && p.elfSize == elfSize) {
      m.verdict = Verdict::Known;
      m.profile = &p;
      return m;
    }
  for (const Profile& p : profiles)
    if (!serial.empty() && p.serial == serial) {
      m.verdict = Verdict::KnownSerialOtherHash;
      m.profile = &p;
      return m;
    }
  return m;
}

int ExitCode(Verdict v, bool patchWordsAllFound) {
  switch (v) {
    case Verdict::Known: return patchWordsAllFound ? 0 : 3;
    case Verdict::KnownSerialOtherHash: return 3;
    case Verdict::Unknown: return 4;
    case Verdict::Error: break;
  }
  return 1;
}

std::string HashFile(DiscSource& disc, const DiscFile& file) {
  hp2::Sha256 h;
  std::vector<std::uint8_t> buf(1u << 20);
  for (std::uint64_t at = 0; at < file.size;) {
    const std::size_t n = static_cast<std::size_t>(std::min<std::uint64_t>(buf.size(), file.size - at));
    if (!disc.Read(file.path, at, std::span<std::uint8_t>(buf.data(), n))) return {};
    h.update(std::span<const std::uint8_t>(buf.data(), n));
    at += n;
  }
  return hp2::Sha256::hex(h.finish());
}

Result Probe(DiscSource& disc, const std::vector<Profile>& profiles, const Options& options) {
  Result res;
  std::string& r = res.report;
  r += "hp2-disc-probe report (names, sizes, hashes and patch-word checks only; no file contents)\n";
  const auto fail = [&](const std::string& why) {
    r += "ERROR: " + why + "\n";
    res.exitCode = 1;
    return res;
  };
  std::vector<DiscFile> files;
  if (!disc.List(files)) return fail("cannot list the disc");
  std::sort(files.begin(), files.end(), [](const DiscFile& a, const DiscFile& b) { return a.path < b.path; });
  r += std::format("files: {}\n\n", files.size());

  // SYSTEM.CNF
  const DiscFile* cnfFile = FindFile(files, "SYSTEM.CNF");
  if (!cnfFile) return fail("no SYSTEM.CNF (not a PlayStation 2 disc?)");
  std::string cnfText(static_cast<std::size_t>(std::min<std::uint64_t>(cnfFile->size, 4096)), '\0');
  if (!disc.Read(cnfFile->path, 0, std::span<std::uint8_t>(reinterpret_cast<std::uint8_t*>(cnfText.data()), cnfText.size()))) return fail("cannot read SYSTEM.CNF");
  const SystemCnf cnf = ParseSystemCnf(cnfText);
  r += "[SYSTEM.CNF]\n";
  r += std::format("BOOT2: {}\nVER: {}\nVMODE: {}\nserial: {}\n\n", cnf.boot2, cnf.ver, cnf.vmode, cnf.serial.empty() ? "(unrecognised name)" : cnf.serial);
  if (!cnf.ok) return fail("SYSTEM.CNF has no BOOT2 line");

  // boot ELF
  const DiscFile* elfFile = FindFile(files, cnf.bootFile);
  if (!elfFile) return fail("the boot file named by SYSTEM.CNF is not on the disc");
  constexpr std::uint64_t kMaxElf = 64ull << 20;
  r += std::format("[boot ELF] {}\nsize: {}\n", cnf.bootFile, elfFile->size);
  if (elfFile->size > kMaxElf) return fail("the boot file is larger than 64 MiB");
  std::vector<std::uint8_t> elf(static_cast<std::size_t>(elfFile->size));
  if (!disc.Read(elfFile->path, 0, elf)) return fail("cannot read the boot file");
  const std::string elfSha = hp2::Sha256::hex_of(elf);
  r += std::format("sha256: {}\n", elfSha);
  const ElfInfo info = ParseElfHeader(elf);
  if (!info.ok) {
    r += std::format("ELF header: invalid ({})\n", info.error);
  } else {
    r += std::format("ELF header: machine {} entry 0x{} flags 0x{} program headers {}\n", info.machine, Hex(info.entry), Hex(info.flags), info.segments.size());
    for (std::size_t i = 0; i < info.segments.size(); ++i) {
      const ElfSegment& s = info.segments[i];
      r += std::format("  ph{}: type {} vaddr 0x{} offset 0x{} filesz 0x{} memsz 0x{} flags 0x{}\n", i, s.type, Hex(s.vaddr), Hex(s.offset), Hex(s.filesz), Hex(s.memsz), Hex(s.flags));
    }
  }
  r += "\n";

  // big data files
  r += "[data files]\n";
  for (const char* name : {"NFSHP2/ZDIR.BIN", "NFSHP2/ZZDATA.BIN"}) {
    const DiscFile* f = FindFile(files, name);
    if (!f) {
      r += std::format("{}: not found\n", name);
      continue;
    }
    if (f->size <= options.hashLimit) {
      const std::string h = HashFile(disc, *f);
      r += std::format("{}: size {} sha256 {}\n", name, f->size, h.empty() ? "(read error)" : h);
    } else {
      r += std::format("{}: size {} sha256 not computed (over {} bytes)\n", name, f->size, options.hashLimit);
    }
  }
  r += "\n[file list] (sizes only)\n";
  for (std::size_t i = 0; i < files.size() && i < options.listLimit; ++i) r += std::format("{} {}\n", Clean(files[i].path, 200), files[i].size);
  if (files.size() > options.listLimit) r += std::format("... {} more\n", files.size() - options.listLimit);
  r += "\n";

  // registry
  const Match m = MatchProfile(profiles, cnf.serial, elfSha, elfFile->size);
  r += "[edition]\n";
  bool allFound = true;
  Verdict verdict = m.verdict;
  if (m.verdict == Verdict::Known && m.profile->status != "supported") {
    r += std::format("matches profile {} ({}) but its status is '{}': not supported\n", m.profile->serial, m.profile->name, m.profile->status);
    verdict = Verdict::Unknown;
  } else if (m.verdict == Verdict::Known) {
    r += std::format("known edition: {} ({}), status {}\n", m.profile->serial, m.profile->name, m.profile->status);
  } else if (m.verdict == Verdict::KnownSerialOtherHash) {
    r += std::format("known serial {} but a different executable (expected sha256 {}, size {})\n", m.profile->serial, m.profile->elfSha256, m.profile->elfSize);
  } else {
    r += "unknown edition: not in the hash registry\n";
  }
  r += "\n[patch words] (runtime patch addresses against the boot ELF; found = the original word is there)\n";
  if (m.verdict == Verdict::Known && info.ok) {
    for (const hp2::patches::PatchWord& w : hp2::patches::kAllPatchWords) {
      std::uint32_t v = 0;
      if (!ReadGuestWord(elf, info, w.address, w.size, v)) {
        r += std::format("{} @0x{}: not covered by the ELF image\n", w.name, Hex(w.address));
        allFound = false;
      } else if (v == w.original) {
        r += std::format("{} @0x{}: found\n", w.name, Hex(w.address));
      } else {
        r += std::format("{} @0x{}: mismatch (word 0x{})\n", w.name, Hex(w.address), Hex(v));
        allFound = false;
      }
    }
  } else {
    r += "skipped: only checked for a known profile with a readable ELF\n";
    allFound = false;
  }
  r += "hook scan: not implemented\n\n";

  res.exitCode = ExitCode(verdict, allFound);
  switch (res.exitCode) {
    case 0: r += "RESULT: known edition, all runtime patch words found (exit 0)\n"; break;
    case 3: r += "RESULT: known serial or profile but the executable or its patch words differ (exit 3)\n"; break;
    case 4:
      r += "RESULT: unknown edition (exit 4)\n";
      r += "This report contains only names, sizes, hashes and addresses of the disc, never its contents; it can be shared to ask for support of this edition.\n";
      break;
    default: r += "RESULT: error (exit 1)\n"; break;
  }
  return res;
}

}  // namespace hp2probe
