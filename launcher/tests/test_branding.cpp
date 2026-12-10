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
  CHECK(m.find("tool=hp2-branding 1") != std::string::npos);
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

MINITEST_MAIN()
