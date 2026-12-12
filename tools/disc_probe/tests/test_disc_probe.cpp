// hp2-disc-probe: SYSTEM.CNF and ELF parsing, profile registry, exit codes and the report, on SYNTHETIC discs only.
#include "minitest.h"

#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>

#include "hp2/io.h"
#include "hp2/patch_guard.h"
#include "probe.h"

using namespace hp2probe;
namespace p = hp2::patches;

namespace {
const char kSecret[] = "SECRETPAYLOAD-must-never-appear";

class MemSource final : public DiscSource {
 public:
  std::map<std::string, std::vector<std::uint8_t>> files;
  bool listFails = false;
  bool List(std::vector<DiscFile>& out) override {
    if (listFails) return false;
    for (const auto& [k, v] : files) out.push_back({k, v.size()});
    return true;
  }
  bool Read(const std::string& path, std::uint64_t off, std::span<std::uint8_t> o) override {
    const auto it = files.find(path);
    if (it == files.end() || off > it->second.size() || o.size() > it->second.size() - off) return false;
    if (!o.empty()) std::memcpy(o.data(), it->second.data() + off, o.size());
    return true;
  }
};

void Put32(std::vector<std::uint8_t>& v, std::size_t at, std::uint32_t x) {
  for (int i = 0; i < 4; ++i) v[at + static_cast<std::size_t>(i)] = static_cast<std::uint8_t>(x >> (8 * i));
}
void Put16(std::vector<std::uint8_t>& v, std::size_t at, std::uint32_t x) {
  v[at] = static_cast<std::uint8_t>(x);
  v[at + 1] = static_cast<std::uint8_t>(x >> 8);
}

// A synthetic EE executable: one loadable segment at 0x100000 covering the patch addresses, zero filled, with the original
// words of every patch placed (unless `breakWord` names an address whose word is changed).
std::vector<std::uint8_t> MakeElf(std::uint32_t breakWord = 0) {
  constexpr std::uint32_t base = 0x100000, filesz = 0x231000, off = 0x1000;
  std::vector<std::uint8_t> e(off + filesz, 0);
  e[0] = 0x7F; e[1] = 'E'; e[2] = 'L'; e[3] = 'F'; e[4] = 1; e[5] = 1; e[6] = 1;
  Put16(e, 16, 2); Put16(e, 18, 8);
  Put32(e, 24, 0x100008);  // entry
  Put32(e, 28, 52);        // phoff
  Put16(e, 42, 32); Put16(e, 44, 1);
  Put32(e, 52 + 0, 1); Put32(e, 52 + 4, off); Put32(e, 52 + 8, base); Put32(e, 52 + 12, base);
  Put32(e, 52 + 16, filesz); Put32(e, 52 + 20, filesz + 0x1000); Put32(e, 52 + 24, 7);
  for (const p::PatchWord& w : p::kAllPatchWords) {
    const std::size_t at = off + (w.address - base);
    const std::uint32_t v = w.address == breakWord ? w.original ^ 0x00000100u : w.original;
    for (std::uint32_t i = 0; i < w.size; ++i) e[at + i] = static_cast<std::uint8_t>(v >> (8 * i));
  }
  std::memcpy(e.data() + 0x800, kSecret, sizeof kSecret);  // (inside the file, outside the ELF header table)
  return e;
}

std::vector<std::uint8_t> Bytes(const std::string& s) { return {s.begin(), s.end()}; }

std::vector<Profile> ProfileFor(const std::vector<std::uint8_t>& elf, const std::string& serial = "SLUS-20362", const std::string& status = "supported") {
  Profile pr;
  pr.serial = serial;
  pr.elfSha256 = hp2::Sha256::hex_of(elf);
  pr.elfSize = elf.size();
  pr.name = "synthetic";
  pr.status = status;
  return {pr};
}

MemSource MakeDisc(const std::vector<std::uint8_t>& elf, const std::string& boot = "SLUS_203.62") {
  MemSource d;
  d.files["SYSTEM.CNF"] = Bytes("BOOT2 = cdrom0:\\" + boot + ";1\r\nVER = 1.00\r\nVMODE = NTSC\r\n");
  d.files[boot] = elf;
  d.files["NFSHP2/ZDIR.BIN"] = Bytes(std::string("zdir ") + kSecret);
  d.files["NFSHP2/ZZDATA.BIN"] = Bytes(std::string("zzdata ") + kSecret);
  return d;
}
}  // namespace

