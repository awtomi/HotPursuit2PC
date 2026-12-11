// branding::Extract on a SYNTHETIC disc (a generated Z fileset with two made-up texture packs: no game data anywhere).
#include <process.h>

#include <fstream>
#include <sstream>

#include "branding.h"
#include "hp2/zdir.h"
#include "minitest.h"
#include "testkit.h"

namespace fs = std::filesystem;
using testkit::SynthTex;

namespace {
// Under .cache\scratch\branding\<pid> (never the system temp), emptied first.
fs::path Scratch(const char* name) {
  fs::path p = fs::path(HP2_SOURCE_DIR) / ".cache" / "scratch" / "branding" / std::to_string(_getpid()) / name;
  std::error_code ec;
  fs::remove_all(p, ec);
  fs::create_directories(p);
  return p;
}

// GLOBALB.BUN holds the "logo" (64x32 CT32), FRONTB.BUN the "background" (64x64 CT32). Random texels, random alpha.
void MakeDisc(const fs::path& root, bool withHero = true) {
  const SynthTex logo{"NFS_LOGO_ALPHA", 64, 32, 6, 5, 0x00, testkit::pattern(64 * 32 * 4, 1), {}};
  const SynthTex hero{"SPEED_TREE_BG", 64, 64, 6, 6, 0x00, testkit::pattern(64 * 64 * 4, 2), {}};
  std::vector<testkit::SynthRecord> recs{{hp2::name_hash("GLOBAL\\GLOBALB.BUN"), testkit::make_tpk({logo}, 40)},
                                         {hp2::name_hash("GLOBAL\\HUDTEX.BIN"), testkit::pattern(300, 3)}};
  if (withHero) recs.push_back({hp2::name_hash("FRONTEND\\FRONTB.BUN"), testkit::make_tpk({hero}, 40)});
  testkit::write_synthetic_fileset(root, recs);
}

std::string Slurp(const fs::path& f) {
  std::ifstream in(f, std::ios::binary);
  std::ostringstream o;
  o << in.rdbuf();
  return o.str();
}
std::uint32_t PngWidth(const std::string& png) {  // IHDR width, big endian at byte 16
  if (png.size() < 24 || png.compare(1, 3, "PNG") != 0) return 0;
  std::uint32_t w = 0;
  for (int i = 16; i < 20; ++i) w = (w << 8) | static_cast<unsigned char>(png[static_cast<std::size_t>(i)]);
  return w;
}
std::uint32_t PngHeight(const std::string& png) {
  if (png.size() < 24) return 0;
  std::uint32_t h = 0;
  for (int i = 20; i < 24; ++i) h = (h << 8) | static_cast<unsigned char>(png[static_cast<std::size_t>(i)]);
  return h;
}
}  // namespace

TEST(branding_extracts_upscales_and_writes_a_manifest) {
  const fs::path base = Scratch("extract"), disc = base / "disc", out = base / "out" / "branding";
  MakeDisc(disc);
  launcher::Progress pr;
  CHECK(!branding::Available(out));
  const branding::Outcome o = branding::Extract(disc, out, pr);
  REQUIRE(o.result == branding::Result::Done);
  CHECK(branding::Available(out));
  const std::string logo = Slurp(out / branding::LogoFile()), hero = Slurp(out / branding::HeroFile());
  CHECK_EQ(PngWidth(logo), 64u * branding::kScale);
  CHECK_EQ(PngHeight(logo), 32u * branding::kScale);
  CHECK_EQ(PngWidth(hero), 64u * branding::kScale);
  CHECK_EQ(PngHeight(hero), 64u * branding::kScale);
  const std::string m = Slurp(out / branding::ManifestFile());
  CHECK(m.find("tool=hp2-branding 3") != std::string::npos);
  CHECK(m.find("logo.source=GLOBAL\\GLOBALB.BUN:NFS_LOGO_ALPHA") != std::string::npos);
  CHECK(m.find("hero.source=FRONTEND\\FRONTB.BUN:SPEED_TREE_BG") != std::string::npos);
  CHECK(m.find("logo.size=256x128") != std::string::npos);
  CHECK(m.find("src_fnv64=") != std::string::npos);
  CHECK(!fs::exists(out / L"title-logo.png.part"));  // (written through a temp name and renamed)
  CHECK(pr.fraction == 1.0);
  std::error_code ec;
  fs::remove_all(base, ec);
}

