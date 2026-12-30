// Even letters (ADR 0054). Made-up tables, shapes and strings only: nothing of the game's in the repository.
#include "minitest.h"
#include "glyph_shape.h"
#include "glyph_space.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace {

void Put32(std::vector<std::uint8_t>& b, std::uint32_t v) {
  const std::size_t n = b.size();
  b.resize(n + 4);
  std::memcpy(b.data() + n, &v, 4);
}
void PutFloat(std::vector<std::uint8_t>& b, float f) {
  std::uint32_t v;
  std::memcpy(&v, &f, 4);
  Put32(b, v);
}
// 0, 0x00015010, size, id, table: as the game keeps it
std::vector<std::uint8_t> TableBytes(std::uint32_t id, const std::vector<glyphs::TableGlyph>& g) {
  std::vector<std::uint8_t> b;
  Put32(b, 0);
  Put32(b, 0x15010);
  Put32(b, 1000);
  Put32(b, id);
  Put32(b, static_cast<std::uint32_t>(g.size()));
  Put32(b, 0);
  Put32(b, 0x1C);
  Put32(b, 0x1C + 32 * static_cast<std::uint32_t>(g.size()));
  std::uint32_t start = 0;
  for (const glyphs::TableGlyph& t : g) {
    const std::uint32_t pairs = static_cast<std::uint32_t>(t.kern.size());
    Put32(b, t.code | pairs << 16);
    PutFloat(b, t.u);
    PutFloat(b, t.v);
    PutFloat(b, t.w);
    PutFloat(b, t.h);
    PutFloat(b, t.advance);
    Put32(b, 0);
    Put32(b, start);
    start += pairs;
  }
  for (const glyphs::TableGlyph& t : g)
    for (const auto& k : t.kern) {
      Put32(b, k.first);
      PutFloat(b, k.second);
    }
  return b;
}
glyphs::Cell CellOf(const glyphs::Loops& loops, int w, int h) {
  glyphs::Cell c;
  c.id = 1;
  c.w = w;
  c.h = h;
  std::vector<double> acc;
  glyphs::Cover(loops, acc, c.c, w, h);
  for (int y = 0; y < h; ++y)
    for (int x = 0; x < w; ++x) {
      const double q = c.c[static_cast<std::size_t>(y * w + x)];
      c.m0 += q;
      c.mx += q * (x + .5);
      c.my += q * (y + .5);
    }
  c.mx /= c.m0;
  c.my /= c.m0;
  return c;
}

// A font of block letters for the spacing: digits 8 wide (9: 10), letters 10, narrow separators, every pair `usual` apart but AV (far) and ab (near).
glyphs::FontData BlockFont() {
  glyphs::FontData f;
  f.font = 1;
  f.space = 7;
  float u = 0;
  const auto add = [&](char c, float w, float advance) {
    glyphs::Shape s;
    s.t = {static_cast<std::uint16_t>(static_cast<unsigned char>(c)), u, 0, w, 20, advance};
    s.drawn = true;
    f.shapes.push_back(s);
    u += w;
  };
  for (char c = '0'; c <= '9'; ++c) add(c, 9, c == '9' ? 10.f : 8.f);  // (the widest digit makes a clock's slots)
  for (const char c : std::string("ABCVXabcd")) add(c, 11, 10);
  for (const char c : std::string(".:/-")) add(c, 5, 4);
  f.gap.assign(f.shapes.size() * f.shapes.size(), static_cast<float>(glyphs::kFontSpecs[1].median));
  glyphs::IndexShapes(f);
  return f;
}
int ShapeOf(const glyphs::FontData& f, char c) {
  for (std::size_t i = 0; i < f.shapes.size(); ++i)
    if (f.shapes[i].t.code == static_cast<unsigned char>(c)) return static_cast<int>(i);
  return -1;
}
float& Gap(glyphs::FontData& f, char a, char b) { return f.gap[static_cast<std::size_t>(ShapeOf(f, a)) * f.shapes.size() + static_cast<std::size_t>(ShapeOf(f, b))]; }
// The game's own way: a pen of advances (or ten-texel slots), both edges cut to whole columns.
std::vector<glyphs::Quad> Drawn(const glyphs::FontData& f, const std::string& text, double at, double scale, bool clock = false, bool kerned = false) {
  std::vector<glyphs::Quad> q;
  double pen = 0;
  for (std::size_t i = 0; i < text.size(); ++i) {
    if (text[i] == ' ') {
      pen += static_cast<double>(f.space);
      continue;
    }
    const int s = ShapeOf(f, text[i]);
    const glyphs::TableGlyph& t = f.shapes[static_cast<std::size_t>(s)].t;
    const double p = clock ? 10.0 * static_cast<double>(i) + (10 - t.advance) / 2 : pen;
    q.push_back({s, static_cast<float>(std::floor(at + p * scale)), static_cast<float>(std::floor(at + (p + t.w) * scale))});
    pen += t.advance;
    if (kerned && i + 1 < text.size()) pen += static_cast<double>(f.shapes[static_cast<std::size_t>(ShapeOf(f, text[i + 1]))].t.Kern(static_cast<unsigned char>(text[i])));
  }
  return q;
}

}  // namespace

