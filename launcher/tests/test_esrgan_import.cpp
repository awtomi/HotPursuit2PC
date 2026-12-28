// The Real-ESRGAN zip import (esrgan_import.h): our own zip reader, zip-slip / size / bomb guards, validation, and a swap that
// keeps the previous install recoverable. Zips are built here, byte by byte, under a per-pid scratch folder.
#include <process.h>
#include <windows.h>
#include <compressapi.h>

#include <atomic>
#include <cstdint>
#include <fstream>
#include <string>
#include <utility>
#include <vector>

#include "esrgan_import.h"
#include "minitest.h"
#include "recycle.h"

using namespace hp2esrgan;
using Bytes = std::vector<std::uint8_t>;

namespace {
[[maybe_unused]] const bool kTestMode = (hp2recycle::SetTestMode(true), true);

fs::path Scratch(const char* tag) {
  fs::path p = fs::path(HP2_SOURCE_DIR) / ".cache" / "scratch" / (std::string("test-esrgan-") + tag + "-" + std::to_string(_getpid()));
  std::error_code ec;
  fs::remove_all(p, ec);
  fs::create_directories(p);
  return p;
}
void Drop(const fs::path& p) {
  std::error_code ec;
  fs::remove_all(p, ec);
}
Bytes Text(const std::string& s) { return Bytes(s.begin(), s.end()); }
std::string Slurp(const fs::path& f) {
  std::ifstream in(f, std::ios::binary);
  return std::string(std::istreambuf_iterator<char>(in), {});
}

std::uint32_t Crc(const Bytes& d) {
  std::uint32_t c = ~0u;
  for (std::uint8_t b : d) {
    c ^= b;
    for (int k = 0; k < 8; ++k) c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
  }
  return ~c;
}

void P16(Bytes& b, unsigned v) { b.push_back(v & 255), b.push_back((v >> 8) & 255); }
void P32(Bytes& b, std::uint32_t v) { P16(b, v & 0xFFFF), P16(b, v >> 16); }

struct Item {
  std::string name;
  Bytes raw;            // the real content (crc / usize come from it unless overridden)
  Bytes stored;         // what goes in the zip (raw for method 0, a deflate stream for method 8)
  unsigned method = 0;
  std::uint64_t usizeOverride = ~0ull;
};

Item Stored(const std::string& name, const std::string& content) {
  Item i;
  i.name = name;
  i.raw = i.stored = Text(content);
  return i;
}
// A final "stored" deflate block: valid deflate, ratio 1.
Item DeflStored(const std::string& name, const std::string& content) {
  Item i;
  i.name = name;
  i.raw = Text(content);
  i.method = 8;
  i.stored = {1, static_cast<std::uint8_t>(content.size() & 255), static_cast<std::uint8_t>(content.size() >> 8), static_cast<std::uint8_t>(~content.size() & 255),
              static_cast<std::uint8_t>((~content.size() >> 8) & 255)};
  i.stored.insert(i.stored.end(), i.raw.begin(), i.raw.end());
  return i;
}

// Fixed-Huffman deflate of `matches` * 258 zero bytes + 1 (a literal 0 then length-258 / distance-1 copies).
Item DeflZeros(const std::string& name, unsigned matches) {
  Item i;
  i.name = name;
  i.method = 8;
  i.raw.assign(1 + 258ull * matches, 0);
  std::uint32_t acc = 0;
  int nb = 0;
  auto bit = [&](unsigned v) {
    acc |= (v & 1u) << nb;
    if (++nb == 8) i.stored.push_back(static_cast<std::uint8_t>(acc)), acc = 0, nb = 0;
  };
  auto code = [&](unsigned v, int n) {  // Huffman codes go MSB first
    for (int k = n - 1; k >= 0; --k) bit(v >> k);
  };
  bit(1), bit(1), bit(0);  // final, type 01 (LSB first)
  code(0x30, 8);           // literal 0
  for (unsigned m = 0; m < matches; ++m) code(0xC5, 8), code(0, 5);  // length 258, distance 1
  code(0, 7);              // end of block
  while (nb != 0) bit(0);
  return i;
}

// A raw deflate stream (dynamic Huffman) from the Windows compressor (MSZIP = "CK" + deflate), empty when unavailable.
Bytes WinDeflate(const Bytes& raw) {
  COMPRESSOR_HANDLE h = nullptr;
  if (!CreateCompressor(COMPRESS_ALGORITHM_MSZIP, nullptr, &h)) return {};
  Bytes out(raw.size() + 4096);
  SIZE_T n = 0;
  const BOOL ok = Compress(h, raw.data(), raw.size(), out.data(), out.size(), &n);
  CloseCompressor(h);
  if (!ok) return {};  // (the buffer is a 24-byte header, a block header, then "CK" + the deflate stream)
  out.resize(n);
  for (std::size_t i = 0; i + 2 <= std::min<std::size_t>(out.size(), 64); ++i)
    if (out[i] == 'C' && out[i + 1] == 'K') return Bytes(out.begin() + static_cast<std::ptrdiff_t>(i) + 2, out.end());
  return {};
}

Bytes MakeZip(const std::vector<Item>& items) {
  Bytes z, cd;
  for (const Item& it : items) {
    const std::uint32_t off = static_cast<std::uint32_t>(z.size());
    const std::uint32_t crc = Crc(it.raw);
    const std::uint32_t us = static_cast<std::uint32_t>(it.usizeOverride != ~0ull ? it.usizeOverride : it.raw.size());
    P32(z, 0x04034b50), P16(z, 20), P16(z, 0), P16(z, it.method), P32(z, 0), P32(z, crc), P32(z, static_cast<std::uint32_t>(it.stored.size())), P32(z, us);
    P16(z, static_cast<unsigned>(it.name.size())), P16(z, 0);
    z.insert(z.end(), it.name.begin(), it.name.end());
    z.insert(z.end(), it.stored.begin(), it.stored.end());
    P32(cd, 0x02014b50), P16(cd, 20), P16(cd, 20), P16(cd, 0), P16(cd, it.method), P32(cd, 0), P32(cd, crc), P32(cd, static_cast<std::uint32_t>(it.stored.size())), P32(cd, us);
    P16(cd, static_cast<unsigned>(it.name.size())), P16(cd, 0), P16(cd, 0), P16(cd, 0), P16(cd, 0), P32(cd, 0), P32(cd, off);
    cd.insert(cd.end(), it.name.begin(), it.name.end());
  }
  const std::uint32_t cdOff = static_cast<std::uint32_t>(z.size());
  z.insert(z.end(), cd.begin(), cd.end());
  P32(z, 0x06054b50), P16(z, 0), P16(z, 0), P16(z, static_cast<unsigned>(items.size())), P16(z, static_cast<unsigned>(items.size()));
  P32(z, static_cast<std::uint32_t>(cd.size())), P32(z, cdOff), P16(z, 0);
  return z;
}

void Write(const fs::path& f, const Bytes& b) {
  fs::create_directories(f.parent_path());
  std::ofstream o(f, std::ios::binary);
  o.write(reinterpret_cast<const char*>(b.data()), static_cast<std::streamsize>(b.size()));
}

std::vector<Item> Good(const std::string& prefix = "") {
  return {Stored(prefix + "realesrgan-ncnn-vulkan.exe", "MZ-fake-exe"), DeflStored(prefix + "models/realesrgan-x4plus.param", "7767517 param"),
          DeflZeros(prefix + "models/realesrgan-x4plus.bin", 40), Stored(prefix + "README.txt", "hello")};
}

struct Env {
  fs::path dir, zip, root, install;
  explicit Env(const char* tag) {
    dir = Scratch(tag);
    root = dir / "launcher";
    install = root / "tools" / "realesrgan";
    zip = dir / "in.zip";
    fs::create_directories(root);
  }
  ~Env() { Drop(dir); }
  Options Opt() const {
    Options o;
    o.zip = zip;
    o.installDir = install;
    o.root = root;
    o.quickRun = [](const fs::path&) { return true; };  // tests never execute the extracted tool
    return o;
  }
  bool NoStaging() const {
    std::error_code ec;
    for (const auto& d : fs::directory_iterator(install.parent_path(), ec))
      if (d.path().filename().wstring().rfind(L".realesrgan-import", 0) == 0) return false;
    return true;
  }
};
}  // namespace

