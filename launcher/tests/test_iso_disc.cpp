// The launcher's direct ISO 9660 reader: validation of the disc and extraction, on a tiny synthetic image built here
// (never the real game).
#include "minitest.h"
#include "testkit.h"
#include "iso_disc.h"

#include <cstring>

using namespace launcher;
namespace fs = std::filesystem;

namespace {
void Put32(std::vector<unsigned char>& v, std::size_t at, std::uint32_t x) {  // both-endian field (8 bytes)
  for (int i = 0; i < 4; ++i) {
    v[at + i] = static_cast<unsigned char>(x >> (8 * i));
    v[at + 7 - i] = static_cast<unsigned char>(x >> (8 * i));
  }
}
void Record(std::vector<unsigned char>& sec, std::size_t& pos, const std::string& name, std::uint32_t lba, std::uint32_t size, bool dir,
            bool special = false, unsigned char special_id = 0) {
  const std::size_t nameLen = special ? 1 : name.size();
  const std::size_t len = (33 + nameLen + 1) & ~std::size_t(1);
  sec[pos] = static_cast<unsigned char>(len);
  Put32(sec, pos + 2, lba);
  Put32(sec, pos + 10, size);
  sec[pos + 25] = dir ? 2 : 0;
  sec[pos + 32] = static_cast<unsigned char>(nameLen);
  if (special) sec[pos + 33] = special_id;
  else std::memcpy(&sec[pos + 33], name.data(), nameLen);
  pos += len;
}

// sector size 2048 (plain) or 2352 (raw, 16-byte header). `bootCode` goes into SYSTEM.CNF; `truncate` cuts the image short.
std::vector<unsigned char> MakeIso(const std::string& bootCode, bool raw, bool withExe = true, std::size_t truncateSectors = 0) {
  const std::string cnf = "BOOT2 = cdrom0:\\" + bootCode + ";1\r\nVER = 1.00\r\n";
  std::vector<std::vector<unsigned char>> s(25, std::vector<unsigned char>(2048, 0));
  auto& pvd = s[16];
  pvd[0] = 1;
  std::memcpy(&pvd[1], "CD001", 5);
  pvd[6] = 1;
  std::size_t p = 156;
  Record(pvd, p, "", 18, 2048, true, true, 0);
  s[17][0] = 255;
  std::memcpy(&s[17][1], "CD001", 5);
  std::size_t r = 0;
  Record(s[18], r, "", 18, 2048, true, true, 0);
  Record(s[18], r, "", 18, 2048, true, true, 1);
  Record(s[18], r, "NFSHP2", 19, 2048, true);
  Record(s[18], r, "SYSTEM.CNF;1", 20, static_cast<std::uint32_t>(cnf.size()), false);
  if (withExe) Record(s[18], r, bootCode + ";1", 21, 3000, false);
  r = 0;
  Record(s[19], r, "", 19, 2048, true, true, 0);
  Record(s[19], r, "", 18, 2048, true, true, 1);
  Record(s[19], r, "A.BIN;1", 23, 100, false);
  std::memcpy(s[20].data(), cnf.data(), cnf.size());
  for (int i = 0; i < 3000; ++i) s[21 + i / 2048][static_cast<std::size_t>(i % 2048)] = static_cast<unsigned char>(i * 7 + 1);
  for (int i = 0; i < 100; ++i) s[23][static_cast<std::size_t>(i)] = static_cast<unsigned char>(0xA0 + i);
  s.resize(s.size() - truncateSectors);
  std::vector<unsigned char> out;
  for (const auto& sec : s) {
    if (raw) {
      std::vector<unsigned char> head(16, 0);
      out.insert(out.end(), head.begin(), head.end());
    }
    out.insert(out.end(), sec.begin(), sec.end());
    if (raw) out.insert(out.end(), 288, 0);  // EDC/ECC
  }
  return out;
}

fs::path Save(const testkit::TempDir& d, const std::string& name, const std::vector<unsigned char>& bytes) {
  const fs::path p = d.path() / name;
  std::ofstream(p, std::ios::binary).write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
  return p;
}
}  // namespace