TEST(table_is_found_in_memory_and_checked) {
  std::vector<glyphs::TableGlyph> g = {{32, 0, 0, 6, 20, 6, {{'A', -1.0f}}}, {'A', 6, 0, 12, 20, 11, {{'V', -2.0f}, {'T', -3.0f}}}};
  const std::vector<std::uint8_t> table = TableBytes(0x1234, g);
  std::vector<std::uint8_t> ram(4096, 0);
  const std::uint32_t id = 0x1234;
  std::memcpy(ram.data() + 64, &id, 4);  // (text objects carry the same id: not a table)
  std::memcpy(ram.data() + 1024, table.data(), table.size());
  std::vector<glyphs::TableGlyph> out;
  REQUIRE(glyphs::FindTable(ram.data(), ram.size(), id, 64, 64, out));
  REQUIRE(out.size() == 2);
  CHECK_EQ(out[1].code, 'A');
  CHECK_EQ(out[1].advance, 11.0f);
  CHECK_EQ(out[0].Kern('A'), -1.0f);
  CHECK_EQ(out[1].Kern('T'), -3.0f);
  CHECK_EQ(out[1].Kern('A'), 0.0f);
  CHECK(!glyphs::FindTable(ram.data(), ram.size(), 0x9999, 64, 64, out));
  CHECK(!glyphs::FindTable(ram.data(), ram.size(), id, 16, 64, out));  // a rectangle outside the atlas
  CHECK(!glyphs::FindTable(ram.data(), 1024 + 40, id, 64, 64, out));   // cut off
  CHECK(!glyphs::FindTable(nullptr, 0, id, 64, 64, out));
}

TEST(coverage_is_the_exact_area) {
  const glyphs::Loops square = {{{1.25, 1.5}, {4.25, 1.5}, {4.25, 3.0}, {1.25, 3.0}}};
  std::vector<double> acc, out;
  glyphs::Cover(square, acc, out, 6, 5);
  double sum = 0;
  for (const double v : out) sum += v;
  CHECK(std::abs(sum - 4.5) < 1e-9);
  CHECK(std::abs(out[1 * 6 + 1] - .375) < 1e-9);
  CHECK(std::abs(out[2 * 6 + 2] - 1) < 1e-9);
}

