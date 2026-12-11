// Upscale model classifier cascade (numeric stat rows, no ROM-derived images), image statistics on synthetic textures, override parser.
#include "minitest.h"
#include "upscale_class.h"
#include "upscale_overrides.h"

#include <cstdint>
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

  s = Base();
  s.partial = 0.3;
  CHECK(texup::PickModelFromStats(s).model == Model::Lanczos);

  s = Base();  // sky
  s.w = 512;
  s.satMean = 0.3;
  s.gradX = 2;
  s.wrapX = 1.0;
  s.lumMean = 150;
  CHECK(std::string(texup::PickModelFromStats(s).rule) == "sky");
  CHECK(texup::PickModelFromStats(s).model == Model::Lanczos);
  s.wrapX = 3;  // does not wrap: no longer a sky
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
  s.greenShare = 0.8;  // UI beats vegetation
  s.partial = 0.1;
  CHECK(texup::PickModelFromStats(s).model == Model::Std);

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

  s = Base();  // asphalt
  s.satMean = 0.1;
  s.lumStd = 25;
  s.equalNeighbours = 0.05;
  s.w = 256;
  s.h = 32;
  CHECK(std::string(texup::PickModelFromStats(s).rule) == "asphalt");

  s = Base();  // paint: big, not flat
  s.w = s.h = 256;
  CHECK(std::string(texup::PickModelFromStats(s).rule) == "paint");
  s.equalNeighbours = 0.3;
  CHECK(texup::PickModelFromStats(s).model == Model::Std);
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

MINITEST_MAIN()