TEST(plain_iso_opens_lists_and_extracts) {
  testkit::TempDir d("iso");
  IsoImage img;
  IsoError e;
  REQUIRE(img.OpenDisc(Save(d, "a.iso", MakeIso("SLUS_203.62", false)), "SLUS_203.62", e));
  CHECK_EQ(img.bootCode, std::string("SLUS_203.62"));
  CHECK(img.Find("nfshp2/a.bin") != nullptr);
  CHECK_EQ(img.TotalBytes(), std::uint64_t(3000 + 100 + 43));  // SYSTEM.CNF is 43 bytes
  std::string failed;
  std::uint64_t last = 0;
  CHECK(img.Extract(d.path() / "out", [&](std::uint64_t done, std::uint64_t) { last = done; return true; }, failed) == IsoError::None);
  CHECK_EQ(last, img.TotalBytes());
  CHECK_EQ(fs::file_size(d.path() / "out" / "SLUS_203.62"), std::uintmax_t(3000));
  std::ifstream a(d.path() / "out" / "NFSHP2" / "A.BIN", std::ios::binary);
  std::vector<char> b(100);
  a.read(b.data(), 100);
  CHECK_EQ(static_cast<unsigned char>(b[5]), 0xA5);
  std::ifstream x(d.path() / "out" / "SLUS_203.62", std::ios::binary);
  std::vector<char> c(3000);
  x.read(c.data(), 3000);
  CHECK_EQ(static_cast<unsigned char>(c[2500]), static_cast<unsigned char>(2500 * 7 + 1));
}

TEST(raw_2352_image_reads_the_same_files) {
  testkit::TempDir d("iso");
  IsoImage img;
  IsoError e;
  REQUIRE(img.OpenDisc(Save(d, "a.bin", MakeIso("SLUS_203.62", true)), "SLUS_203.62", e));
  std::string failed;
  CHECK(img.Extract(d.path() / "out", nullptr, failed) == IsoError::None);
  std::ifstream x(d.path() / "out" / "SLUS_203.62", std::ios::binary);
  std::vector<char> c(3000);
  x.read(c.data(), 3000);
  CHECK_EQ(static_cast<unsigned char>(c[2500]), static_cast<unsigned char>(2500 * 7 + 1));
}

TEST(other_region_is_named) {
  testkit::TempDir d("iso");
  IsoImage img;
  IsoError e;
  CHECK(!img.OpenDisc(Save(d, "a.iso", MakeIso("SLES_500.00", false)), "SLUS_203.62", e));
  CHECK(e == IsoError::OtherRegion);
  CHECK_EQ(img.bootCode, std::string("SLES_500.00"));
}

TEST(not_an_iso_and_unreadable) {
  testkit::TempDir d("iso");
  IsoImage img;
  IsoError e;
  CHECK(!img.OpenDisc(Save(d, "junk.iso", std::vector<unsigned char>(100000, 0x55)), "SLUS_203.62", e));
  CHECK(e == IsoError::NotIso);
  CHECK(!img.OpenDisc(d.path() / "missing.iso", "SLUS_203.62", e));
  CHECK(e == IsoError::Unreadable);
}

TEST(missing_executable_and_truncated_image) {
  testkit::TempDir d("iso");
  IsoImage img;
  IsoError e;
  CHECK(!img.OpenDisc(Save(d, "noexe.iso", MakeIso("SLUS_203.62", false, false)), "SLUS_203.62", e));
  CHECK(e == IsoError::NoExecutable);
  CHECK(!img.OpenDisc(Save(d, "cut.iso", MakeIso("SLUS_203.62", false, true, 2)), "SLUS_203.62", e));
  CHECK(e == IsoError::Corrupt);
}

TEST(cancel_stops_the_extraction) {
  testkit::TempDir d("iso");
  IsoImage img;
  IsoError e;
  REQUIRE(img.OpenDisc(Save(d, "a.iso", MakeIso("SLUS_203.62", false)), "SLUS_203.62", e));
  std::string failed;
  CHECK(img.Extract(d.path() / "out", [](std::uint64_t, std::uint64_t) { return false; }, failed) == IsoError::Cancelled);
}

TEST(accented_and_non_latin_folders_extract_and_are_named_in_utf8) {
  testkit::TempDir d("iso");
  IsoImage img;
  IsoError e;
  REQUIRE(img.OpenDisc(Save(d, "a.iso", MakeIso("SLUS_203.62", false)), "SLUS_203.62", e));
  const fs::path folder = d.path() / L"Jos\u00e9 \u03a0\u03b1\u03b9\u03c7\u03bd\u03af\u03b4\u03b9\u03b1 \u0418\u0433\u0440\u044b";
  std::string failed;
  CHECK(img.Extract(folder / "out", nullptr, failed) == IsoError::None);
  CHECK_EQ(fs::file_size(folder / "out" / "SLUS_203.62"), std::uintmax_t(3000));
  // a target that cannot be made (it is a file): named in UTF-8, and no exception for letters outside the code page
  const fs::path blocked = folder / L"\u03b1\u03c1\u03c7\u03b5\u03af\u03bf";
  std::ofstream(blocked) << "x";
  CHECK(img.Extract(blocked, nullptr, failed) == IsoError::WriteFailed);
  CHECK(failed.find("\xce\xb1\xcf\x81\xcf\x87\xce\xb5\xce\xaf\xce\xbf") != std::string::npos);
}

MINITEST_MAIN()
