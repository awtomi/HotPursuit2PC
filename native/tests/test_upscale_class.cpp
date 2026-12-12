// Upscale model classifier cascade (numeric stat rows, no ROM-derived images), image statistics on synthetic textures, override parser.
#include "minitest.h"
#include "upscale_class.h"
#include "upscale_overrides.h"

#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

using texup::Model;

namespace {
// A "typical photographic mid-grey" row that matches no special rule; tests change single fields.
texup::ClassStats Base() {
  texup::ClassStats s;
  s.w = 256;
  s.h = 32;
  s.equalNeighbours = 0.2;
  s.colours = 900;
  s.satMean = 0.5;
  s.lumMean = 80;
  s.lumStd = 60;
  s.edgeDensity = 0.05;
  s.gradX = 20;
  s.wrapX = s.wrapY = 5;
  return s;
}

std::uint32_t Px(int r, int g, int b, int a = 255) {
  return (static_cast<std::uint32_t>(a) << 24) | (static_cast<std::uint32_t>(r) << 16) | (static_cast<std::uint32_t>(g) << 8) | static_cast<std::uint32_t>(b);
}

// Deterministic noise 0..n-1.
std::uint32_t Rng(std::uint32_t& st, std::uint32_t n) {
  st = st * 1664525u + 1013904223u;
  return (st >> 8) % n;
}
}  // namespace

TEST(cascade_rules_in_order) {
  texup::ClassStats s = Base();
  CHECK(texup::PickModelFromStats(s).model == Model::Std);  // default stays x4plus
  CHECK(std::string(texup::PickModelFromStats(s).rule) == "default");

  s = Base();
  s.glyph = true;
  s.partial = 0.5;  // glyph wins over soft alpha
  CHECK(texup::PickModelFromStats(s).cpuArt);
  s = Base();
  s.fewColour = true;
  CHECK(texup::PickModelFromStats(s).cpuArt);

  s = Base();  // soft-alpha sprite: smooth (low deviation, few edges)
  s.partial = 0.3;
  s.lumStd = 30;
  s.edgeDensity = 0.02;
  CHECK(std::string(texup::PickModelFromStats(s).rule) == "soft-alpha");
  CHECK(texup::PickModelFromStats(s).model == Model::Lanczos);
  s.lumStd = 60;  // a contrasty panel with some see-through texels is UI art, not smoke
  CHECK(texup::PickModelFromStats(s).model != Model::Lanczos);

  s = Base();  // sky / fog: many colours, smooth
  s.w = 512;
  s.gradX = 2;
  s.edgeDensity = 0.02;
  CHECK(std::string(texup::PickModelFromStats(s).rule) == "sky");
  CHECK(texup::PickModelFromStats(s).model == Model::Lanczos);
  s.gradX = 20;  // sharp: no longer a sky
  CHECK(texup::PickModelFromStats(s).model != Model::Lanczos);

  s = Base();  // UI: flat regions, few colours, small
  s.equalNeighbours = 0.4;
  CHECK(std::string(texup::PickModelFromStats(s).rule) == "ui");
  s = Base();
  s.colours = 40;
  CHECK(texup::PickModelFromStats(s).model == Model::Std);
  s = Base();
  s.w = 128;
  s.h = 32;
  s.greenShare = 0.8;  // vegetation beats UI-ness (s03 is a small leaf texture)
  s.partial = 0.1;
  CHECK(std::string(texup::PickModelFromStats(s).rule) == "vegetation");

  s = Base();  // tiler beats asphalt/paint
  s.wrapX = s.wrapY = 1.0;
  s.edgeDensity = 0.3;
  s.satMean = 0.2;
  s.lumStd = 20;
  CHECK(std::string(texup::PickModelFromStats(s).rule) == "tiler");

  s = Base();  // vegetation
  s.greenShare = 0.5;
  s.partial = 0.1;
  CHECK(texup::PickModelFromStats(s).model == Model::Nomos);
  s = Base();
  s.transparent = 0.3;
  s.greenShare = 0.3;
  CHECK(std::string(texup::PickModelFromStats(s).rule) == "vegetation");

  s = Base();  // asphalt: dark, grey, no edges, opaque
  s.satMean = 0.1;
  s.lumMean = 40;
  s.edgeDensity = 0.02;
  s.w = 256;
  s.h = 32;
  CHECK(std::string(texup::PickModelFromStats(s).rule) == "asphalt");
  s.lumMean = 90;  // bright grey: not asphalt
  CHECK(texup::PickModelFromStats(s).model == Model::Std);

  s = Base();  // mask: a dark see-through shadow texture
  s.lumMean = 0;
  s.transparent = 0.4;
  s.partial = 0.5;
  CHECK(std::string(texup::PickModelFromStats(s).rule) == "mask");

  s = Base();  // paint: big, very flat regions, opaque
  s.w = s.h = 256;
  s.equalNeighbours = 0.8;
  CHECK(std::string(texup::PickModelFromStats(s).rule) == "paint");
  s.equalNeighbours = 0.5;
  CHECK(texup::PickModelFromStats(s).model == Model::Std);
}