TEST(distance_signs_holes_and_round_trip) {
  const glyphs::Loops frame = {{{2, 2}, {12, 2}, {12, 12}, {2, 12}}, {{5, 5}, {5, 9}, {9, 9}, {9, 5}}};
  const std::vector<float> d = glyphs::Distance(frame, 14, 14, 4);
  const auto at = [&](double x, double y) { return d[static_cast<std::size_t>(static_cast<int>(y * 4) * 14 * 4 + static_cast<int>(x * 4))]; };
  CHECK(std::abs(at(3.1, 7.1) - 1.125f) < .02f);   // inside: 3.125 - 2
  CHECK(std::abs(at(1.1, 7.1) + .875f) < .02f);    // left of it
  CHECK(at(7.1, 7.1) < -1.5f);                      // the hole
  CHECK(at(0.1, 0.1) < -2.0f);
  for (float v = -2.9f; v < .95f; v += .13f) CHECK(std::abs(glyphs::DecodeDistance(glyphs::EncodeDistance(v)) - v) < .0085f);
  CHECK_EQ(glyphs::EncodeDistance(-9.0f), 0);
  CHECK_EQ(glyphs::EncodeDistance(9.0f), 255);
}

TEST(polygon_fit_gives_straight_edges_back) {
  const glyphs::Loops ell = {{{3.3, 3.2}, {8.6, 3.2}, {8.6, 18.4}, {17.7, 18.4}, {17.7, 23.1}, {3.3, 23.1}}};
  const glyphs::Cell c = CellOf(ell, 22, 27);
  double rms = 1;
  int edges = 0;
  const glyphs::Loops got = glyphs::FitPolygon(c, 0, rms, edges);
  REQUIRE(got.size() == 1);
  CHECK_EQ(edges, 6);
  CHECK(rms < .03);
  double x0 = 99, x1 = -99;
  for (const glyphs::P2& p : got[0]) x0 = std::min(x0, p.x), x1 = std::max(x1, p.x);
  CHECK(std::abs(x0 - 3.3) < .1);
  CHECK(std::abs(x1 - 17.7) < .1);
}

// A slanted leg whose left side turns upright just above the foot: the foot's corner stays a corner, not one long curve.
TEST(polygon_fit_keeps_the_foot_of_a_kicked_leg_square) {
  const glyphs::Loops leg = {{{12.0, 4}, {18.6, 4}, {11.76, 28}, {6.3, 28}, {6.3, 24}}};
  const glyphs::Cell c = CellOf(leg, 26, 32);
  double rms = 1;
  int edges = 0;
  const glyphs::Loops got = glyphs::FitPolygon(c, .285, rms, edges);
  REQUIRE(got.size() == 1);
  CHECK(rms < .03);
  CHECK_EQ(edges, 5);
  double nearest = 99;
  for (const glyphs::P2& p : got[0]) nearest = std::min(nearest, std::hypot(p.x - 6.3, p.y - 28));
  CHECK(nearest < .05);
}

TEST(a_missing_font_is_not_replaced) {
  glyphs::Loops out;
  CHECK(!glyphs::FaceOutline(L"No Such Font HP2", L'A', out));
  if (!glyphs::FaceOutline(L"Arial", L'O', out)) SKIP("Arial is not installed");
  CHECK_EQ(out.size(), std::size_t{2});
}

TEST(string_is_read_back_and_drawn_on_exact_places) {
  const glyphs::FontData f = BlockFont();
  for (const double scale : {.6, .76, .44})
    for (double at = 100; at < 101; at += .17) {
      const std::vector<glyphs::Quad> q = Drawn(f, "ABC abcd 12", at, scale);
      glyphs::Scales scales;
      const glyphs::Line line = glyphs::ReadLine(f, q, scales);
      REQUIRE(line.segments.size() == 1);
      CHECK(!line.segments[0].clock);
      CHECK(std::abs(line.segments[0].scale - scale) < .03 * scale);
      glyphs::Placer placer;
      const std::vector<glyphs::Placed> p = placer.Place(f, q, 50);
      double pen = 0;  // (every pair is the usual distance apart: the pen is the plain sum of the advances)
      const double first = p[0].x;
      std::size_t i = 0;
      for (const char c : std::string("ABC abcd 12")) {
        if (c == ' ') {
          pen += 7;
          continue;
        }
        CHECK(std::abs(p[i].x - first - pen * scale) < .8);
        CHECK(std::abs(p[i].x - q[i].x0) < 1.1);  // never far from where the game put it
        pen += f.shapes[static_cast<std::size_t>(ShapeOf(f, c))].t.advance;
        ++i;
      }
    }
}

