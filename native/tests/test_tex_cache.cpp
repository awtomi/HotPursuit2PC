// The prepared texture cache (ADR 0024): BC7 blocks, the cache file's round trip, stale detection, the checks and the
// hidden-colour restore applied ahead of time, damage. Synthetic images only (no game data).
#include "minitest.h"
#include "bc7.h"
#include "tex_cache.h"
#include "texture_pack.h"

#include <windows.h>

#include <atomic>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

namespace fs = std::filesystem;
using u32 = std::uint32_t;

namespace {

u32 Rgba(int r, int g, int b, int a) { return static_cast<u32>(r) | static_cast<u32>(g) << 8 | static_cast<u32>(b) << 16 | static_cast<u32>(a) << 24; }
int Ch(u32 v, int c) { return static_cast<int>((v >> (c * 8)) & 0xFF); }

// A smooth picture with some detail, opaque (GS alpha 128).
std::vector<u32> Smooth(u32 w, u32 h, int alpha = 128) {
  std::vector<u32> v(static_cast<std::size_t>(w) * h);
  for (u32 y = 0; y < h; ++y)
    for (u32 x = 0; x < w; ++x)
      v[y * w + x] = Rgba(static_cast<int>(127 + 120 * std::sin(x * 0.21 + y * 0.05)), static_cast<int>(x * 255 / std::max(1u, w - 1)),
                          static_cast<int>(64 + 60 * std::cos(y * 0.3)), alpha);
  return v;
}

double Psnr(const std::vector<u32>& a, const std::vector<u32>& b, int channels) {
  double se = 0;
  for (std::size_t i = 0; i < a.size(); ++i)
    for (int c = 0; c < channels; ++c) se += (Ch(a[i], c) - Ch(b[i], c)) * (Ch(a[i], c) - Ch(b[i], c));
  const double mse = se / (static_cast<double>(a.size()) * channels);
  return mse == 0 ? 99.0 : 10 * std::log10(255.0 * 255.0 / mse);
}

std::vector<u32> ToFile(const std::vector<u32>& rgba) {  // RGBA (GS alpha) -> BGRA (file alpha)
  std::vector<u32> o(rgba.size());
  for (std::size_t i = 0; i < rgba.size(); ++i) {
    const u32 v = rgba[i];
    o[i] = ((v >> 16) & 0xFF) | (v & 0xFF00) | ((v & 0xFF) << 16) | static_cast<u32>(texpack::AlphaToFile(v >> 24)) << 24;
  }
  return o;
}

// x4 nearest enlargement, optionally with black under alpha 0 (an upscaler that lost the hidden colour)
std::vector<u32> Enlarge(const std::vector<u32>& src, u32 w, u32 h, bool blackHidden) {
  std::vector<u32> o(static_cast<std::size_t>(w) * 4 * h * 4);
  for (u32 y = 0; y < h * 4; ++y)
    for (u32 x = 0; x < w * 4; ++x) {
      u32 v = src[(y / 4) * w + x / 4];
      if (blackHidden && (v >> 24) == 0) v = 0;
      o[static_cast<std::size_t>(y) * w * 4 + x] = v;
    }
  return o;
}

struct Pack {
  fs::path root;
  Pack() {
    wchar_t tmp[MAX_PATH];
    GetTempPathW(MAX_PATH, tmp);
    root = fs::path(tmp) / (L"hp2_texcache_test-" + std::to_wstring(GetCurrentProcessId()));  // (per process: parallel ctest runs)
    std::error_code ec;
    fs::remove_all(root, ec);  // (this test's own folder from an earlier run)
    fs::create_directories(root / L"replace" / L"sub", ec);
    fs::create_directories(root / L"dump", ec);
  }
  ~Pack() {
    std::error_code ec;
    fs::remove_all(root, ec);
  }
  // Writes a replacement (and optionally the game's texture as a dump); returns the hash.
  std::uint64_t Add(const std::vector<u32>& original, u32 w, u32 h, const std::vector<u32>& replacement, bool dump, const wchar_t* sub = L"") {
    const std::uint64_t hash = texpack::Hash(original.data(), w, h);
    const std::wstring name = texpack::DumpName(hash, w, h);
    texpack::WritePng((root / L"replace" / sub / name).wstring(), w * 4, h * 4, ToFile(replacement));
    if (dump) texpack::WritePng((root / L"dump" / name).wstring(), w, h, ToFile(original));
    return hash;
  }
};

texcache::BuildResult BuildIt(const Pack& p, bool bc7 = true) {
  texcache::BuildOptions o;
  o.texRoot = p.root;
  o.bc7 = bc7;
  o.threads = 3;
  return texcache::Build(o);
}

}  // namespace

TEST(bc7_smooth_picture_quality) {
  const auto img = Smooth(64, 64);
  std::vector<std::uint8_t> blocks(bc7::ImageBytes(64, 64));
  bc7::EncodeImage(img.data(), 64, 64, blocks.data());
  std::vector<u32> back(img.size());
  bc7::DecodeImage(blocks.data(), 64, 64, back.data());
  // A hard case for one-subset modes: colour changing one way along x and another along y (a plane, not a line, in each
  // block). Measured 31.5 dB; the owner's pack (photographic upscales) averages ~46 dB (ADR 0024).
  const double psnr = Psnr(img, back, 3);
  std::printf("    BC7 planar picture: %.1f dB\n", psnr);
  CHECK(psnr > 30.0);
  for (u32 v : back) CHECK_EQ(v >> 24, 128u);  // (opaque stays exactly opaque)
  std::vector<u32> line(64 * 64);  // colours along a line in each block (the usual case): near lossless
  for (u32 i = 0; i < line.size(); ++i) {
    const int t = static_cast<int>((i % 64) * 3 + (i / 64)) & 255;
    line[i] = Rgba(t, 255 - t, t / 2 + 20, 128);
  }
  bc7::EncodeImage(line.data(), 64, 64, blocks.data());
  bc7::DecodeImage(blocks.data(), 64, 64, back.data());
  std::printf("    BC7 gradient: %.1f dB\n", Psnr(line, back, 3));
  CHECK(Psnr(line, back, 3) > 45.0);
}