// The 24 samples of .cache/scratch/upscale-compare (numbers only; glyph/few-colour flags false: they only move a Std result to the CPU art path).
// Expected from samples.csv: road, foliage, car -> Nomos; rail_sign, ui_font, ui_panel, tiling -> Std; sky, softalpha -> Lanczos.
TEST(sample_rows_24_of_24) {
  struct Row {
    const char* id;
    Model want;
    std::uint32_t w, h;
    double eq, tr, part;
    int col;
    double sat, lum, lumsd, green, edge, gradx, wrapx, wrapy;
  };
  static const Row rows[] = {
      {"s01", Model::Nomos, 256, 256, 0.26, 0.00, 0.00, 10, 0.16, 37, 10, 0.00, 0.01, 4.6, 3.24, 1.08},
      {"s02", Model::Nomos, 256, 256, 0.32, 0.00, 0.00, 12, 0.25, 46, 23, 0.00, 0.02, 4.9, 1.17, 1.04},
      {"s03", Model::Nomos, 128, 64, 0.20, 0.44, 0.00, 14, 0.45, 72, 23, 0.43, 0.31, 15.7, 0.57, 1.69},
      {"s04", Model::Nomos, 128, 256, 0.21, 0.46, 0.54, 1, 0.00, 0, 0, 0.00, 0.00, 0.0, 0.0, 0.0},
      {"s05", Model::Nomos, 128, 256, 0.73, 0.63, 0.37, 1, 0.00, 0, 0, 0.00, 0.00, 0.0, 0.0, 0.0},
      {"s06", Model::Nomos, 512, 320, 0.91, 0.00, 0.00, 14, 0.76, 24, 15, 0.00, 0.03, 1.8, 1.51, 3.90},
      {"s07", Model::Nomos, 128, 128, 0.79, 0.00, 0.00, 14, 0.04, 74, 49, 0.00, 0.14, 5.0, 2.85, 20.03},
      {"s08", Model::Std, 128, 32, 0.43, 0.00, 0.00, 12, 0.06, 106, 23, 0.00, 0.08, 2.5, 1.40, 0.33},
      {"s09", Model::Std, 64, 64, 0.52, 0.00, 0.00, 16, 0.03, 180, 93, 0.00, 0.30, 34.2, 0.0, 0.0},
      {"s10", Model::Std, 128, 128, 0.48, 0.00, 0.00, 16, 0.42, 48, 30, 0.00, 0.13, 10.1, 3.36, 2.84},
      {"s11", Model::Std, 256, 128, 0.24, 0.64, 0.00, 6, 0.03, 92, 22, 0.00, 0.51, 21.6, 1.29, 1.47},
      {"s12", Model::Std, 368, 128, 0.56, 0.74, 0.04, 6, 0.00, 121, 119, 0.00, 0.27, 34.3, 0.0, 0.0},
      {"s13", Model::Std, 256, 128, 0.45, 0.68, 0.04, 8, 0.00, 102, 115, 0.00, 0.36, 44.9, 0.0, 0.0},
      {"s14", Model::Std, 128, 128, 0.27, 0.22, 0.59, 45, 0.02, 76, 63, 0.01, 0.20, 26.4, 0.0, 0.0},
      {"s15", Model::Std, 128, 128, 0.53, 0.00, 0.00, 16, 0.21, 86, 47, 0.00, 0.42, 26.2, 1.83, 2.86},
      {"s16", Model::Std, 256, 152, 0.34, 0.39, 0.03, 96, 0.11, 94, 43, 0.00, 0.12, 7.8, 0.0, 1.31},
      {"s17", Model::Lanczos, 512, 256, 0.28, 0.00, 0.00, 147, 0.43, 121, 27, 0.00, 0.03, 4.8, 6.65, 6.08},
      {"s18", Model::Lanczos, 256, 256, 0.37, 0.21, 0.31, 43, 0.25, 90, 39, 0.00, 0.05, 5.5, 4.17, 2.95},
      {"s19", Model::Lanczos, 128, 128, 0.47, 0.11, 0.76, 1, 0.00, 255, 0, 0.00, 0.00, 0.0, 0.0, 0.0},
      {"s20", Model::Lanczos, 160, 480, 0.53, 0.00, 0.00, 165, 0.42, 78, 75, 0.00, 0.01, 3.0, 58.39, 14.12},
      {"s21", Model::Std, 64, 64, 0.21, 0.00, 0.00, 14, 0.27, 78, 19, 0.00, 0.20, 6.5, 1.95, 1.35},
      {"s22", Model::Std, 64, 64, 0.20, 0.00, 0.00, 7, 0.23, 112, 6, 0.00, 0.01, 3.8, 1.18, 1.26},
      {"s23", Model::Std, 128, 128, 0.25, 0.00, 0.00, 7, 0.14, 86, 9, 0.00, 0.01, 4.4, 0.98, 1.01},
      {"s24", Model::Std, 128, 128, 0.66, 0.00, 0.00, 10, 0.42, 85, 11, 0.00, 0.00, 1.5, 3.31, 2.97},
  };
  int ok = 0;
  for (const Row& r : rows) {
    texup::ClassStats s;
    s.w = r.w, s.h = r.h, s.equalNeighbours = r.eq, s.transparent = r.tr, s.partial = r.part, s.colours = r.col, s.satMean = r.sat, s.lumMean = r.lum;
    s.lumStd = r.lumsd, s.greenShare = r.green, s.edgeDensity = r.edge, s.gradX = r.gradx, s.wrapX = r.wrapx, s.wrapY = r.wrapy;
    const texup::Choice c = texup::PickModelFromStats(s);
    const bool match = c.model == r.want;
    if (match) ++ok;
    else std::printf("sample %s: wanted %s, got %s (%s)\n", r.id, texup::ModelName(r.want), texup::ModelName(c.model), c.rule);
  }
  CHECK_EQ(ok, 24);
}