TEST(loose_and_tight_pairs_are_evened_at_the_same_width) {
  glyphs::FontData f = BlockFont();
  Gap(f, 'A', 'V') = 5.0f;
  Gap(f, 'a', 'b') = 0.4f;
  const auto pens = [&](const std::string& s) {
    std::vector<int> t;
    for (const char c : s) t.push_back(c == ' ' ? -1 : ShapeOf(f, c));
    return glyphs::EvenPens(f, t);
  };
  const std::vector<double> loose = pens("CAVCC"), tight = pens("CabCC"), plain = pens("CXC");
  CHECK(loose[2] - loose[1] < 10);                  // AV closer
  CHECK(std::abs(loose[4] - 40) < 1e-6);            // the last letter where it was
  CHECK(tight[2] - tight[1] > 10);
  CHECK(std::abs(tight[4] - 40) < 1e-6);
  CHECK(std::abs(plain[1] - 10) < 1e-9);
  CHECK_EQ(glyphs::PairCorrection(2.3, 2.3, 11), 0.0);
  CHECK(glyphs::PairCorrection(99, 2.3, 11) >= -.23 * 11 - 1e-9);  // capped
}

TEST(clock_separators_get_narrower_slots) {
  const glyphs::FontData f = BlockFont();
  const std::vector<glyphs::Quad> q = Drawn(f, "1:23.45", 60.3, .6, true);
  glyphs::Placer placer;
  const std::vector<glyphs::Placed> p = placer.Place(f, q, 10);
  glyphs::Scales scales;
  const glyphs::Line line = glyphs::ReadLine(f, q, scales);
  REQUIRE(line.segments.size() == 1);
  CHECK(line.segments[0].clock);
  CHECK(std::abs(line.even[2] - line.even[0] - 16) < 1e-9);  // 1 to 2: a slot of ten and one of six
  CHECK(std::abs(line.even[3] - line.even[2] - 10) < 1e-9);
  CHECK(p[1].x - p[0].x < q[1].x0 - q[0].x0);
  CHECK(std::abs(line.even[6] - line.game[6]) < 1e-9);  // flush right, as the game sets them
  for (const char* s : {"1/2", "--:--:--", "8.13"})     // (not text with blanks in it)
    for (double at = 60; at < 61; at += .13) {
      const glyphs::Line one = glyphs::ReadLine(f, Drawn(f, s, at, .6, true), scales);
      REQUIRE(one.segments.size() == 1);
      CHECK(one.segments[0].clock);
    }
  // a plain number is no clock
  const glyphs::Line number = glyphs::ReadLine(f, Drawn(f, "12345", 60.3, .6), scales);
  REQUIRE(!number.segments.empty());
  CHECK(!number.segments[0].clock);
}

TEST(a_point_between_digits_stands_in_the_middle) {
  glyphs::FontData f = BlockFont();
  Gap(f, '3', ':') = .6f;
  Gap(f, ':', '4') = 2.6f;
  const std::vector<double> p = glyphs::EvenPens(f, {ShapeOf(f, '3'), ShapeOf(f, ':'), ShapeOf(f, '4')});
  CHECK(std::abs(p[1] - 9) < 1e-6);  // 8, and half of the difference
  CHECK(std::abs(p[2] - 12) < 1e-6);
}

TEST(kerned_text_is_read_as_one_line) {  // the results table's times
  glyphs::FontData f = BlockFont();
  f.shapes[static_cast<std::size_t>(ShapeOf(f, '7'))].t.kern = {{'.', -4.0f}, {'3', 1.0f}};
  f.shapes[static_cast<std::size_t>(ShapeOf(f, '.'))].t.kern = {{'7', -1.0f}};
  glyphs::Scales scales;
  for (double at = 60; at < 61; at += .13) {
    const glyphs::Line line = glyphs::ReadLine(f, Drawn(f, "2:37.74", at, .6, false, true), scales);
    REQUIRE(line.segments.size() == 1);
    CHECK(!line.segments[0].clock);
    CHECK(std::abs(line.game[4] - 28) < 1e-9);  // 8 + 4 + 8 + 1 + 8 - 1
    CHECK(std::abs(line.game[5] - 28) < 1e-9);  // 4 - 4
    CHECK(std::abs((line.even[6] - line.even[0]) - (line.game[6] - line.game[0])) < 1e-9);
  }
}

