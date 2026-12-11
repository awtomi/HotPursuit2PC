// Upscale model allowlist and import (upscale_models.h): folder and zip sources, size + SHA-256 verification, atomic install, licence guard.
// Synthetic files only; the allowlist is injected (the real table has no pinned hashes yet).
#include <process.h>

#include <algorithm>
#include <cstdint>
#include <fstream>
#include <string>
#include <vector>

#include "esrgan_import.h"
#include "minitest.h"
#include "upscale_models.h"

using namespace hp2models;
using Bytes = std::vector<std::uint8_t>;

namespace {

fs::path Scratch(const char* tag) {
  fs::path p = fs::path(HP2_SOURCE_DIR) / ".cache" / "scratch" / (std::string("test-models-") + tag + "-" + std::to_string(_getpid()));
  std::error_code ec;
  fs::remove_all(p, ec);
  fs::create_directories(p);
  return p;
}
void Drop(const fs::path& p) {
  std::error_code ec;
  fs::remove_all(p, ec);
}
void Put(const fs::path& f, const std::string& content) {
  fs::create_directories(f.parent_path());
  std::ofstream o(f, std::ios::binary | std::ios::trunc);
  o.write(content.data(), static_cast<std::streamsize>(content.size()));
}
bool Exists(const fs::path& f) {
  std::error_code ec;
  return fs::exists(f, ec);
}

constexpr const char* kParam = "fake param text\n7767517\n";
const std::string kBin(5000, 'W');  // a stand-in for the weights

struct TestAllow {
  std::string hashParam, hashBin;
  Known k[1];
  TestAllow() {
    const fs::path t = Scratch("hash");
    Put(t / "p", kParam);
    Put(t / "b", kBin);
    hp2esrgan::Sha256Hex(t / "p", hashParam);
    hp2esrgan::Sha256Hex(t / "b", hashBin);
    Drop(t);
    k[0] = {"TestModel-x4", "Test model 4x", "CC BY 4.0 (test)", {"TestModel-x4.param", std::string(kParam).size(), hashParam.c_str()}, {"TestModel-x4.bin", kBin.size(), hashBin.c_str()}};
  }
};
const TestAllow& Allow() {
  static const TestAllow a;
  return a;
}

Result Install(const fs::path& src, const fs::path& data, std::span<const Known> allow) {
  if (data.filename() != "no-data-folder") fs::create_directories(data);  // (the data root always exists in the launcher)
  Options o;
  o.source = src;
  o.dataRoot = data;
  o.allow = allow;
  return InstallModel(o);
}

// ---- a stored zip, built byte by byte ----
std::uint32_t Crc(const std::string& d) {
  std::uint32_t c = ~0u;
  for (unsigned char b : d) {
    c ^= b;
    for (int k = 0; k < 8; ++k) c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
  }
  return ~c;
}
void P16(Bytes& b, unsigned v) { b.push_back(v & 255), b.push_back((v >> 8) & 255); }
void P32(Bytes& b, std::uint32_t v) { P16(b, v & 0xFFFF), P16(b, v >> 16); }
void PS(Bytes& b, const std::string& s) { b.insert(b.end(), s.begin(), s.end()); }

void WriteZip(const fs::path& zip, const std::vector<std::pair<std::string, std::string>>& items) {
  Bytes z, cd;
  for (const auto& [name, data] : items) {
    const std::uint32_t off = static_cast<std::uint32_t>(z.size()), crc = Crc(data);
    P32(z, 0x04034b50), P16(z, 20), P16(z, 0), P16(z, 0), P16(z, 0), P16(z, 0x21), P32(z, crc), P32(z, static_cast<std::uint32_t>(data.size())),
        P32(z, static_cast<std::uint32_t>(data.size())), P16(z, static_cast<unsigned>(name.size())), P16(z, 0);
    PS(z, name), PS(z, data);
    P32(cd, 0x02014b50), P16(cd, 20), P16(cd, 20), P16(cd, 0), P16(cd, 0), P16(cd, 0), P16(cd, 0x21), P32(cd, crc), P32(cd, static_cast<std::uint32_t>(data.size())),
        P32(cd, static_cast<std::uint32_t>(data.size())), P16(cd, static_cast<unsigned>(name.size())), P16(cd, 0), P16(cd, 0), P16(cd, 0), P16(cd, 0), P32(cd, 0), P32(cd, off);
    PS(cd, name);
  }
  const std::uint32_t cdOff = static_cast<std::uint32_t>(z.size());
  z.insert(z.end(), cd.begin(), cd.end());
  P32(z, 0x06054b50), P16(z, 0), P16(z, 0), P16(z, static_cast<unsigned>(items.size())), P16(z, static_cast<unsigned>(items.size())),
      P32(z, static_cast<std::uint32_t>(cd.size())), P32(z, cdOff), P16(z, 0);
  fs::create_directories(zip.parent_path());
  std::ofstream o(zip, std::ios::binary | std::ios::trunc);
  o.write(reinterpret_cast<const char*>(z.data()), static_cast<std::streamsize>(z.size()));
}

bool NoPartsLeft(const fs::path& data) {
  std::error_code ec;
  for (fs::recursive_directory_iterator it(data, ec), end; !ec && it != end; it.increment(ec)) {
    const std::wstring n = it->path().filename().wstring();
    if (n.find(L".part") != std::wstring::npos || n.rfind(L".upscale-model-import", 0) == 0) return false;
  }
  return true;
}
}  // namespace