TEST(stats_of_synthetic_textures) {
  // flat two-tone: every neighbour pair equal, 2 colours
  std::vector<std::uint32_t> flat(32 * 32, Px(200, 40, 40));
  for (std::size_t i = 0; i < flat.size(); i += 2) flat[i] = Px(40, 40, 200);
  const texup::ClassStats f = texup::ComputeClassStats(flat, 32, 32);
  CHECK_EQ(f.colours, 2);
  CHECK(f.satMean > 0.7);
  CHECK(texup::PickModelFromStats(f).cpuArt);  // few-colour art

  // noisy green foliage with 20 % partly transparent texels
  std::vector<std::uint32_t> leaf(256 * 32);
  std::uint32_t st = 7;
  for (auto& v : leaf) v = Px(static_cast<int>(Rng(st, 40)), static_cast<int>(100 + Rng(st, 150)), static_cast<int>(Rng(st, 40)), Rng(st, 100) < 20 ? 100 : 255);
  const texup::ClassStats l = texup::ComputeClassStats(leaf, 256, 32);
  CHECK(l.greenShare > 0.95);
  CHECK(l.partial > 0.1);
  CHECK(l.colours > 64);
  const texup::Choice c = texup::PickModelFromStats(l);
  CHECK(c.model == Model::Nomos);

  // empty / too small input is harmless
  CHECK_EQ(texup::ComputeClassStats({}, 0, 0).colours, 0);
  CHECK(texup::PickModel(std::vector<std::uint32_t>(3), 4, 4).model == Model::Std);

  // wrap ratio: a texture whose edges match tiles (<= 1.5), a ramp does not
  std::vector<std::uint32_t> ramp(32 * 32);
  for (std::size_t i = 0; i < ramp.size(); ++i) {
    const int v = static_cast<int>((i % 32) * 8);
    ramp[i] = Px(v, v, v);
  }
  CHECK(texup::ComputeClassStats(ramp, 32, 32).wrapX > 5.0);
  std::vector<std::uint32_t> same(32 * 32, Px(90, 90, 90));
  CHECK(texup::ComputeClassStats(same, 32, 32).wrapX <= 1.5);
}