TEST(blanks_before_a_time_are_slots) {  // the race clock is filled up with drawn blanks
  glyphs::FontData f = BlockFont();
  glyphs::Shape blank;
  blank.t = {' ', 0, 0, 7, 20, 7};
  f.shapes.push_back(blank);
  std::vector<glyphs::Quad> q = Drawn(f, "...10.21", 60.3, .6, true);
  for (int i = 0; i < 3; ++i) q[static_cast<std::size_t>(i)] = {static_cast<int>(f.shapes.size()) - 1, static_cast<float>(std::floor(60.3 + (10 * i + 1.5) * .6)), static_cast<float>(std::floor(60.3 + (10 * i + 8.5) * .6))};
  glyphs::Scales scales;
  const glyphs::Line line = glyphs::ReadLine(f, q, scales);
  REQUIRE(line.segments.size() == 1);
  CHECK(line.segments[0].clock);
}

TEST(slots_are_as_wide_as_the_widest_digit) {  // the results table: "4:24.07" in slots of twelve, columns as the game drew them
  glyphs::FontData f = BlockFont();
  f.font = 0;
  for (glyphs::Shape& s : f.shapes) {
    const char c = static_cast<char>(s.t.code);
    s.t.advance = c == '4' ? 12.f : c == '1' || c == '7' ? (c == '1' ? 7.f : 11.f) : c == ':' || c == '.' ? 4.f : c == '-' ? 8.f : 11.f;
    s.t.w = c == '4' || c == '2' || c == '7' || c == '5' ? 12.f : c == '1' || c == '-' ? 8.f : c == ':' || c == '.' ? 4.f : 11.f;
  }
  const std::string text = "4:17.52";
  const float x[7][2] = {{379, 386}, {389, 391}, {395, 400}, {401, 408}, {410, 413}, {415, 423}, {423, 430}};
  std::vector<glyphs::Quad> q;
  for (std::size_t i = 0; i < text.size(); ++i) q.push_back({ShapeOf(f, text[i]), x[i][0], x[i][1]});
  glyphs::Scales scales;
  const glyphs::Line line = glyphs::ReadLine(f, q, scales);
  REQUIRE(line.segments.size() == 1);
  CHECK(line.segments[0].clock);
  CHECK(std::abs(line.segments[0].scale - .6) < .03);
}

TEST(running_clock_does_not_tremble) {
  const glyphs::FontData f = BlockFont();
  glyphs::Placer placer;
  double first = 0;  // (the letters of this font are all cut the same way: the pen never has a reason to move)
  for (int t = 0; t < 1000; t += 7) {
    std::string s = "1:00.00";
    s[3] = static_cast<char>('0' + t / 100 % 10);
    s[5] = static_cast<char>('0' + t / 10 % 10);
    s[6] = static_cast<char>('0' + t % 10);
    const std::vector<glyphs::Placed> p = placer.Place(f, Drawn(f, s, 60.3, .6, true), 10);
    if (t == 0) first = p[2].x;
    CHECK(std::abs(p[2].x - first) < 1e-6);
  }
}

TEST(a_line_is_worked_out_once) {
  const glyphs::FontData f = BlockFont();
  glyphs::Placer placer;
  for (int i = 0; i < 50; ++i) placer.Place(f, Drawn(f, "ABC 12", 30.27 + i, .6), static_cast<float>(i));
  CHECK_EQ(placer.Read(), std::uint64_t{1});
}