TEST(branding_is_idempotent_and_force_makes_it_again) {
  const fs::path base = Scratch("idem"), disc = base / "disc", out = base / "branding";
  MakeDisc(disc);
  launcher::Progress pr;
  REQUIRE(branding::Extract(disc, out, pr).result == branding::Result::Done);
  const auto t0 = fs::last_write_time(out / branding::LogoFile());
  const std::string m0 = Slurp(out / branding::ManifestFile());
  REQUIRE(branding::Extract(disc, out, pr).result == branding::Result::UpToDate);
  CHECK(fs::last_write_time(out / branding::LogoFile()) == t0);  // nothing was written
  CHECK(Slurp(out / branding::ManifestFile()) == m0);
  REQUIRE(branding::Extract(disc, out, pr, true).result == branding::Result::Done);
  CHECK(Slurp(out / branding::ManifestFile()) == m0);  // same disc, same manifest
  // A different disc (the hero record moved: one more file before it) is another source: made again.
  MakeDisc(disc);
  testkit::write_synthetic_fileset(disc, {{hp2::name_hash("GLOBAL\\GLOBALB.BUN"), testkit::make_tpk({SynthTex{"NFS_LOGO_ALPHA", 64, 32, 6, 5, 0x00, testkit::pattern(64 * 32 * 4, 1), {}}}, 40)},
                                          {hp2::name_hash("GLOBAL\\HUDTEX.BIN"), testkit::pattern(5000, 3)},
                                          {hp2::name_hash("FRONTEND\\FRONTB.BUN"), testkit::make_tpk({SynthTex{"SPEED_TREE_BG", 64, 64, 6, 6, 0x00, testkit::pattern(64 * 64 * 4, 2), {}}}, 40)}});
  CHECK(branding::Extract(disc, out, pr).result == branding::Result::Done);
  // A missing PNG also triggers a rebuild.
  std::error_code ec;
  fs::remove(out / branding::HeroFile(), ec);
  CHECK(!branding::Available(out));
  CHECK(branding::Extract(disc, out, pr).result == branding::Result::Done);
  fs::remove_all(base, ec);
}

TEST(branding_reports_missing_disc_and_missing_art) {
  const fs::path base = Scratch("missing");
  launcher::Progress pr;
  CHECK(branding::Extract(base / "nope", base / "out", pr).result == branding::Result::NoDisc);
  MakeDisc(base / "nohero", false);
  CHECK(branding::Extract(base / "nohero", base / "out", pr).result == branding::Result::MissingArt);
  CHECK(!branding::Available(base / "out"));  // nothing half-written counts as available
  testkit::write_synthetic_fileset(base / "wrongtex", {{hp2::name_hash("GLOBAL\\GLOBALB.BUN"), testkit::make_tpk({SynthTex{"OTHER", 64, 32, 6, 5, 0x00, testkit::pattern(64 * 32 * 4, 1), {}}}, 40)},
                                                       {hp2::name_hash("FRONTEND\\FRONTB.BUN"), testkit::make_tpk({SynthTex{"OTHER", 64, 64, 6, 6, 0x00, testkit::pattern(64 * 64 * 4, 2), {}}}, 40)}});
  CHECK(branding::Extract(base / "wrongtex", base / "out", pr).result == branding::Result::MissingArt);
  std::error_code ec;
  fs::remove_all(base, ec);
}

TEST(branding_honours_cancel) {
  const fs::path base = Scratch("cancel"), disc = base / "disc", out = base / "out";
  MakeDisc(disc);
  launcher::Progress pr;
  pr.cancel = true;
  CHECK(branding::Extract(disc, out, pr).result == branding::Result::Cancelled);
  CHECK(!branding::Available(out));
  std::error_code ec;
  fs::remove_all(base, ec);
}

TEST(branding_writes_a_multi_size_icon_next_to_the_artwork) {
  const fs::path base = Scratch("icon"), disc = base / "disc", out = base / "branding";
  MakeDisc(disc);
  launcher::Progress pr;
  CHECK(!branding::IconAvailable(out));
  REQUIRE(branding::Extract(disc, out, pr).result == branding::Result::Done);
  CHECK(branding::IconAvailable(out));
  const std::string ico = Slurp(out / branding::IconFile());
  REQUIRE(ico.size() > 22);
  CHECK_EQ(static_cast<unsigned char>(ico[2]), 1u);   // type: icon
  CHECK_EQ(static_cast<unsigned char>(ico[4]), 8u);   // eight sizes
  const std::size_t last = 6 + 16 * 7;                // the 256 px entry
  CHECK_EQ(static_cast<unsigned char>(ico[last]), 0u);
  std::uint32_t off = 0;
  for (int i = 3; i >= 0; --i) off = (off << 8) | static_cast<unsigned char>(ico[last + 12 + static_cast<std::size_t>(i)]);
  REQUIRE(off + 8 < ico.size());
  CHECK(ico.compare(off + 1, 3, "PNG") == 0);          // the 256 px image is a real PNG (WIC)
  CHECK(Slurp(out / branding::ManifestFile()).find("icon=hp2.ico") != std::string::npos);
  CHECK(!fs::exists(out / L"hp2.ico.part"));
  std::error_code ec;
  fs::remove_all(base, ec);
}