TEST(overrides_parse_lookup_precedence_and_garbage) {
  const std::string text =
      "# hp2-upscale-classes v1\n"
      "0123456789ABCDEF nomos   # exact hash\n"
      "0123456789abcdef-64x64  lanczos\r\n"
      "*-256x128 x4plus\n"
      "FEDCBA9876543210 auto\n"
      "FEDCBA9876543210-32x32 NOMOS8KSC\n"
      "this is garbage\n"
      "0123 nomos\n"
      "0123456789ABCDEF-axb nomos\n"
      "ZZZZZZZZZZZZZZZZ nomos\n"
      "1111111111111111 ultrasharp\n"
      "\n   \t\n"
      "-3x3\n";
  std::vector<std::string> log;
  const texup::Overrides o = texup::Overrides::Parse(text, &log);
  CHECK_EQ(o.Count(), 5u);
  CHECK(log.size() >= 5);

  CHECK(o.Lookup("0123456789ABCDEF-64x64") == Model::Lanczos);  // exact size beats hash (case-insensitive)
  CHECK(o.Lookup("0123456789ABCDEF-32x32") == Model::Nomos);    // hash
  CHECK(o.Lookup("AAAAAAAAAAAAAAAA-256x128") == Model::Std);    // size wildcard
  CHECK(!o.Lookup("AAAAAAAAAAAAAAAA-8x8").has_value());
  CHECK(!o.Lookup("FEDCBA9876543210-16x16").has_value());       // auto: no override
  CHECK(o.Lookup("FEDCBA9876543210-32x32") == Model::Nomos);
  CHECK(!o.Lookup("not a key").has_value());
  CHECK(!o.Lookup("").has_value());
  CHECK(!texup::Overrides::Parse("").Lookup("0123456789ABCDEF-1x1").has_value());
  // binary junk and an unterminated last line never crash
  CHECK_EQ(texup::Overrides::Parse(std::string("\xff\xfe\0\x01 x", 6) + "\n0123456789ABCDEF std").Count(), 1u);
}

TEST(category_of_routes_ui_rules_and_glyphs_to_the_ui_slot) {  // ADR 0037
  using texup::Category;
  // every rule of the cascade: cpu-art and ui are the UI category, the rest the World
  const char* ui[] = {"cpu-art", "ui"};
  const char* world[] = {"soft-alpha", "sky", "vegetation", "mask", "asphalt", "paint", "tiler", "default"};
  for (const char* r : ui) {
    texup::Choice c;
    c.rule = r;
    CHECK(texup::CategoryOf(c, false) == Category::UI);
  }
  for (const char* r : world) {
    texup::Choice c;
    c.rule = r;
    CHECK(texup::CategoryOf(c, false) == Category::World);
    CHECK(texup::CategoryOf(c, true) == Category::UI);  // the glyph list (ADR 0027) wins
  }
  texup::Choice art;
  art.cpuArt = true;  // whatever the rule word says
  art.rule = "default";
  CHECK(texup::CategoryOf(art, false) == Category::UI);
  // the cascade itself still picks what it picked: a glyph row is UI, a soft sprite is World, the typical photo is World
  texup::ClassStats s = Base();
  s.glyph = true;
  CHECK(texup::CategoryOf(texup::PickModelFromStats(s), false) == Category::UI);
  s = Base();
  CHECK(texup::CategoryOf(texup::PickModelFromStats(s), false) == Category::World);
  // names
  Category c = Category::World;
  CHECK(texup::ParseCategory("ui", c) && c == Category::UI);
  CHECK(texup::ParseCategory("world", c) && c == Category::World);
  CHECK(!texup::ParseCategory("UI", c) && !texup::ParseCategory(nullptr, c) && c == Category::World);
  CHECK(std::string(texup::CategoryName(Category::UI)) == "ui" && std::string(texup::CategoryName(Category::World)) == "world");
}

MINITEST_MAIN()