TEST(letters_with_no_common_pen_keep_their_places) {
  const glyphs::FontData f = BlockFont();
  std::vector<glyphs::Quad> q = Drawn(f, "ABC", 30, .6);
  q[1].x0 += 3;
  q[1].x1 += 3;
  q[2].x0 += 9;
  q[2].x1 += 9;
  glyphs::Placer placer;
  const std::vector<glyphs::Placed> p = placer.Place(f, q, 5);
  for (std::size_t i = 0; i < q.size(); ++i) CHECK(std::abs(p[i].x - q[i].x0) <= 1.1);
}

TEST(only_whole_letters_are_recognised) {
  const glyphs::FontData f = BlockFont();
  const glyphs::TableGlyph& t = f.shapes[3].t;
  CHECK_EQ(glyphs::FindShape(f, t.u, t.v, t.u + t.w), 3);
  CHECK_EQ(glyphs::FindShape(f, t.u + 4, t.v, t.u + t.w), -1);
  CHECK_EQ(glyphs::FindShape(f, t.u, t.v, t.u + 3), -1);
  CHECK_EQ(glyphs::FindShape(f, -5, 0, 3), -1);
}

TEST(letters_cut_at_a_panels_top_or_bottom_are_recognised) {
  const glyphs::FontData f = BlockFont();
  const glyphs::TableGlyph& t = f.shapes[3].t;
  const float u0 = t.u + .5f, u1 = u0 + t.w, v0 = t.v + .5f, v1 = v0 + t.h;
  const glyphs::CutLetter top = glyphs::FindCutShape(f, u0, v0 + 2, u1, v1), bottom = glyphs::FindCutShape(f, u0, v0, u1, v1 - 2.3f);
  CHECK_EQ(top.shape, 3);     // ("Opponents", the first row of Setup)
  CHECK_EQ(bottom.shape, 3);
  CHECK(std::abs(top.top - v0) < .01f && std::abs(top.bottom - v1) < .01f && std::abs(bottom.top - v0) < .01f && std::abs(bottom.bottom - v1) < .01f);
  CHECK_EQ(glyphs::FindCutShape(f, u0, v0 + 1, u1, v1 - 1).shape, -1);         // (both ends: another picture)
  CHECK_EQ(glyphs::FindCutShape(f, u0, v1 - t.h * .2f, u1, v1).shape, -1);     // (too little of it to tell its size)
  CHECK_EQ(glyphs::FindCutShape(f, u0 + 3, v0 + 2, u1, v1).shape, -1);
  // the part that shows keeps its place, whole letters are not touched
  const glyphs::TileRows cut = glyphs::CutRows({66, 90, 100, 148}, 68, 91), whole = glyphs::CutRows({66, 90, 100, 148}, -1e9f, 1e9f);
  CHECK(cut.y0 == 68 && cut.y1 == 90 && std::abs(cut.t0 - 104) < .01f && std::abs(cut.t1 - 148) < .01f);
  CHECK(whole.y0 == 66 && whole.y1 == 90 && whole.t0 == 100 && whole.t1 == 148);
}
MINITEST_MAIN()

TEST(a_line_shows_its_letters_from_the_size_its_outline_needs) {
  // the wide italic under the menus, columns and rows a texel as drawn: shown at 3x (1080p) and 4x (1440p) too, not at 2x
  const glyphs::FontSpec& italic = glyphs::kFontSpecs[2];
  const auto bar = [&](double scale) { return glyphs::LineShows(italic, .297 * 300, 300, .465, scale); };
  CHECK(!bar(2) && bar(3) && bar(4) && bar(6) && bar(8));
  for (const int thin : {0, 1, 3}) {  // the thin-outlined fonts: 1.6 pixels a texel as before
    CHECK(glyphs::LeastPixels(glyphs::kFontSpecs[thin]) == 1.6);
    CHECK(!glyphs::LineShows(glyphs::kFontSpecs[thin], 39, 100, .8, 4) && glyphs::LineShows(glyphs::kFontSpecs[thin], 41, 100, .8, 4));
  }
  CHECK(!glyphs::LineShows(italic, 0, 0, 1, 4));
}