TEST(bc7_cutout_alpha_is_exact) {
  // Alpha only 0 and 128 with colour varying independently: the game's alpha test must see the same cut-out.
  u32 t[16], back[16];
  for (int i = 0; i < 16; ++i) t[i] = Rgba(i * 16, 255 - i * 9, (i * 37) & 0xFF, (i * 7) % 3 ? 128 : 0);
  std::uint8_t b[16];
  bc7::EncodeBlock(t, b);
  CHECK(bc7::DecodeBlock(b, back));
  for (int i = 0; i < 16; ++i) CHECK_EQ(back[i] >> 24, t[i] >> 24);
}

TEST(bc7_uniform_and_edges) {
  u32 t[16], back[16];
  for (u32& v : t) v = Rgba(201, 13, 77, 128);
  std::uint8_t b[16];
  bc7::EncodeBlock(t, b);
  bc7::DecodeBlock(b, back);
  for (int i = 0; i < 16; ++i)
    for (int c = 0; c < 4; ++c) CHECK(std::abs(Ch(back[i], c) - Ch(t[i], c)) <= 1);
  // a 6x2 level (not whole blocks): the edge texels come back, nothing is written beyond the picture
  const auto img = Smooth(6, 2);
  std::vector<std::uint8_t> blocks(bc7::ImageBytes(6, 2));
  CHECK_EQ(blocks.size(), 32u);
  bc7::EncodeImage(img.data(), 6, 2, blocks.data());
  std::vector<u32> out(13, 0xDEADBEEFu);
  bc7::DecodeImage(blocks.data(), 6, 2, out.data());
  CHECK_EQ(out[12], 0xDEADBEEFu);
  out.resize(12);
  CHECK(Psnr(img, out, 4) > 35.0);
}

TEST(cache_round_trip_and_mips) {
  Pack p;
  const auto orig = Smooth(16, 8);
  const auto rep = Enlarge(orig, 16, 8, false);
  const std::uint64_t hash = p.Add(orig, 16, 8, rep, false);
  const auto r = BuildIt(p);
  REQUIRE(r.ok);
  CHECK_EQ(r.entries, 1u);
  CHECK_EQ(r.bc7, 1u);
  texcache::Reader reader;
  REQUIRE(reader.Open(texcache::CachePath(p.root)));
  const texcache::IndexEntry* e = reader.Find(hash);
  REQUIRE(e != nullptr);
  CHECK_EQ(e->w, 64u);
  CHECK_EQ(e->h, 32u);
  CHECK_EQ(e->scale, 4);
  CHECK_EQ(e->levels, 3);
  CHECK_EQ(e->format, texcache::kBc7);
  CHECK(!(e->flags & texcache::kChecked));  // (no dump: the game checks it)
  std::unique_ptr<texpack::Image> img;
  std::wstring note;
  REQUIRE(texcache::Load(reader, *e, 16, 8, orig.data(), 0, img, note) == texcache::Use::Image);
  CHECK_EQ(img->format, 1u);
  CHECK_EQ(img->levels, 3u);
  // level 0 64x32 = 128 blocks, level 1 32x16 = 32, level 2 16x8 = 8; 4 words a block
  CHECK_EQ(img->texels.size(), static_cast<std::size_t>((128 + 32 + 8) * 4));
  // its last level is close to the original (the mips were built from the replacement)
  std::vector<u32> last(16 * 8);
  bc7::DecodeImage(reinterpret_cast<const std::uint8_t*>(img->texels.data() + (128 + 32) * 4), 16, 8, last.data());
  std::printf("    last level against the original: %.1f dB\n", Psnr(orig, last, 3));
  CHECK(Psnr(orig, last, 3) > 26.0);  // (the planar picture at its own size: 4 texels per block step, see above)
  // mip skip: one level off the top (2x), and never below whole BC7 blocks
  REQUIRE(texcache::Load(reader, *e, 16, 8, orig.data(), 1, img, note) == texcache::Use::Image);
  CHECK_EQ(img->w, 32u);
  CHECK_EQ(img->scale, 2u);
  CHECK_EQ(img->levels, 2u);
  CHECK_EQ(img->texels.size(), static_cast<std::size_t>((32 + 8) * 4));
  // made for another size: the PNG path
  CHECK(texcache::Load(reader, *e, 8, 8, orig.data(), 0, img, note) == texcache::Use::Png);
  // uncompressed variant
  reader.Close();
  const auto r2 = BuildIt(p, false);
  REQUIRE(r2.ok);
  CHECK_EQ(r2.rgba8, 1u);
  REQUIRE(reader.Open(texcache::CachePath(p.root)));
  REQUIRE(texcache::Load(reader, *reader.Find(hash), 16, 8, orig.data(), 0, img, note) == texcache::Use::Image);
  CHECK_EQ(img->format, 0u);
  CHECK(std::equal(rep.begin(), rep.end(), img->texels.begin()));  // (level 0 exactly the replacement)
}

TEST(stale_detection_and_incremental_rebuild) {
  Pack p;
  const auto a = Smooth(8, 8), b = Smooth(16, 4, 100);
  const std::uint64_t ha = p.Add(a, 8, 8, Enlarge(a, 8, 8, false), false);
  const std::uint64_t hb = p.Add(b, 16, 4, Enlarge(b, 16, 4, false), false, L"sub");
  texcache::Status s = texcache::Check(p.root);
  CHECK(!s.exists);
  CHECK_EQ(s.sources, 2u);
  REQUIRE(BuildIt(p).ok);
  s = texcache::Check(p.root);
  CHECK(s.valid);
  CHECK(s.upToDate);
  CHECK_EQ(s.current, 2u);
  // the pack changes: one replacement edited
  auto edited = Enlarge(a, 8, 8, false);
  edited[5] ^= 0x00FF00u;
  const fs::path fileA = p.root / L"replace" / texpack::DumpName(ha, 8, 8);
  texpack::WritePng(fileA.wstring(), 32, 32, ToFile(edited));
  fs::last_write_time(fileA, fs::last_write_time(fileA) + std::chrono::seconds(5));
  s = texcache::Check(p.root);
  CHECK(!s.upToDate);
  CHECK_EQ(s.current, 1u);
  {  // the game uses the unchanged entry only (the stamps differ for the other)
    texcache::Reader reader;
    REQUIRE(reader.Open(texcache::CachePath(p.root)));
    const auto sources = texcache::ScanReplace(p.root / L"replace");
    REQUIRE(sources.size() == 2);
    for (const auto& src : sources) CHECK_EQ(reader.Find(src.hash)->stamp == src.stamp, src.hash == hb);
  }
  const auto r = BuildIt(p);
  REQUIRE(r.ok);
  CHECK_EQ(r.reused, 1u);
  CHECK(texcache::Check(p.root).upToDate);
}