TEST(esrgan_entry_names) {
  std::string rel;
  CHECK(IsSafeEntryName("realesrgan-ncnn-vulkan.exe", &rel) && rel == "realesrgan-ncnn-vulkan.exe");
  CHECK(IsSafeEntryName("models\\a\\b.bin", &rel) && rel == "models/a/b.bin");
  CHECK(IsSafeEntryName("models/", &rel) && rel == "models");
  CHECK(IsSafeEntryName("./x/y.txt", &rel) && rel == "x/y.txt");
  for (const char* bad : {"../x", "C:\\x", "a/../../x", "con.txt", "a:b", "/abs", "\\abs", "a/..", "x.txt:stream", "NUL", "dir/com1.dat", "LPT9", "a/b./c", "a/b /c", "a//b", "w*.txt", "", "a\x01"
                          "b"})
    CHECK(!IsSafeEntryName(bad));
  CHECK(IsSafeEntryName("com10.txt"));
  CHECK(IsSafeEntryName("console.txt"));
}

TEST(esrgan_sha256) {
  Env e("sha");
  Write(e.dir / "abc.bin", Text("abc"));
  std::string hex;
  CHECK(Sha256Hex(e.dir / "abc.bin", hex));
  CHECK(hex == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
  CHECK(!Sha256Hex(e.dir / "missing.bin", hex));
  CHECK(!IsKnownOfficial(hex));
  CHECK(IsKnownOfficial("abc02804e17982a3be33675e4d471e91ea374e65b70167abc09e31acb412802d"));  // the pinned release
}

TEST(esrgan_valid_layout_installs) {
  Env e("valid");
  Write(e.zip, MakeZip(Good()));
  const Result r = Import(e.Opt());
  CHECK(r.status == Status::Ok);
  CHECK(r.files == 4);
  CHECK(r.sha256.size() == 64 && !r.official);
  CHECK(ValidateInstall(e.install));
  CHECK(Slurp(e.install / "realesrgan-ncnn-vulkan.exe") == "MZ-fake-exe");
  CHECK(Slurp(e.install / "models" / "realesrgan-x4plus.param") == "7767517 param");
  CHECK(fs::file_size(e.install / "models" / "realesrgan-x4plus.bin") == 1 + 258u * 40);
  CHECK(e.NoStaging());
}

TEST(esrgan_dynamic_huffman_stream) {
  Env e("dyn");
  std::string text;
  for (int i = 0; i < 1500; ++i) text += "layer" + std::to_string(i * 7919 % 977) + " Convolution conv" + std::to_string(i % 31) + " 1 1 in out 0=64\n";
  text.resize(20000);
  Item it;
  it.name = "models/realesrgan-x4plus.param";
  it.raw = Text(text);
  it.method = 8;
  it.stored = WinDeflate(it.raw);
  CHECK(!it.stored.empty());
  Write(e.zip, MakeZip({Stored("realesrgan-ncnn-vulkan.exe", "MZ"), it, DeflZeros("models/realesrgan-x4plus.bin", 3)}));
  const Result r = Import(e.Opt());
  CHECK(r.status == Status::Ok);
  CHECK(Slurp(e.install / "models" / "realesrgan-x4plus.param") == text);
}

TEST(esrgan_single_top_folder_is_unwrapped) {
  Env e("wrap");
  Write(e.zip, MakeZip(Good("realesrgan-ncnn-vulkan-20220424-windows/")));
  const Result r = Import(e.Opt());
  CHECK(r.status == Status::Ok);
  CHECK(ValidateInstall(e.install));
  CHECK(e.NoStaging());
}

TEST(esrgan_missing_model_is_rejected_and_previous_kept) {
  Env e("missing");
  Write(e.install / "realesrgan-ncnn-vulkan.exe", Text("OLD"));
  Write(e.zip, MakeZip({Stored("realesrgan-ncnn-vulkan.exe", "MZ"), DeflStored("models/realesrgan-x4plus.param", "p")}));  // no .bin
  const Result r = Import(e.Opt());
  CHECK(r.status == Status::Incomplete);
  CHECK(r.detail.find(L"realesrgan-x4plus.bin") != std::wstring::npos);
  CHECK(Slurp(e.install / "realesrgan-ncnn-vulkan.exe") == "OLD");
  CHECK(e.NoStaging());
  Write(e.zip, MakeZip({Stored("readme.txt", "x")}));  // no exe at all
  CHECK(Import(e.Opt()).status == Status::Incomplete);
}

TEST(esrgan_zip_slip_is_rejected) {
  Env e("slip");
  for (const char* bad : {"../x", "C:\\x", "a/../../x", "con.txt", "a:b", "/x", "..\\x"}) {
    std::vector<Item> items = Good();
    items.insert(items.begin() + 1, Stored(bad, "evil"));
    Write(e.zip, MakeZip(items));
    const Result r = Import(e.Opt());
    CHECK(r.status == Status::Unsafe);
    CHECK(!fs::exists(e.install));
    CHECK(!fs::exists(e.dir / "x") && !fs::exists(e.root / "x") && !fs::exists(e.root / "tools" / "x"));
    CHECK(e.NoStaging());
  }
}

TEST(esrgan_size_and_bomb_guards) {
  Env e("bomb");
  // ratio: 60 000 matches -> 15.5 MB from about 98 KB (ratio ~158); the cap is lowered to 100 for the test
  Write(e.zip, MakeZip({Stored("realesrgan-ncnn-vulkan.exe", "MZ"), DeflZeros("models/realesrgan-x4plus.bin", 60000)}));
  Options o = e.Opt();
  o.limits.maxRatio = 100;
  CHECK(Import(o).status == Status::TooBig);
  CHECK(!fs::exists(e.install) && e.NoStaging());
  o.limits.maxRatio = 200;  // the same zip passes the real ratio guard ...
  o.limits.maxEntry = 1 << 20;  // ... but not a smaller entry cap
  CHECK(Import(o).status == Status::TooBig);
  o.limits.maxEntry = 256u << 20;
  o.limits.maxTotal = 1 << 20;
  CHECK(Import(o).status == Status::TooBig);
  o.limits.maxTotal = 1ull << 30;
  o.limits.maxEntries = 1;
  CHECK(Import(o).status == Status::TooBig);
  // a lying header: declares 10 bytes, the stream holds more -> never written past the declared size
  Item liar = DeflZeros("models/realesrgan-x4plus.bin", 40);
  liar.usizeOverride = 10;
  Write(e.zip, MakeZip({Stored("realesrgan-ncnn-vulkan.exe", "MZ"), liar}));
  CHECK(Import(e.Opt()).status == Status::Corrupt);
  CHECK(!fs::exists(e.install) && e.NoStaging());
}

TEST(esrgan_corrupt_and_truncated_zips) {
  Env e("corrupt");
  const Bytes good = MakeZip(Good());
  Bytes cut(good.begin(), good.begin() + static_cast<std::ptrdiff_t>(good.size() / 2));
  Write(e.zip, cut);
  CHECK(Import(e.Opt()).status == Status::Corrupt);
  Bytes noEocd(good.begin(), good.end() - 10);
  Write(e.zip, noEocd);
  CHECK(Import(e.Opt()).status == Status::Corrupt);
  Bytes flipped = good;  // a data byte of the first (stored) entry: the CRC no longer matches
  flipped[30 + std::string("realesrgan-ncnn-vulkan.exe").size() + 1] ^= 0x55;
  Write(e.zip, flipped);
  CHECK(Import(e.Opt()).status == Status::Corrupt);
  Write(e.zip, Text("this is not a zip file at all, just text padding padding padding"));
  CHECK(Import(e.Opt()).status == Status::Corrupt);
  Item badStream = DeflStored("models/realesrgan-x4plus.param", "param");
  badStream.stored[0] = 0x07;  // block type 3: invalid
  Write(e.zip, MakeZip({Stored("realesrgan-ncnn-vulkan.exe", "MZ"), badStream}));
  CHECK(Import(e.Opt()).status == Status::Corrupt);
  e.zip = e.dir / "missing.zip";
  CHECK(Import(e.Opt()).status == Status::OpenFailed);
  CHECK(!fs::exists(e.install) && e.NoStaging());
}

TEST(esrgan_swap_keeps_previous_recoverable) {
  Env e("swap");
  Write(e.install / "realesrgan-ncnn-vulkan.exe", Text("OLD"));
  Write(e.install / "marker.txt", Text("previous"));
  Write(e.zip, MakeZip(Good()));

  Options o = e.Opt();
  o.testFailSwap = true;  // the final rename fails: the previous install is back in place, nothing half-installed
  CHECK(Import(o).status == Status::WriteFailed);
  CHECK(Slurp(e.install / "marker.txt") == "previous" && Slurp(e.install / "realesrgan-ncnn-vulkan.exe") == "OLD");
  CHECK(e.NoStaging());

  o.testFailSwap = false;
  o.keepPrevious = true;  // no Recycle Bin: the previous install stays as a backup beside the new one
  const Result r = Import(o);
  CHECK(r.status == Status::Ok);
  CHECK(!r.previousRecycled && !r.backup.empty());
  CHECK(Slurp(r.backup / "marker.txt") == "previous");
  CHECK(!fs::exists(e.install / "marker.txt") && ValidateInstall(e.install));

  Write(e.install / "marker2.txt", Text("second"));  // default: the previous install goes to the bin (test mode: removed in scratch)
  o.keepPrevious = false;
  const Result r2 = Import(o);
  CHECK(r2.status == Status::Ok && r2.previousRecycled && r2.backup.empty());
  CHECK(ValidateInstall(e.install) && !fs::exists(e.install / "marker2.txt"));
}

TEST(esrgan_cancel_leaves_nothing) {
  Env e("cancel");
  Write(e.zip, MakeZip(Good()));
  std::atomic<bool> stop{true};
  Options o = e.Opt();
  o.cancel = &stop;
  CHECK(Import(o).status == Status::Cancelled);
  CHECK(!fs::exists(e.install) && e.NoStaging());
}

TEST(esrgan_install_outside_root_refused) {
  Env e("outside");
  Write(e.zip, MakeZip(Good()));
  Options o = e.Opt();
  o.installDir = e.dir / "elsewhere" / "realesrgan";  // not under o.root
  CHECK(Import(o).status == Status::WriteFailed);
  CHECK(!fs::exists(e.dir / "elsewhere"));
}

namespace {
// A stand-in for tar.exe: writes the given files (relative name -> text) into the destination.
RarExtractFn FakeTar(std::vector<std::pair<std::string, std::string>> files, bool ok = true) {
  return [files, ok](const fs::path&, const fs::path& dest, std::atomic<bool>*, std::wstring& err) {
    if (!ok) {
      err = L"tar.exe cannot read this archive";
      return false;
    }
    for (const auto& f : files) Write(dest / fs::path(f.first), Text(f.second));
    return true;
  };
}
const std::vector<std::pair<std::string, std::string>> kGoodFiles = {
    {"pack/realesrgan-ncnn-vulkan.exe", "MZ-fake-exe"}, {"pack/models/realesrgan-x4plus.param", "param"}, {"pack/models/realesrgan-x4plus.bin", "bin"}};
}  // namespace

TEST(esrgan_rar_path_detection) {
  CHECK(IsRarPath("C:\\d\\a.rar") && IsRarPath("a.RAR") && !IsRarPath("a.zip") && !IsRarPath("rar") && !IsRarPath("a.rar.zip"));
}

TEST(esrgan_rar_via_injected_tar_installs) {
  Env e("rar");
  e.zip = e.dir / "in.rar";
  Write(e.zip, Text("Rar!-not-read-by-us"));
  Options o = e.Opt();
  o.extractRar = FakeTar(kGoodFiles);
  const Result r = Import(o);
  CHECK(r.status == Status::Ok && r.viaTar && r.files == 3);
  CHECK(ValidateInstall(e.install));
  CHECK(e.NoStaging());
}

TEST(esrgan_rar_failure_and_incomplete_leave_nothing) {
  Env e("rarbad");
  e.zip = e.dir / "in.rar";
  Write(e.zip, Text("Rar!"));
  Options o = e.Opt();
  o.extractRar = FakeTar({}, false);
  const Result r = Import(o);
  CHECK(r.status == Status::Unsupported && !r.detail.empty());  // the caller asks for the .zip
  CHECK(!fs::exists(e.install) && e.NoStaging());
  o.extractRar = FakeTar({{"pack/realesrgan-ncnn-vulkan.exe", "MZ"}});  // no models
  const Result r2 = Import(o);
  CHECK(r2.status == Status::Incomplete && !fs::exists(e.install) && e.NoStaging());
}

TEST(esrgan_staged_tree_caps_and_links) {
  Env e("walk");
  const fs::path t = e.dir / "tree";
  Write(t / "a" / "one.bin", Text("12345"));
  Write(t / "two.bin", Text("123"));
  unsigned files = 0;
  std::wstring why;
  CHECK(ValidateStagedTree(t, Limits{}, &files, &why) == Status::Ok && files == 2);
  Limits few;
  few.maxEntries = 2;  // a, a/one.bin, two.bin
  CHECK(ValidateStagedTree(t, few, nullptr, &why) == Status::TooBig);
  Limits small;
  small.maxEntry = 4;
  CHECK(ValidateStagedTree(t, small, nullptr, &why) == Status::TooBig && why.find(L"one.bin") != std::wstring::npos);
  Limits tot;
  tot.maxTotal = 7;
  CHECK(ValidateStagedTree(t, tot, nullptr, &why) == Status::TooBig);
  std::error_code ec;
  fs::create_directory_symlink(e.dir, t / "link", ec);  // needs the symlink privilege: skipped without it
  if (!ec) CHECK(ValidateStagedTree(t, Limits{}, nullptr, &why) == Status::Unsafe && why == L"link");
}

TEST(esrgan_quick_run_failure_is_only_a_warning) {
  Env e("quick");
  Write(e.zip, MakeZip(Good("pkg/")));
  Options o = e.Opt();
  fs::path seen;
  o.quickRun = [&seen](const fs::path& d) {
    seen = d;
    return false;
  };
  const Result r = Import(o);
  CHECK(r.status == Status::Ok && r.quickRunWarning && ValidateInstall(e.install));
  CHECK(seen.filename() == "pkg" && fs::exists(seen.parent_path()) == false);  // it ran on the staged payload, before the swap
  Env e2("quick2");
  Write(e2.zip, MakeZip(Good()));
  Options o2 = e2.Opt();
  bool called = false;
  o2.quickRun = [&called](const fs::path&) {
    called = true;
    return true;
  };
  o2.runQuickCheck = false;
  CHECK(Import(o2).status == Status::Ok && !called);
}

TEST(esrgan_recycle_archive_is_exact_and_guarded) {
  Env e("recyc");
  Write(e.zip, MakeZip(Good()));
  Write(e.dir / "other.zip", Text("keep"));
  Options o = e.Opt();
  o.recycleArchive = true;
  const Result r = Import(o);
  CHECK(r.status == Status::Ok && r.archiveRecycled && !fs::exists(e.zip));
  CHECK(fs::exists(e.dir / "other.zip"));  // only the selected file
  // a failed import never touches the archive
  Write(e.zip, Text("not a zip"));
  CHECK(Import(o).status != Status::Ok && fs::exists(e.zip));
  // refusals: wrong extension, a folder named like an archive, relative path
  Write(e.dir / "notes.txt", Text("x"));
  CHECK(!RecycleArchive(e.dir / "notes.txt") && fs::exists(e.dir / "notes.txt"));
  fs::create_directories(e.dir / "folder.zip");
  CHECK(!RecycleArchive(e.dir / "folder.zip") && fs::exists(e.dir / "folder.zip"));
  CHECK(!RecycleArchive("other.zip") && !RecycleArchive(fs::path()));
}

TEST(esrgan_downloads_folder_is_only_a_path) {
  const fs::path d = DownloadsFolder();  // asked of the shell, never listed or read
  CHECK(d.empty() || (d.is_absolute() && d.filename() == "Downloads"));
}

// Runs the real %SystemRoot%\System32\tar.exe: only with HP2_TEST_TAR=1 (it starts an outside program).
TEST(esrgan_system_tar_extracts_when_enabled) {
  char on[8] = {};
  if (GetEnvironmentVariableA("HP2_TEST_TAR", on, sizeof on) == 0 || std::string(on) != "1") return;
  Env e("tar");
  Write(e.zip, MakeZip(Good()));
  fs::create_directories(e.dir / "out");
  std::wstring err;
  CHECK(SystemTarExtract(e.zip, e.dir / "out", nullptr, err));
  CHECK(ValidateInstall(e.dir / "out"));
}

MINITEST_MAIN()