TEST(system_cnf_parsing) {
  const SystemCnf c = ParseSystemCnf("BOOT2 = cdrom0:\\SLUS_203.62;1\r\nVER = 1.00\r\nVMODE = NTSC\r\n");
  CHECK(c.ok);
  CHECK_EQ(c.bootFile, std::string("SLUS_203.62"));
  CHECK_EQ(c.serial, std::string("SLUS-20362"));
  CHECK_EQ(c.ver, std::string("1.00"));
  CHECK_EQ(c.vmode, std::string("NTSC"));
  const SystemCnf lf = ParseSystemCnf("boot2=cdrom0:/NFSHP2/SLES_512.34;1\nVER=2.00");  // lower case, LF, a folder
  CHECK(lf.ok);
  CHECK_EQ(lf.bootFile, std::string("SLES_512.34"));
  CHECK_EQ(lf.serial, std::string("SLES-51234"));
  CHECK(!ParseSystemCnf("").ok);
  CHECK(!ParseSystemCnf("VER = 1.00\r\n").ok);
  CHECK(!ParseSystemCnf("BOOT2 = \r\n").ok);
  CHECK(ParseSystemCnf("BOOT2 = cdrom0:\\GAME.ELF;1").serial.empty());
  const SystemCnf ctl = ParseSystemCnf(std::string("BOOT2 = cdrom0:\\A\x01\x02;1\r\n"));  // control bytes never reach the report
  CHECK(ctl.bootFile.find('\x01') == std::string::npos);
  CHECK(ParseSystemCnf("BOOT2 = " + std::string(5000, 'A')).bootFile.size() <= 64);
}

TEST(elf_header_parsing) {
  const std::vector<std::uint8_t> elf = MakeElf();
  const ElfInfo i = ParseElfHeader(elf);
  REQUIRE(i.ok);
  CHECK_EQ(i.entry, 0x100008u);
  CHECK_EQ(i.machine, std::uint16_t(8));
  REQUIRE(i.segments.size() == 1);
  CHECK_EQ(i.segments[0].vaddr, 0x100000u);
  CHECK_EQ(i.segments[0].filesz, 0x231000u);
  CHECK_EQ(i.segments[0].flags, 7u);
  std::uint32_t v = 0;
  CHECK(ReadGuestWord(elf, i, 0x0010E994u, 4, v));
  CHECK_EQ(v, 0x460E1702u);
  CHECK(ReadGuestWord(elf, i, 0x00113E2Cu, 2, v));
  CHECK_EQ(v, 2u);
  CHECK(ReadGuestWord(elf, i, 0x8010E994u, 4, v));  // kseg0 alias
  CHECK(!ReadGuestWord(elf, i, 0x00400000u, 4, v));  // outside the segment
  CHECK(!ReadGuestWord(elf, i, 0x00332000u, 4, v));  // past the segment end
  CHECK(!ReadGuestWord(elf, i, 0x0010E994u, 3, v));  // bad size
}