TEST(folder_import_installs_a_verified_pair) {
  const fs::path r = Scratch("ok"), data = r / "data", src = r / "src";
  Put(src / "models" / "TestModel-x4.param", kParam);  // (nested one folder down, as zips often are)
  Put(src / "models" / "TestModel-X4.BIN", kBin);       // (any case)
  Put(src / "readme.txt", "ignored");
  const Result res = Install(src, data, Allow().k);
  CHECK(res.status == Status::Ok);
  CHECK(res.id == "TestModel-x4");
  CHECK(Exists(data / "upscale-models" / "TestModel-x4.param"));
  CHECK(Exists(data / "upscale-models" / "TestModel-x4.bin"));
  CHECK(NoPartsLeft(data));
  CHECK(!FindUpscaleModel(data, "TestModel-x4", Allow().k).empty());
  CHECK(FindUpscaleModel(data, "other", Allow().k).empty());
  // installing again replaces in place
  CHECK(Install(src, data, Allow().k).status == Status::Ok);
  Drop(r);
}

TEST(wrong_hash_truncated_and_unknown_are_refused) {
  const fs::path r = Scratch("bad"), data = r / "data";
  // same size, different content
  Put(r / "s1" / "TestModel-x4.param", kParam);
  Put(r / "s1" / "TestModel-x4.bin", std::string(kBin.size(), 'X'));
  Result res = Install(r / "s1", data, Allow().k);
  CHECK(res.status == Status::Mismatch);
  CHECK(res.detail == L"TestModel-x4.bin");
  CHECK(!Exists(data / "upscale-models" / "TestModel-x4.bin"));
  CHECK(!Exists(data / "upscale-models" / "TestModel-x4.param"));  // nothing half-installed
  CHECK(NoPartsLeft(data));
  // truncated bin
  Put(r / "s2" / "TestModel-x4.param", kParam);
  Put(r / "s2" / "TestModel-x4.bin", kBin.substr(0, kBin.size() / 2));
  CHECK(Install(r / "s2", data, Allow().k).status == Status::Mismatch);
  CHECK(!Exists(data / "upscale-models" / "TestModel-x4.param"));
  // a model that is not on the list (a non-commercial one, say): unknown, never installed, never named
  Put(r / "s3" / "4x-UltraSharp.param", kParam);
  Put(r / "s3" / "4x-UltraSharp.bin", kBin);
  res = Install(r / "s3", data, Allow().k);
  CHECK(res.status == Status::Unknown);
  CHECK(res.detail.empty());
  CHECK(!Exists(data / "upscale-models" / "4x-UltraSharp.bin"));
  // one half only
  Put(r / "s4" / "TestModel-x4.bin", kBin);
  res = Install(r / "s4", data, Allow().k);
  CHECK(res.status == Status::Unknown);
  CHECK(res.detail == L"TestModel-x4.param");
  // not a folder or a zip
  Put(r / "file.txt", "x");
  CHECK(Install(r / "file.txt", data, Allow().k).status == Status::OpenFailed);
  CHECK(Install(r / "missing", data, Allow().k).status == Status::OpenFailed);
  CHECK(Install(r / "s1", r / "no-data-folder", Allow().k).status == Status::WriteFailed);
  Drop(r);
}