TEST(status_counts_entries_by_scale) {
  Pack p;
  const auto a = Smooth(8, 8), b = Smooth(16, 4, 100), c = Smooth(8, 16, 50);
  p.Add(a, 8, 8, Enlarge(a, 8, 8, false), false);
  p.Add(b, 16, 4, Enlarge(b, 16, 4, false), false);
  // a 2x replacement: the original's texels doubled
  std::vector<u32> two(16 * 32);
  for (u32 y = 0; y < 32; ++y)
    for (u32 x = 0; x < 16; ++x) two[y * 16 + x] = c[(y / 2) * 8 + x / 2];
  texpack::WritePng((p.root / L"replace" / texpack::DumpName(texpack::Hash(c.data(), 8, 16), 8, 16)).wstring(), 16, 32, ToFile(two));
  REQUIRE(BuildIt(p).ok);
  const texcache::Status s = texcache::Check(p.root);
  CHECK_EQ(s.byScale[1], 1u);
  CHECK_EQ(s.byScale[2], 2u);
  CHECK_EQ(s.byScale[3], 0u);
  CHECK_EQ(s.MainScale(), 4);
  CHECK_EQ(texcache::Status().MainScale(), 0);
}

TEST(old_encoder_version_is_rejected) {  // (encoder 1, before the wrap fix: not read at all)
  Pack p;
  const auto a = Smooth(8, 8);
  p.Add(a, 8, 8, Enlarge(a, 8, 8, false), false);
  REQUIRE(BuildIt(p).ok);
  const fs::path file = texcache::CachePath(p.root);
  {
    texcache::Reader reader;
    CHECK(reader.Open(file));
  }
  {
    std::fstream f(file, std::ios::in | std::ios::out | std::ios::binary);
    REQUIRE(f.good());
    f.seekp(static_cast<std::streamoff>(offsetof(texcache::Header, encoder)));
    const u32 old = 1;
    f.write(reinterpret_cast<const char*>(&old), sizeof old);
  }
  texcache::Reader reader;
  CHECK(!reader.Open(file));
}