TEST(truncated_and_malicious_elf_headers_never_read_out_of_bounds) {
  const std::vector<std::uint8_t> full = MakeElf();
  for (std::size_t n = 0; n < 120; ++n) {  // every short prefix, in an exact-size buffer
    std::vector<std::uint8_t> cut(full.begin(), full.begin() + static_cast<std::ptrdiff_t>(n));
    const ElfInfo i = ParseElfHeader(cut);
    if (n < 52 + 32) CHECK(!i.ok);
    std::uint32_t v;
    CHECK(!ReadGuestWord(cut, i, 0x0010E994u, 4, v));
  }
  std::vector<std::uint8_t> bad(full.begin(), full.begin() + 200);
  Put32(bad, 28, 0xFFFFFFF0u);  // phoff far outside
  CHECK(!ParseElfHeader(bad).ok);
  bad.assign(full.begin(), full.begin() + 200);
  Put16(bad, 44, 0xFFFF);  // absurd program header count
  CHECK(!ParseElfHeader(bad).ok);
  bad.assign(full.begin(), full.begin() + 200);
  Put16(bad, 44, 40);  // headers run past the end of the file
  CHECK(!ParseElfHeader(bad).ok);
  bad.assign(full.begin(), full.begin() + 200);
  Put16(bad, 42, 0);  // zero entry size
  CHECK(!ParseElfHeader(bad).ok);
  bad.assign(full.begin(), full.begin() + 200);
  bad[4] = 2;  // 64-bit class
  CHECK(!ParseElfHeader(bad).ok);
  bad.assign(full.begin(), full.begin() + 200);
  bad[0] = 'X';
  CHECK(!ParseElfHeader(bad).ok);
  // a segment whose file range lies outside the file, or wraps around: reads fail instead of going out of bounds
  bad.assign(full.begin(), full.begin() + 200);
  Put32(bad, 52 + 4, 0xFFFFFFF0u);  // offset
  Put32(bad, 52 + 16, 0xFFFFFFFFu);  // filesz
  const ElfInfo wrap = ParseElfHeader(bad);
  REQUIRE(wrap.ok);
  std::uint32_t v;
  CHECK(!ReadGuestWord(bad, wrap, 0x0010E994u, 4, v));
  CHECK(!ReadGuestWord(bad, wrap, 0x00100000u, 4, v));
  CHECK(!ReadGuestWord(bad, wrap, 0xFFFFFFFCu, 4, v));
}

TEST(profile_registry_parse_and_lookup) {
  int bad = 0;
  const std::string sha(64, 'a');
  const auto ps = ParseProfiles("# comment\n\nSLUS-1\t" + sha + "\t100\tName\tsupported\nbroken line\nSLES-2\t" + std::string(63, 'b') + "\t5\tN\tx\nSLES-3\t" + sha + "\tabc\tN\tx\n", &bad);
  REQUIRE(ps.size() == 1);
  CHECK_EQ(bad, 3);
  CHECK_EQ(ps[0].serial, std::string("SLUS-1"));
  CHECK_EQ(ps[0].elfSize, std::uint64_t(100));
  CHECK(MatchProfile(ps, "SLUS-1", sha, 100).verdict == Verdict::Known);
  CHECK(MatchProfile(ps, "SLUS-9", sha, 100).verdict == Verdict::Known);  // the hash decides
  CHECK(MatchProfile(ps, "SLUS-1", std::string(64, 'c'), 100).verdict == Verdict::KnownSerialOtherHash);
  CHECK(MatchProfile(ps, "SLUS-1", sha, 101).verdict == Verdict::KnownSerialOtherHash);  // same hash, other size: not the same file
  CHECK(MatchProfile(ps, "SLES-9", std::string(64, 'c'), 100).verdict == Verdict::Unknown);
  CHECK(MatchProfile(ps, "", "", 0).verdict == Verdict::Unknown);
  CHECK(ParseProfiles("").empty());
}

TEST(embedded_registry_holds_only_the_known_edition) {
  const char text[] =
#include "edition_profiles.inc"
      ;
  const auto ps = ParseProfiles(text);
  REQUIRE(ps.size() == 1);
  CHECK_EQ(ps[0].serial, std::string("SLUS-20362"));
  CHECK_EQ(ps[0].elfSha256, std::string(p::kKnownElfSha256Hex));
  CHECK_EQ(ps[0].elfSize, std::uint64_t(p::kKnownElfSize));
  CHECK_EQ(ps[0].status, std::string("supported"));
}