TEST(shipped_table_is_pinned_and_rejects_wrong_files) {
  const fs::path r = Scratch("pin"), data = r / "data";
  const auto hex64 = [](const char* h) {
    const std::string s(h);
    return s.size() == 64 && s.find_first_not_of("0123456789abcdef") == std::string::npos;
  };
  for (const Known& k : kKnownModels) {
    CHECK(IsPinned(k));
    CHECK(hex64(k.param.sha256) && hex64(k.bin.sha256));
    CHECK(k.param.size > 0 && k.bin.size > 0);
  }
  // right names but synthetic content: refused (size/hash differ), nothing installed
  Put(r / "s" / "4xNomos8kSC-x4.param", kParam);
  Put(r / "s" / "4xNomos8kSC-x4.bin", kBin);
  Options o;
  o.source = r / "s";
  o.dataRoot = data;
  fs::create_directories(data);
  const Result res = InstallModel(o);
  CHECK(res.status == Status::Mismatch);
  CHECK(!Exists(data / "upscale-models" / "4xNomos8kSC-x4.bin"));
  Drop(r);
}

TEST(zip_import_and_unsafe_or_damaged_zips) {
  const fs::path r = Scratch("zip"), data = r / "data";
  fs::create_directories(data);
  WriteZip(r / "good.zip", {{"4xNomos-ncnn/LICENSE-NOTE.txt", "CC BY 4.0"}, {"4xNomos-ncnn/TestModel-x4.param", kParam}, {"4xNomos-ncnn/TestModel-x4.bin", kBin}});
  CHECK(Install(r / "good.zip", data, Allow().k).status == Status::Ok);
  CHECK(Exists(data / "upscale-models" / "TestModel-x4.bin"));
  CHECK(NoPartsLeft(data));
  Drop(data / "upscale-models");

  WriteZip(r / "slip.zip", {{"TestModel-x4.param", kParam}, {"../evil.bin", "x"}});
  CHECK(Install(r / "slip.zip", data, Allow().k).status == Status::Unsafe);
  CHECK(!Exists(r / "evil.bin"));
  CHECK(!Exists(data / "upscale-models"));
  CHECK(NoPartsLeft(data));

  WriteZip(r / "bad.zip", {{"TestModel-x4.param", kParam}, {"TestModel-x4.bin", std::string(kBin.size(), 'X')}});
  CHECK(Install(r / "bad.zip", data, Allow().k).status == Status::Mismatch);
  CHECK(NoPartsLeft(data));

  Put(r / "notazip.zip", "this is not a zip file at all, just text");
  const Status st = Install(r / "notazip.zip", data, Allow().k).status;
  CHECK(st == Status::Corrupt || st == Status::OpenFailed);
  CHECK(NoPartsLeft(data));
  Drop(r);
}

TEST(is_installed_checks_both_files_and_sizes) {
  const fs::path r = Scratch("inst"), data = r / "data";
  const Known& k = Allow().k[0];
  CHECK(!IsInstalled(data, k));
  Put(data / "upscale-models" / "TestModel-x4.param", kParam);
  CHECK(!IsInstalled(data, k));  // .bin missing
  Put(data / "upscale-models" / "TestModel-x4.bin", kBin.substr(0, 10));
  CHECK(!IsInstalled(data, k));  // wrong size
  Put(data / "upscale-models" / "TestModel-x4.bin", kBin);
  CHECK(IsInstalled(data, k));
  Drop(r);
}

TEST(allowlist_holds_only_permissive_licences) {
  int seen = 0;
  const auto lower = [](std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
  };
  for (const Known& k : kKnownModels) {
    ++seen;
    const std::string all = lower(std::string(k.id) + " " + k.display + " " + k.license + " " + k.param.name + " " + k.bin.name);
    CHECK(all.find("ultrasharp") == std::string::npos);
    CHECK(all.find("clearreality") == std::string::npos);
    CHECK(all.find("-nc") == std::string::npos && all.find("noncommercial") == std::string::npos && all.find("non-commercial") == std::string::npos);
    CHECK(lower(k.license).find("cc by 4.0") != std::string::npos);
    CHECK(std::string(k.param.name).find_first_of("/\\:") == std::string::npos);  // plain file names only
    CHECK(std::string(k.bin.name).find_first_of("/\\:") == std::string::npos);
  }
  CHECK(seen >= 1);
}

MINITEST_MAIN()