namespace {
void Patch(const fs::path& file, std::uint64_t offset, const void* bytes, std::size_t n) {
  std::fstream f(file, std::ios::in | std::ios::out | std::ios::binary);
  f.seekp(static_cast<std::streamoff>(offset));
  f.write(static_cast<const char*>(bytes), static_cast<std::streamsize>(n));
}
std::string FileBytes(const fs::path& file) {
  std::ifstream f(file, std::ios::binary);
  return std::string(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
}
void SetVersions(const fs::path& file, u32 layout, u32 encoder) {
  Patch(file, offsetof(texcache::Header, version), &layout, 4);
  Patch(file, offsetof(texcache::Header, encoder), &encoder, 4);
}
}  // namespace

TEST(layout_1_file_still_loads_and_is_out_of_date) {
  Pack p;
  const auto a = Smooth(8, 8);
  const std::uint64_t h = p.Add(a, 8, 8, Enlarge(a, 8, 8, false), false);
  REQUIRE(BuildIt(p).ok);
  const fs::path file = texcache::CachePath(p.root);
  std::unique_ptr<texpack::Image> now, old;
  std::wstring note;
  {
    texcache::Reader r;
    REQUIRE(r.Open(file));
    CHECK(!r.outdated());
    CHECK_EQ(r.header().version, 2u);
    CHECK_EQ(r.header().encoder, 3u);
    REQUIRE(texcache::Load(r, *r.Find(h), 8, 8, a.data(), 0, now, note) == texcache::Use::Image);
  }
  SetVersions(file, 1, 2);  // as the released build writes it: no index checksum
  const std::uint64_t none = 0;
  Patch(file, offsetof(texcache::Header, reserved) + 8, &none, 8);
  const std::string before = FileBytes(file);
  {
    texcache::Reader r;
    REQUIRE(r.Open(file));
    CHECK(r.outdated());
    REQUIRE(texcache::Load(r, *r.Find(h), 8, 8, a.data(), 0, old, note) == texcache::Use::Image);
    CHECK(old->texels == now->texels);
  }
  const texcache::Status s = texcache::Check(p.root);
  CHECK(s.valid && s.outdated && !s.upToDate);
  CHECK_EQ(s.current, 1u);
  CHECK(FileBytes(file) == before);  // reading never converts
  // only the two known pairs
  const u32 pairs[3][2] = {{1, 3}, {2, 2}, {3, 3}};  // (layout, encoder)
  for (const auto& v : pairs) {
    SetVersions(file, v[0], v[1]);
    texcache::Reader r;
    CHECK(!r.Open(file));
  }
  SetVersions(file, 1, 2);
  const auto rebuilt = BuildIt(p);  // Prepare Textures: everything is made again
  REQUIRE(rebuilt.ok);
  CHECK_EQ(rebuilt.reused, 0u);
  const texcache::Status after = texcache::Check(p.root);
  CHECK(after.upToDate && !after.outdated);
}

TEST(damaged_index_is_refused) {
  Pack p;
  const auto a = Smooth(8, 8);
  p.Add(a, 8, 8, Enlarge(a, 8, 8, false), false);
  REQUIRE(BuildIt(p).ok);
  const fs::path file = texcache::CachePath(p.root);
  std::uint64_t indexOffset = 0;
  {
    texcache::Reader r;
    REQUIRE(r.Open(file));
    indexOffset = r.header().indexOffset;
  }
  const u32 width = 64;  // (a plausible value: only the checksum can tell)
  Patch(file, indexOffset + offsetof(texcache::IndexEntry, w), &width, 4);
  texcache::Reader r;
  CHECK(!r.Open(file));
}

TEST(interrupted_write_leaves_the_old_file) {
  Pack p;
  const auto a = Smooth(8, 8), b = Smooth(16, 4, 100);
  p.Add(a, 8, 8, Enlarge(a, 8, 8, false), false);
  REQUIRE(BuildIt(p).ok);
  const fs::path file = texcache::CachePath(p.root), part = file.wstring() + L".part";
  const std::string before = FileBytes(file);
  p.Add(b, 16, 4, Enlarge(b, 16, 4, false), false);
  {  // 1: stopped between two entries
    std::atomic<bool> cancel{false};
    texcache::BuildOptions o;
    o.texRoot = p.root;
    o.threads = 1;
    o.cancel = &cancel;
    o.progress = [&](u32, u32) { cancel = true; };
    CHECK(!texcache::Build(o).ok);
    CHECK(FileBytes(file) == before);
    CHECK(!fs::exists(part));
  }
  {  // 2: everything written, the rename refused
    const HANDLE held = CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    REQUIRE(held != INVALID_HANDLE_VALUE);
    CHECK(!BuildIt(p).ok);
    CloseHandle(held);
    CHECK(FileBytes(file) == before);
    CHECK(!fs::exists(part));
  }
  {  // 3: a killed process leaves its half-written file: ignored, then replaced
    std::ofstream(part, std::ios::binary) << before.substr(0, before.size() / 2);
    texcache::Reader r;
    REQUIRE(r.Open(file));
    r.Close();
    CHECK(FileBytes(file) == before);
    REQUIRE(BuildIt(p).ok);
    CHECK(!fs::exists(part));
    REQUIRE(r.Open(file));
    CHECK_EQ(r.header().count, 2u);
  }
}

TEST(hidden_colour_restored_ahead_and_alpha_reject) {
  Pack p;
  // the forest's dirt shoulder: half the texture has alpha 0 but a dirt colour the game draws
  std::vector<u32> dirt(8 * 8);
  for (u32 i = 0; i < dirt.size(); ++i) dirt[i] = (i % 8) < 4 ? Rgba(120, 90, 50, 0) : Rgba(200, 200, 200, 128);
  const std::uint64_t hd = p.Add(dirt, 8, 8, Enlarge(dirt, 8, 8, true), true);
  // another texture's picture under a hash: alpha nothing like the original's
  const auto solid = Smooth(8, 8);
  std::vector<u32> wrong = Enlarge(solid, 8, 8, false);
  for (u32& v : wrong) v &= 0x00FFFFFFu;
  const std::uint64_t hw = p.Add(solid, 8, 8, wrong, true);
  // the same dirt texture without a dump (the game has to check): another copy under a different hash
  std::vector<u32> dirt2 = dirt;
  dirt2[63] = Rgba(201, 200, 200, 128);
  const std::uint64_t hd2 = p.Add(dirt2, 8, 8, Enlarge(dirt2, 8, 8, true), false);
  const auto r = BuildIt(p);
  REQUIRE(r.ok);
  CHECK_EQ(r.checked, 2u);
  CHECK_EQ(r.restored, 1u);
  CHECK_EQ(r.rejected, 1u);
  texcache::Reader reader;
  REQUIRE(reader.Open(texcache::CachePath(p.root)));
  std::unique_ptr<texpack::Image> img;
  std::wstring note;
  const texcache::IndexEntry* e = reader.Find(hd);
  REQUIRE(e != nullptr);
  CHECK((e->flags & (texcache::kChecked | texcache::kRestored)) == (texcache::kChecked | texcache::kRestored));
  REQUIRE(texcache::Load(reader, *e, 8, 8, nullptr, 0, img, note) == texcache::Use::Image);
  std::vector<u32> l0(32 * 32);
  bc7::DecodeImage(reinterpret_cast<const std::uint8_t*>(img->texels.data()), 32, 32, l0.data());
  CHECK(std::abs(Ch(l0[33], 0) - 120) <= 6);  // (a hidden texel: dirt again, not black)
  CHECK(std::abs(Ch(l0[33], 1) - 90) <= 6);
  CHECK_EQ(l0[33] >> 24, 0u);
  // rejected ahead of time
  CHECK(texcache::Load(reader, *reader.Find(hw), 8, 8, solid.data(), 0, img, note) == texcache::Use::Rejected);
  // unchecked and needing the restore: the game loads the PNG (which restores it at full precision)
  e = reader.Find(hd2);
  REQUIRE(e != nullptr);
  CHECK(!(e->flags & texcache::kChecked));
  CHECK((e->flags & texcache::kZeroAlpha) != 0);
  CHECK(texcache::Load(reader, *e, 8, 8, dirt2.data(), 0, img, note) == texcache::Use::Png);
}

TEST(entries_blended_by_an_older_wrap_rule_use_their_png) {
  Pack p;
  // cut-out art: like colours at both sides, opaque at the right edge only (the speedometer's face)
  std::vector<u32> cut(32 * 32), whole(32 * 32);
  for (std::size_t i = 0; i < cut.size(); ++i) {
    const std::size_t x = i % 32, y = i / 32;
    const int v = x == 0 ? 0 : x == 31 ? 6 : x < 16 ? 20 : 120;
    cut[i] = Rgba(v, v, v, x >= 8 && y >= 8 && y < 24 ? 128 : 0);
    whole[i] = Rgba(v, v, v, y >= 8 && y < 16 ? 0 : 128);
  }
  const std::uint64_t hc = p.Add(cut, 32, 32, Enlarge(cut, 32, 32, false), true);
  const std::uint64_t hw = p.Add(whole, 32, 32, Enlarge(whole, 32, 32, false), true);
  REQUIRE(BuildIt(p).ok);
  texcache::Reader reader;
  REQUIRE(reader.Open(texcache::CachePath(p.root)));
  REQUIRE(reader.Find(hc) != nullptr && reader.Find(hw) != nullptr);
  std::unique_ptr<texpack::Image> img;
  std::wstring note;
  texcache::IndexEntry c = *reader.Find(hc), w = *reader.Find(hw);
  CHECK((c.flags & texcache::kWrapRule3) != 0);
  CHECK(texcache::Load(reader, c, 32, 32, cut.data(), 0, img, note) == texcache::Use::Image);
  constexpr std::uint8_t kOld = texcache::kChecked | texcache::kRestored | texcache::kZeroAlpha;
  constexpr std::uint8_t kOld2 = kOld | texcache::kWrapRule2;
  for (const std::uint8_t flags : {kOld, kOld2}) {  // (as an earlier version prepared them)
    c.flags = w.flags = flags;
    CHECK(texcache::Load(reader, c, 32, 32, cut.data(), 0, img, note) == texcache::Use::Png);
    CHECK(texcache::Load(reader, w, 32, 32, whole.data(), 0, img, note) == texcache::Use::Image);  // (the rule is the same for it)
  }
}

TEST(png_in_place_of_a_checked_entry_keeps_the_hidden_colours) {
  Pack p;
  // opaque art at the right edge only (the old rules blended it), with its own colour (more blue) under the transparent texels
  std::vector<u32> art(32 * 32);
  for (std::size_t i = 0; i < art.size(); ++i) {
    const std::size_t x = i % 32, y = i / 32;
    const int v = x == 0 ? 0 : x == 31 ? 6 : x < 16 ? 20 : 120;
    art[i] = x >= 8 && y >= 8 && y < 24 ? Rgba(v, v, v, 128) : Rgba(v, v, v + 60, 0);
  }
  const std::uint64_t h = p.Add(art, 32, 32, Enlarge(art, 32, 32, false), true);
  REQUIRE(BuildIt(p).ok);
  texcache::Reader reader;
  REQUIRE(reader.Open(texcache::CachePath(p.root)));
  auto* e = const_cast<texcache::IndexEntry*>(reader.Find(h));  // (the reader's own index, not a const object)
  REQUIRE(e != nullptr);
  e->flags = texcache::kChecked | texcache::kRestored | texcache::kZeroAlpha;  // (as an earlier version prepared it)
  const std::wstring png = (p.root / L"replace" / texpack::DumpName(h, 32, 32)).wstring();
  // (the last level is the texture's own size, whatever levels the load dropped)
  const auto hidden = [&](const std::unique_ptr<texpack::Image>& i) { return i->texels[i->texels.size() - 32 * 32 + 7 * 32 + 20]; };
  const auto checked = texpack::LoadReplacement(h, png, 32, 32, art.data(), &reader, e->stamp);
  REQUIRE(checked != nullptr);
  CHECK_EQ(hidden(checked), Rgba(120, 120, 180, 0));
  const auto plain = texpack::LoadReplacement(h, png, 32, 32, art.data());  // (no prepared entry: bled, as before)
  REQUIRE(plain != nullptr);
  CHECK_EQ(hidden(plain), Rgba(120, 120, 120, 0));
}

// The builder must remake what an older rule restored: entries without kWrapRule3 (flag 64).
TEST(restored_entries_without_the_alpha_test_flag_are_made_again) {
  Pack p;
  std::vector<u32> dirt(8 * 8);
  for (u32 i = 0; i < dirt.size(); ++i) dirt[i] = (i % 8) < 4 ? Rgba(120, 90, 50, 0) : Rgba(200, 200, 200, 128);
  const std::uint64_t hd = p.Add(dirt, 8, 8, Enlarge(dirt, 8, 8, true), true);  // (restored)
  const auto a = Smooth(8, 8);
  p.Add(a, 8, 8, Enlarge(a, 8, 8, false), true);  // (not restored: the older rule changed nothing in it)
  REQUIRE(BuildIt(p).ok);
  const fs::path file = texcache::CachePath(p.root);
  {  // the flag taken off both entries, as an earlier version wrote them
    std::fstream f(file, std::ios::in | std::ios::out | std::ios::binary);
    texcache::Header header{};
    f.read(reinterpret_cast<char*>(&header), sizeof header);
    std::vector<texcache::IndexEntry> index(header.count);
    const auto bytes = static_cast<std::streamsize>(index.size() * sizeof(texcache::IndexEntry));
    f.seekg(static_cast<std::streamoff>(header.indexOffset));
    f.read(reinterpret_cast<char*>(index.data()), bytes);
    for (auto& e : index) e.flags = static_cast<std::uint8_t>(e.flags & ~texcache::kWrapRule3);
    f.seekp(static_cast<std::streamoff>(header.indexOffset));
    f.write(reinterpret_cast<const char*>(index.data()), bytes);
    header.reserved[1] = texpack::Hash(reinterpret_cast<const std::uint32_t*>(index.data()), static_cast<std::uint32_t>(bytes / 4), 1);  // (layout 2 checks its index)
    f.seekp(0);
    f.write(reinterpret_cast<const char*>(&header), sizeof header);
    REQUIRE(f.good());
  }
  const auto r = BuildIt(p);
  REQUIRE(r.ok);
  CHECK_EQ(r.reused, 1u);
  texcache::Reader reader;
  REQUIRE(reader.Open(file));
  CHECK((reader.Find(hd)->flags & texcache::kWrapRule3) != 0);
}

TEST(damage_and_cancel) {
  Pack p;
  const auto a = Smooth(8, 8);
  const std::uint64_t ha = p.Add(a, 8, 8, Enlarge(a, 8, 8, false), false);
  const fs::path file = texcache::CachePath(p.root);
  std::atomic<bool> cancel{true};
  texcache::BuildOptions o;
  o.texRoot = p.root;
  o.cancel = &cancel;
  CHECK(!texcache::Build(o).ok);
  CHECK(!fs::exists(file));
  CHECK(!fs::exists(file.wstring() + L".part"));
  REQUIRE(BuildIt(p).ok);
  texcache::Reader reader;
  REQUIRE(reader.Open(file));
  const texcache::IndexEntry e = *reader.Find(ha);
  reader.Close();
  {  // a flipped byte in the data: the checksum sends the load to the PNG
    std::fstream f(file, std::ios::in | std::ios::out | std::ios::binary);
    f.seekp(static_cast<std::streamoff>(e.offset + 3));
    f.put('\x5A');
  }
  REQUIRE(reader.Open(file));
  std::unique_ptr<texpack::Image> img;
  std::wstring note;
  CHECK(texcache::Load(reader, *reader.Find(ha), 8, 8, a.data(), 0, img, note) == texcache::Use::Png);
  reader.Close();
  fs::resize_file(file, fs::file_size(file) - 10);  // truncated: not opened at all
  CHECK(!reader.Open(file));
}

// The cache entry against the same replacement prepared in memory (RGBA8 compares the texels, BC7 their encoding).
TEST(png_path_and_cache_give_the_same_texels) {
  Pack p;
  std::vector<u32> cut(16 * 8), dirt(16 * 8);  // a cut-out over black, and hidden dirt the upscaled copy lost
  for (u32 i = 0; i < cut.size(); ++i) {
    cut[i] = (i % 16) < 5 ? Rgba(0, 0, 0, 0) : Rgba(40 + static_cast<int>(i % 16) * 9, 180, 60, 128);
    dirt[i] = (i % 16) < 8 ? Rgba(120, 90, 50, 0) : Rgba(200, 200, 200, 128);
  }
  const auto solid = Smooth(16, 8);
  struct Case { const std::vector<u32>* original; std::vector<u32> replacement; std::uint64_t hash; };
  Case cases[3] = {{&cut, Enlarge(cut, 16, 8, false), 0}, {&dirt, Enlarge(dirt, 16, 8, true), 0}, {&solid, Enlarge(solid, 16, 8, false), 0}};
  for (Case& c : cases) c.hash = p.Add(*c.original, 16, 8, c.replacement, true);
  for (const bool bc7 : {false, true}) {
    std::error_code ec;
    fs::remove(texcache::CachePath(p.root), ec);  // (this test's own file: nothing reused)
    REQUIRE(BuildIt(p, bc7).ok);
    texcache::Reader reader;
    REQUIRE(reader.Open(texcache::CachePath(p.root)));
    for (const Case& c : cases) {
      texpack::Image made;  // the replacement prepared as the builder does it: never bled
      made.w = 64;
      made.h = 32;
      made.scale = 4;
      made.texels = c.replacement;
      REQUIRE(!texpack::PrepareReplacement(made, c.original->data(), true, false).rejected);
      std::unique_ptr<texpack::Image> fromCache;
      std::wstring note;
      const texcache::IndexEntry* e = reader.Find(c.hash);
      REQUIRE(e != nullptr);
      REQUIRE(texcache::Load(reader, *e, 16, 8, c.original->data(), 0, fromCache, note) == texcache::Use::Image);
      std::vector<u32> expected = made.texels;
      if (bc7) {  // the cache holds exactly the encoding of what the preparation makes
        expected.clear();
        std::size_t at = 0;
        for (u32 l = 0; l < made.levels; ++l) {
          const u32 lw = made.w >> l, lh = made.h >> l;
          std::vector<u32> blocks(texcache::LevelWords(texcache::kBc7, made.w, made.h, l));
          bc7::EncodeImage(made.texels.data() + at, lw, lh, reinterpret_cast<std::uint8_t*>(blocks.data()));
          expected.insert(expected.end(), blocks.begin(), blocks.end());
          at += static_cast<std::size_t>(lw) * lh;
        }
      }
      CHECK(fromCache->texels == expected);
    }
  }
}

// A pack that kept the colour under alpha 0 (the game draws it): the builder stores it as it is, checked or not, and the
// entry is served from the cache.
TEST(cache_keeps_the_colour_under_transparent_texels) {
  Pack p;
  std::vector<u32> checked(8 * 8);
  for (u32 i = 0; i < checked.size(); ++i) checked[i] = (i % 8) < 4 ? Rgba(120, 90, 50, 0) : Rgba(200, 200, 200, 128);
  std::vector<u32> unchecked = checked;
  unchecked[63] = Rgba(201, 200, 200, 128);  // (another hash)
  const std::uint64_t hc = p.Add(checked, 8, 8, Enlarge(checked, 8, 8, false), true);
  const std::uint64_t hu = p.Add(unchecked, 8, 8, Enlarge(unchecked, 8, 8, false), false);
  REQUIRE(BuildIt(p, false).ok);
  texcache::Reader reader;
  REQUIRE(reader.Open(texcache::CachePath(p.root)));
  const struct { std::uint64_t hash; const std::vector<u32>* original; } cases[2] = {{hc, &checked}, {hu, &unchecked}};
  for (const auto& c : cases) {
    const texcache::IndexEntry* e = reader.Find(c.hash);
    REQUIRE(e != nullptr);
    std::unique_ptr<texpack::Image> img;
    std::wstring note;
    REQUIRE(texcache::Load(reader, *e, 8, 8, c.original->data(), 0, img, note) == texcache::Use::Image);
    const std::vector<u32> rep = Enlarge(*c.original, 8, 8, false);
    REQUIRE(img->texels.size() >= rep.size());
    CHECK(std::equal(rep.begin(), rep.end(), img->texels.begin()));  // (level 0, hidden colour included)
  }
}

// Layout 1 has no index checksum: offsets and sizes whose sums wrap around must not pass the bounds checks.
TEST(layout_1_offsets_that_wrap_around_are_refused) {
  Pack p;
  const auto a = Smooth(8, 8);
  p.Add(a, 8, 8, Enlarge(a, 8, 8, false), false);
  REQUIRE(BuildIt(p).ok);
  const fs::path file = texcache::CachePath(p.root);
  std::uint64_t indexOffset = 0;
  {
    texcache::Reader r;
    REQUIRE(r.Open(file));
    indexOffset = r.header().indexOffset;
  }
  SetVersions(file, 1, 2);
  const std::string good = FileBytes(file);
  const auto entry = [&](std::uint64_t offset, std::uint64_t bytes) {
    Patch(file, indexOffset + offsetof(texcache::IndexEntry, offset), &offset, 8);
    Patch(file, indexOffset + offsetof(texcache::IndexEntry, bytes), &bytes, 8);
    texcache::Reader r;
    return r.Open(file);
  };
  const std::uint64_t top = ~std::uint64_t{0};
  CHECK(!entry(top - 15, 32));  // the offset near the top: the sum is 16
  CHECK(!entry(64, top - 32));  // a huge size: the sum is 31
  std::ofstream(file, std::ios::binary | std::ios::trunc) << good;  // (this test's own file, put back)
  // the index: a count whose size wraps the offset back to the file's length
  const u32 count = 0xFFFFFFFFu;
  const std::uint64_t wrapped = static_cast<std::uint64_t>(good.size()) - static_cast<std::uint64_t>(count) * sizeof(texcache::IndexEntry);
  Patch(file, offsetof(texcache::Header, count), &count, 4);
  Patch(file, offsetof(texcache::Header, indexOffset), &wrapped, 8);
  texcache::Reader r;
  CHECK(!r.Open(file));
}

// A crop picture (12x12, not a power of two) padded to its GS texture: past the edge comes the last column / row, not the last
// block (which would bring back the texel four columns in).
TEST(crop_picture_is_padded_with_its_last_column_and_row) {
  Pack p;
  std::vector<u32> rep(48 * 48), orig(12 * 12);
  for (int y = 0; y < 48; ++y)
    for (int x = 0; x < 48; ++x) rep[y * 48 + x] = Rgba(x * 5, y * 5, 60, 128);
  for (int y = 0; y < 12; ++y)
    for (int x = 0; x < 12; ++x) orig[y * 12 + x] = Rgba(x * 20 + 8, y * 20 + 8, 60, 128);
  const std::uint64_t h = p.Add(orig, 12, 12, rep, false);
  REQUIRE(BuildIt(p).ok);
  texcache::Reader reader;
  REQUIRE(reader.Open(texcache::CachePath(p.root)));
  const texcache::IndexEntry* e = reader.Find(h);
  REQUIRE(e != nullptr);
  CHECK_EQ(e->format, texcache::kBc7);
  CHECK((e->flags & texcache::kEdgeBlocks) != 0);
  const fs::path png = p.root / L"replace" / texpack::DumpName(h, 12, 12);
  for (const u32 skip : {0u, 1u}) {
    const auto truth = texpack::LoadReplacement(h, png.wstring(), 12, 12, orig.data());  // RGBA: padded texel by texel
    REQUIRE(truth != nullptr);
    texpack::DropTopLevels(*truth, skip);
    texpack::PadToFull(*truth, 16, 16);
    std::unique_ptr<texpack::Image> img;
    std::wstring note;
    REQUIRE(texcache::Load(reader, *e, 12, 12, orig.data(), skip, img, note) == texcache::Use::Image);
    texpack::PadToFull(*img, 16, 16);
    REQUIRE(img->levels == truth->levels && img->w == truth->w && img->h == truth->h);
    std::size_t at = 0, blockAt = 0;
    for (u32 l = 0; l < img->levels; ++l) {
      const u32 lw = img->w >> l, lh = img->h >> l, pw = lw / 4 * 3, ph = lh / 4 * 3;  // (the picture: 12 of 16)
      std::vector<u32> got(static_cast<std::size_t>(lw) * lh);
      bc7::DecodeImage(reinterpret_cast<const std::uint8_t*>(img->texels.data() + blockAt), lw, lh, got.data());
      int worst = 0;
      for (u32 y = 0; y < lh; ++y)
        for (u32 x = 0; x < lw; ++x)
          if (x >= pw || y >= ph)
            for (int c = 0; c < 4; ++c) worst = std::max(worst, std::abs(Ch(got[y * lw + x], c) - Ch(truth->texels[at + y * lw + x], c)));
      CHECK(worst <= 8);
      at += static_cast<std::size_t>(lw) * lh;
      blockAt += texcache::LevelWords(texcache::kBc7, img->w, img->h, l);
    }
    CHECK_EQ(img->texels.size(), blockAt);
  }
  // a power-of-two picture carries none
  const auto solid = Smooth(8, 8);
  const std::uint64_t hs = p.Add(solid, 8, 8, Enlarge(solid, 8, 8, false), false);
  reader.Close();
  REQUIRE(BuildIt(p).ok);
  REQUIRE(reader.Open(texcache::CachePath(p.root)));
  CHECK((reader.Find(hs)->flags & texcache::kEdgeBlocks) == 0);
}

TEST(folder_precedence_user_over_disc_over_auto_and_method_filter) {  // ADR 0026
  Pack p;
  std::error_code ec;
  fs::create_directories(p.root / L"replace" / L"disc", ec);
  fs::create_directories(p.root / L"replace" / L"auto", ec);
  const auto a = Smooth(8, 8), b = Smooth(8, 8, 90);
  const std::uint64_t h = texpack::Hash(a.data(), 8, 8);
  const std::wstring name = texpack::DumpName(h, 8, 8);
  const auto put = [&](const wchar_t* sub, const std::vector<u32>& img) { texpack::WritePng((p.root / L"replace" / sub / name).wstring(), 32, 32, ToFile(img)); };
  put(L"auto", Enlarge(a, 8, 8, false));
  auto only = texcache::ScanReplace(p.root / L"replace");
  REQUIRE(only.size() == 1);
  CHECK_EQ(only[0].rank, texcache::kRankAuto);
  put(L"disc", Enlarge(b, 8, 8, false));
  only = texcache::ScanReplace(p.root / L"replace");
  REQUIRE(only.size() == 1);
  CHECK_EQ(only[0].rank, texcache::kRankDisc);  // disc beats auto, wherever the scan meets them
  put(L"sub", Enlarge(a, 8, 8, false));         // the player's own folder
  only = texcache::ScanReplace(p.root / L"replace");
  REQUIRE(only.size() == 1);
  CHECK_EQ(only[0].rank, texcache::kRankUser);
  // archived files never count, in any depth or case (else they pass for the player's own and hide the new ones)
  fs::remove(p.root / L"replace" / L"sub" / name, ec);  // (this test's own file)
  fs::create_directories(p.root / L"replace" / L"_to_delete" / L"4x", ec);
  fs::create_directories(p.root / L"replace" / L"sub" / L"_To_Delete", ec);
  put(L"_to_delete\\4x", Enlarge(a, 8, 8, false));
  put(L"sub\\_To_Delete", Enlarge(a, 8, 8, false));
  only = texcache::ScanReplace(p.root / L"replace");
  REQUIRE(only.size() == 1);
  CHECK_EQ(only[0].rank, texcache::kRankDisc);
  put(L"sub", Enlarge(a, 8, 8, false));
  // the method's filter: disc skips auto, real time skips disc; the player's files always stay
  CHECK_EQ(static_cast<int>(texcache::ScanReplace(p.root / L"replace", 1u << texcache::kRankAuto)[0].rank), static_cast<int>(texcache::kRankUser));
  fs::remove(p.root / L"replace" / L"sub" / name, ec);  // (this test's own file)
  CHECK_EQ(static_cast<int>(texcache::ScanReplace(p.root / L"replace", 1u << texcache::kRankAuto)[0].rank), static_cast<int>(texcache::kRankDisc));
  CHECK_EQ(static_cast<int>(texcache::ScanReplace(p.root / L"replace", 1u << texcache::kRankDisc)[0].rank), static_cast<int>(texcache::kRankAuto));
  CHECK(texcache::ScanReplace(p.root / L"replace", (1u << texcache::kRankDisc) | (1u << texcache::kRankAuto)).empty());
  CHECK_EQ(texcache::RankOf(fs::path(L"Disc") / name), texcache::kRankDisc);
  CHECK_EQ(texcache::RankOf(fs::path(name)), texcache::kRankUser);
}

TEST(originals_are_found_in_the_disc_folder) {  // the launcher's extraction (textures\disc) checks replacements like a dump does
  Pack p;
  std::error_code ec;
  const auto original = Smooth(8, 8, 0);  // transparent
  const std::uint64_t h = p.Add(original, 8, 8, Enlarge(Smooth(8, 8, 128), 8, 8, false), false);  // an opaque replacement: wrong alpha
  REQUIRE(BuildIt(p).ok);
  texcache::Reader r;
  REQUIRE(r.Open(texcache::CachePath(p.root)));
  CHECK((r.Find(h)->flags & texcache::kRejected) == 0);  // (no original anywhere: nothing to check against)
  r.Close();
  fs::create_directories(p.root / L"disc", ec);
  texpack::WritePng((p.root / L"disc" / texpack::DumpName(h, 8, 8)).wstring(), 8, 8, ToFile(original));
  REQUIRE(BuildIt(p).ok);
  texcache::Reader r2;
  REQUIRE(r2.Open(texcache::CachePath(p.root)));
  CHECK((r2.Find(h)->flags & texcache::kRejected) != 0);
}

TEST(upscaler_profile_and_entry_categories) {  // ADR 0037: the header records the (ui, world) pair, the entries their category + slot
  Pack p;
  const auto a = Smooth(8, 8), b = Smooth(16, 4, 100);
  const std::uint64_t ha = p.Add(a, 8, 8, Enlarge(a, 8, 8, false), false);
  const std::uint64_t hb = p.Add(b, 16, 4, Enlarge(b, 16, 4, false), false);
  // a cache made before the profile existed: reserved words are zero and it reads as the Standard profile, up to date
  REQUIRE(BuildIt(p).ok);
  {
    texcache::Reader r;
    REQUIRE(r.Open(texcache::CachePath(p.root)));
    CHECK_EQ(r.header().reserved[0], 0ull);
    for (const texcache::IndexEntry& e : r.entries()) CHECK(!texcache::EntryIsUi(e) && texcache::EntrySlot(e) == 0u);
  }
  CHECK(texcache::Check(p.root).upToDate);
  CHECK_EQ(texcache::GeneratedProfile(p.root), 0ull);
  CHECK_EQ(texcache::ProfileHash(""), 0ull);
  // a pair other than Standard: ui.txt lists the UI textures; the header and the entries carry the profile
  const std::string canon = "pair;ui=realesrgan-x4plus@0.2.5.0;world=builtin";
  const std::uint64_t profile = texcache::ProfileHash(canon);
  CHECK(profile != 0 && profile != texcache::ProfileHash(canon + "x"));
  std::error_code ec;
  fs::create_directories(p.root / L"replace" / L"disc", ec);
  if (std::FILE* f = _wfopen((p.root / L"replace" / L"disc" / L"ui.txt").c_str(), L"wb")) {
    std::fprintf(f, "%016llX\n", static_cast<unsigned long long>(ha));
    std::fclose(f);
  }
  texcache::BuildOptions o;
  o.texRoot = p.root;
  o.threads = 2;
  o.profile = profile;
  o.uiSlot = 1;
  o.worldSlot = 3;
  REQUIRE(texcache::Build(o).ok);
  {
    texcache::Reader r;
    REQUIRE(r.Open(texcache::CachePath(p.root)));
    CHECK_EQ(r.header().reserved[0], profile);
    const texcache::IndexEntry* ea = r.Find(ha);
    const texcache::IndexEntry* eb = r.Find(hb);
    REQUIRE(ea && eb);
    CHECK(texcache::EntryIsUi(*ea) && texcache::EntrySlot(*ea) == 1u);
    CHECK(!texcache::EntryIsUi(*eb) && texcache::EntrySlot(*eb) == 3u);
  }
  // up to date only while generated.ini records the same profile (the launcher writes it after the build)
  CHECK(!texcache::Check(p.root).upToDate);  // the folder still says Standard: a pair change means "not up to date"
  if (std::FILE* f = _wfopen((p.root / L"replace" / L"disc" / L"generated.ini").c_str(), L"wb")) {
    std::fprintf(f, "[generated]\nscale=4\ncount=2\nprofile=%016llx\n", static_cast<unsigned long long>(profile));
    std::fclose(f);
  }
  CHECK_EQ(texcache::GeneratedProfile(p.root), profile);
  CHECK(texcache::Check(p.root).upToDate);
  // an entry's reserved word keeps the two fields apart
  const std::uint32_t word = texcache::MakeEntryReserved(true, 5);
  texcache::IndexEntry e{};
  e.reserved = word;
  CHECK(texcache::EntryIsUi(e) && texcache::EntrySlot(e) == 5u);
  e.reserved = texcache::MakeEntryReserved(false, 255);
  CHECK(!texcache::EntryIsUi(e) && texcache::EntrySlot(e) == 255u);
}

MINITEST_MAIN()