TEST(exit_code_mapping) {
  CHECK_EQ(ExitCode(Verdict::Known, true), 0);
  CHECK_EQ(ExitCode(Verdict::Known, false), 3);
  CHECK_EQ(ExitCode(Verdict::KnownSerialOtherHash, true), 3);
  CHECK_EQ(ExitCode(Verdict::Unknown, false), 4);
  CHECK_EQ(ExitCode(Verdict::Error, true), 1);
}

TEST(known_disc_matches_fully_and_the_report_has_no_contents) {
  const auto elf = MakeElf();
  MemSource d = MakeDisc(elf);
  const Result r = Probe(d, ProfileFor(elf));
  CHECK_EQ(r.exitCode, 0);
  CHECK(r.report.find("SLUS-20362") != std::string::npos);
  CHECK(r.report.find(hp2::Sha256::hex_of(elf)) != std::string::npos);
  CHECK(r.report.find("hook scan: not implemented") != std::string::npos);
  CHECK(r.report.find("mismatch") == std::string::npos);
  CHECK(r.report.find("NFSHP2/ZDIR.BIN: size") != std::string::npos);
  CHECK(r.report.find("sha256 ") != std::string::npos);
  CHECK(r.report.find(kSecret) == std::string::npos);
  CHECK(r.report.find("SECRETPAYLOAD") == std::string::npos);
}

TEST(patch_word_mismatch_and_other_editions) {
  const auto elf = MakeElf(0x0032F6ECu);  // one patch word differs, the profile is made from this very file
  MemSource d = MakeDisc(elf);
  const Result r = Probe(d, ProfileFor(elf));
  CHECK_EQ(r.exitCode, 3);
  CHECK(r.report.find("mismatch") != std::string::npos);
  CHECK(r.report.find("camera 1.0->0.75") != std::string::npos);

  const auto good = MakeElf();
  MemSource other = MakeDisc(good);
  std::vector<Profile> ps = ProfileFor(good);
  ps[0].elfSha256 = std::string(64, '0');  // same serial, another hash
  CHECK_EQ(Probe(other, ps).exitCode, 3);

  MemSource unknown = MakeDisc(good, "SLES_999.99");
  const Result u = Probe(unknown, ProfileFor(good));
  CHECK_EQ(u.exitCode, 0);  // (a known hash under another serial name is still the known file)
}

TEST(unknown_edition_and_errors) {
  auto elf = MakeElf();
  elf[0x900] = 0x55;  // another executable
  MemSource d = MakeDisc(elf, "SLES_999.99");
  const Result r = Probe(d, ProfileFor(MakeElf()));
  CHECK_EQ(r.exitCode, 4);
  CHECK(r.report.find("unknown edition") != std::string::npos);
  CHECK(r.report.find("can be shared") != std::string::npos);
  CHECK(r.report.find(kSecret) == std::string::npos);

  MemSource noCnf = MakeDisc(elf);
  noCnf.files.erase("SYSTEM.CNF");
  CHECK_EQ(Probe(noCnf, {}).exitCode, 1);
  MemSource noElf = MakeDisc(elf);
  noElf.files.erase("SLES_999.99");
  noElf.files.erase("SLUS_203.62");
  CHECK_EQ(Probe(noElf, {}).exitCode, 1);
  MemSource garbage = MakeDisc(std::vector<std::uint8_t>(100, 0xEE));  // not an ELF: reported, unknown
  CHECK_EQ(Probe(garbage, {}).exitCode, 4);
  MemSource failing;
  failing.listFails = true;
  CHECK_EQ(Probe(failing, {}).exitCode, 1);
}

TEST(listing_cap_and_hash_limit) {
  const auto elf = MakeElf();
  MemSource d = MakeDisc(elf);
  for (int i = 0; i < 400; ++i) d.files["F/" + std::to_string(1000 + i)] = {1, 2, 3};
  Options o;
  o.hashLimit = 8;  // ZZDATA.BIN (about 40 bytes) is over it
  const Result r = Probe(d, ProfileFor(elf), o);
  CHECK(r.report.find("sha256 not computed (over 8 bytes)") != std::string::npos);
  CHECK(r.report.find("... 104 more") != std::string::npos);  // 404 files, 300 listed
}

