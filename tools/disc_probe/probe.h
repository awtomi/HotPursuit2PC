// hp2-disc-probe core: a read-only look at a disc (ISO or extracted folder) that produces a text report of names, sizes, hashes and
// the 4-byte words the runtime patches replace. The report never contains file contents. Everything here works on an abstract
// DiscSource, so the tests feed synthetic discs.
#pragma once

#include <cstdint>
#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace hp2probe {

inline std::filesystem::path PathFromUtf8(const std::string& s) { return std::filesystem::path(std::u8string(s.begin(), s.end())); }

struct DiscFile {
  std::string path;  // relative, '/' separated
  std::uint64_t size = 0;
};

class DiscSource {
 public:
  virtual ~DiscSource() = default;
  virtual bool List(std::vector<DiscFile>& out) = 0;
  // Reads exactly `out.size()` bytes of a listed file at `offset`; false when out of range or on a read error.
  virtual bool Read(const std::string& path, std::uint64_t offset, std::span<std::uint8_t> out) = 0;
};

// ---- SYSTEM.CNF ----
struct SystemCnf {
  bool ok = false;          // a BOOT2 line was found
  std::string boot2;        // the raw value ("cdrom0:\SLUS_203.62;1")
  std::string bootFile;     // "SLUS_203.62"
  std::string serial;       // "SLUS-20362" (empty when the name is not of the SLxS_nnn.nn form)
  std::string ver, vmode;
};
SystemCnf ParseSystemCnf(std::string_view text);

// ---- ELF (32-bit little endian MIPS, as the PS2 executables) ----
struct ElfSegment {
  std::uint32_t type = 0, offset = 0, vaddr = 0, filesz = 0, memsz = 0, flags = 0;
};
struct ElfInfo {
  bool ok = false;
  std::string error;
  std::uint32_t entry = 0, flags = 0;
  std::uint16_t machine = 0;
  std::vector<ElfSegment> segments;
};
// Bounds-checked: any truncated or inconsistent header gives ok == false and never reads outside `bytes`.
ElfInfo ParseElfHeader(std::span<const std::uint8_t> bytes);
// The 4 (or 2, 1) bytes at a guest address inside a loadable segment's file part, little endian; false when not covered.
bool ReadGuestWord(std::span<const std::uint8_t> elf, const ElfInfo& info, std::uint32_t address, std::uint32_t size, std::uint32_t& value);

// ---- hash-only edition registry ----
struct Profile {
  std::string serial, elfSha256, name, status;
  std::uint64_t elfSize = 0;
};
// TSV: serial, elf_sha256, elf_size, name, status; '#' lines and blank lines ignored; malformed lines are skipped and counted.
std::vector<Profile> ParseProfiles(std::string_view tsv, int* malformed = nullptr);

enum class Verdict { Known, KnownSerialOtherHash, Unknown, Error };
struct Match {
  Verdict verdict = Verdict::Unknown;
  const Profile* profile = nullptr;  // the matching profile (Known) or the one with the same serial
};
Match MatchProfile(const std::vector<Profile>& profiles, std::string_view serial, std::string_view elfSha256, std::uint64_t elfSize);
// 0 known profile fully matches, 3 known serial but different hash, 4 unknown edition, 1 error.
int ExitCode(Verdict v, bool patchWordsAllFound);

// ---- the probe ----
struct Options {
  std::uint64_t hashLimit = 1ull << 30;  // data files larger than this are listed without a hash
  std::size_t listLimit = 300;
};
struct Result {
  int exitCode = 1;
  std::string report;
};
Result Probe(DiscSource& disc, const std::vector<Profile>& profiles, const Options& options = {});

// SHA-256 of a whole listed file, streamed (1 MiB chunks); empty string on a read error.
std::string HashFile(DiscSource& disc, const DiscFile& file);

// ---- sources ----
std::unique_ptr<DiscSource> OpenIso(const std::string& isoPath, std::string& error);
std::unique_ptr<DiscSource> OpenFolder(const std::string& folder, std::string& error);

}  // namespace hp2probe