TEST(branding_compose_icon_sizes_tile_and_chevron_fallback) {
  // A grey 64x16 "logo" with an opaque body; no coloured pixels: the accent is the launcher's orange.
  std::vector<std::uint8_t> logo(64 * 16 * 4, 0);
  for (int y = 4; y < 12; ++y)
    for (int x = 4; x < 60; ++x) {
      auto* p = &logo[(static_cast<std::size_t>(y) * 64 + x) * 4];
      p[0] = p[1] = p[2] = 200;
      p[3] = 255;
    }
  const auto icons = branding::ComposeIcon(logo, 64, 16);
  REQUIRE(icons.size() == 8u);
  const int want[] = {16, 20, 24, 32, 40, 48, 64, 256};
  for (std::size_t i = 0; i < 8; ++i) {
    CHECK_EQ(icons[i].size, want[i]);
    CHECK_EQ(icons[i].rgba.size(), static_cast<std::size_t>(want[i]) * want[i] * 4);
    CHECK(icons[i].rgba[3] < 80);                                          // the tile's corner is rounded away
    const std::size_t mid = (static_cast<std::size_t>(want[i]) / 2 * want[i] + want[i] / 2) * 4;
    CHECK(icons[i].rgba[mid + 3] > 200);                                    // the middle is solid
  }
  // 16 px: the chevron emblem is orange on the steel tile (red clearly above blue at the emblem's first stroke).
  const auto& s16 = icons[0];
  bool orange = false;
  for (std::size_t i = 0; i < 16u * 16u; ++i)
    if (s16.rgba[i * 4] > 200 && s16.rgba[i * 4 + 2] < 60 && s16.rgba[i * 4 + 3] > 200) orange = true;
  CHECK(orange);
  // 64 px: the grey logo shows (light pixels) and the amber line sits below it.
  const auto& s64 = icons[6];
  bool light = false, amber = false;
  for (std::size_t i = 0; i < 64u * 64u; ++i) {
    const auto* p = &s64.rgba[i * 4];
    if (p[0] > 170 && p[1] > 170 && p[2] > 170) light = true;
    if (p[0] > 200 && p[2] < 60 && p[3] > 200) amber = true;
  }
  CHECK(light);
  CHECK(amber);
  CHECK(branding::ComposeIcon({}, 0, 0).empty());
}

TEST(branding_compose_icon_legible_at_small_sizes) {
  // Same grey strip; every frame must show something big: solid badge, amber border all around, light glyph pixels, no empty frame.
  std::vector<std::uint8_t> logo(64 * 16 * 4, 0);
  for (int y = 4; y < 12; ++y)
    for (int x = 4; x < 60; ++x) {
      auto* p = &logo[(static_cast<std::size_t>(y) * 64 + x) * 4];
      p[0] = p[1] = p[2] = 200;
      p[3] = 255;
    }
  const auto icons = branding::ComposeIcon(logo, 64, 16);
  REQUIRE(icons.size() == 8u);
  for (const auto& im : icons) {
    const int n = im.size;
    const auto at = [&](int x, int y) { return &im.rgba[(static_cast<std::size_t>(y) * n + x) * 4]; };
    std::size_t solid = 0, light = 0;
    for (int y = 0; y < n; ++y)
      for (int x = 0; x < n; ++x) {
        const auto* p = at(x, y);
        if (p[3] > 200) ++solid;
        if (p[3] > 200 && p[0] > 170 && p[1] > 170 && p[2] > 170) ++light;
      }
    CHECK(solid * 100 >= static_cast<std::size_t>(n) * n * 90);   // the badge fills the frame (rounded corners only)
    if (n <= 32) CHECK(light * 100 >= static_cast<std::size_t>(n) * n * 12);  // a big light glyph, not a thin strip
    // Amber border: the pixel just inside each edge midpoint is orange (red high, blue low).
    const int m = n / 2;
    for (const auto* p : {at(m, 0), at(m, n - 1), at(0, m), at(n - 1, m)}) {
      CHECK(p[3] > 200);
      CHECK(p[0] > 150 && p[2] < 80);
    }
  }
  // Env-gated development aid (HP2_ICON_DUMP=<dir>, optional HP2_ICON_LOGO=<raw rgba> + HP2_ICON_LOGO_SIZE="WxH"): raw RGBA frames for the contact sheet.
  if (const char* dir = std::getenv("HP2_ICON_DUMP")) {
    std::vector<std::uint8_t> src = logo;
    int lw = 64, lh = 16;
    if (const char* lp = std::getenv("HP2_ICON_LOGO")) {
      std::ifstream in(lp, std::ios::binary);
      std::ostringstream o;
      o << in.rdbuf();
      const std::string s = o.str();
      int a = 0, b = 0;
      if (const char* sz = std::getenv("HP2_ICON_LOGO_SIZE")) std::sscanf(sz, "%dx%d", &a, &b);
      if (a > 0 && b > 0 && s.size() >= static_cast<std::size_t>(a) * b * 4) src.assign(s.begin(), s.end()), lw = a, lh = b;
    }
    fs::create_directories(dir);
    for (const auto& im : branding::ComposeIcon(src, lw, lh)) {
      std::ofstream f(fs::path(dir) / ("icon-" + std::to_string(im.size) + ".rgba"), std::ios::binary);
      f.write(reinterpret_cast<const char*>(im.rgba.data()), static_cast<std::streamsize>(im.rgba.size()));
    }
  }
}

MINITEST_MAIN()