TEST(iso_and_folder_sources_read_a_tiny_synthetic_image) {
  // one ISO 9660 image, written over the same scratch file in the build tree each run
  std::vector<std::vector<std::uint8_t>> s(24, std::vector<std::uint8_t>(2048, 0));
  const auto put32 = [](std::vector<std::uint8_t>& v, std::size_t at, std::uint32_t x) {
    for (int i = 0; i < 4; ++i) {
      v[at + static_cast<std::size_t>(i)] = static_cast<std::uint8_t>(x >> (8 * i));
      v[at + 7 - static_cast<std::size_t>(i)] = static_cast<std::uint8_t>(x >> (8 * i));
    }
  };
  const auto record = [&](std::vector<std::uint8_t>& sec, std::size_t& pos, const std::string& name, std::uint32_t lba, std::uint32_t size, bool dir, bool special = false, std::uint8_t id = 0) {
    const std::size_t nl = special ? 1 : name.size(), len = (33 + nl + 1) & ~std::size_t(1);
    sec[pos] = static_cast<std::uint8_t>(len);
    put32(sec, pos + 2, lba);
    put32(sec, pos + 10, size);
    sec[pos + 25] = dir ? 2 : 0;
    sec[pos + 32] = static_cast<std::uint8_t>(nl);
    if (special) sec[pos + 33] = id; else std::memcpy(&sec[pos + 33], name.data(), nl);
    pos += len;
  };
  const std::string cnf = "BOOT2 = cdrom0:\\SLUS_203.62;1\r\nVER = 1.00\r\n";
  s[16][0] = 1; std::memcpy(&s[16][1], "CD001", 5); s[16][6] = 1;
  std::size_t pp = 156;
  record(s[16], pp, "", 18, 2048, true, true, 0);
  s[17][0] = 255; std::memcpy(&s[17][1], "CD001", 5);
  std::size_t r = 0;
  record(s[18], r, "", 18, 2048, true, true, 0);
  record(s[18], r, "", 18, 2048, true, true, 1);
  record(s[18], r, "SYSTEM.CNF;1", 19, static_cast<std::uint32_t>(cnf.size()), false);
  record(s[18], r, "SLUS_203.62;1", 20, 300, false);
  std::memcpy(s[19].data(), cnf.data(), cnf.size());
  for (std::size_t i = 0; i < 300; ++i) s[20][i] = static_cast<std::uint8_t>(i * 3 + 1);
  const std::string dir = std::string(HP2_PROBE_SCRATCH) + "/scratch";
  std::filesystem::create_directories(dir);
  const std::string iso = dir + "/probe_test.iso";
  {
    std::ofstream f(iso, std::ios::binary | std::ios::trunc);
    for (const auto& sec : s) f.write(reinterpret_cast<const char*>(sec.data()), 2048);
  }
  std::string error;
  auto src = OpenIso(iso, error);
  REQUIRE(src != nullptr);
  const Result res = Probe(*src, ParseProfiles(""));
  CHECK_EQ(res.exitCode, 4);  // a disc with a non-ELF boot file and no registry: unknown, not an error
  CHECK(res.report.find("serial: SLUS-20362") != std::string::npos);
  CHECK(res.report.find("SLUS_203.62 300") != std::string::npos);
  CHECK(OpenIso(dir + "/no_such_file.iso", error) == nullptr);

  auto folder = OpenFolder(dir, error);  // the scratch folder: lists, refuses ".."
  REQUIRE(folder != nullptr);
  std::vector<DiscFile> files;
  CHECK(folder->List(files));
  CHECK(!files.empty());
  std::uint8_t b[1];
  CHECK(!folder->Read("../x", 0, b));
  CHECK(OpenFolder(iso, error) == nullptr);
}

MINITEST_MAIN()
