// Even letters (ADR 0054). The game's six font atlases hold letters drawn by hand into a few texels each: stems, corners and the black
// outline differ from letter to letter, and a sharper filter only shows that better. Here every letter gets a geometric outline:
// five atlases are renderings of Arial and Impact, so their letters come from the player's own installed Windows fonts, laid over
// the atlas's; the wide italic (BUSTED, pause, results) is no installed font, so its outlines are fitted to the player's atlas as
// straight edges with rounded corners. From the outlines a signed distance texture is made, whose level lines are the letter's edge
// and, a constant distance further out, the outline's. Nothing of the game's or of Windows is in this repository: only numbers.
//
// Pure CPU code, no Direct3D: it runs on a helper thread (gs_gpu.cpp), once per atlas and run. glyph_space.h places the letters.
#pragma once
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace glyphs {

struct P2 {
  double x = 0, y = 0;
};
using Loop = std::vector<P2>;    // a closed polygon, texels, y down
using Loops = std::vector<Loop>;

// One atlas; the order is texup::kSharpFonts'. Lengths in texels.
struct FontSpec {
  std::uint32_t tableId;     // hash of the font's name, in front of its table in the game's memory
  const wchar_t* face;       // the installed font its letters are; nullptr: fitted to the atlas
  double scaleX, scaleY;     // texels per em
  double slant;              // shift right per texel up
  double weight;             // stroke growth that gives the atlas's own ink
  double outline;            // width of the black outline (the atlas's own median)
  int samples;               // distance samples per texel
  double median;             // usual white between two letters
  double capHeight;
};
constexpr int kFontCount = 6;
extern const FontSpec kFontSpecs[kFontCount];

// ---- the font's table on the disc, found in the game's memory ----
struct TableGlyph {
  std::uint16_t code = 0;    // Latin-1
  float u = 0, v = 0, w = 0, h = 0;  // its rectangle in the atlas
  float advance = 0;
  std::vector<std::pair<std::uint16_t, float>> kern;  // what the step to this letter changes by, after each of these letters
  float Kern(unsigned before) const {
    for (const auto& k : kern)
      if (k.first == before) return k.second;
    return 0;
  }
};
// `p`: the table's first word (the number of glyphs), `n` bytes readable. False when anything does not fit an atlas of w x h.
bool ParseTable(const std::uint8_t* p, std::size_t n, std::uint32_t w, std::uint32_t h, std::vector<TableGlyph>& out);
// Looks for table `id` in guest memory. The memory may change while it is read (the game runs on): the table is copied, then checked.
bool FindTable(const std::uint8_t* ram, std::size_t bytes, std::uint32_t id, std::uint32_t w, std::uint32_t h, std::vector<TableGlyph>& out);

// ---- a glyph cell of the atlas (texup::BuildFontCells' numbering) ----
struct Cell {
  int id = 0, x0 = 0, y0 = 0, w = 0, h = 0, line = 0;
  std::vector<double> c;         // fill coverage, w x h
  double m0 = 0, mx = 0, my = 0;  // its sum and centre
};
std::vector<Cell> ReadCells(const std::vector<std::uint32_t>& cells, std::uint32_t w, std::uint32_t h);

// ---- geometry (exposed for the tests) ----
// Exact area coverage of the loops on w x h texels. `acc` is scratch.
void Cover(const Loops& loops, std::vector<double>& acc, std::vector<double>& out, int w, int h);
// The outline of one coverage picture as straight edges with sharp or rounded corners. rms: the coverage error left. edges: how many.
Loops FitPolygon(const Cell& cell, double slant, double& rms, int& edges);
// Signed distance (texels, > 0 inside) sampled `samples` times a texel over w x h texels; further out than kReach it stays at kReach.
constexpr double kReach = 3.5;
std::vector<float> Distance(const Loops& loops, int w, int h, int samples);
// An installed font's letter, 1 em = 1, y up from the baseline. False: no such face (never Windows' substitute) or letter.
bool FaceOutline(const wchar_t* face, wchar_t ch, Loops& out);

// ---- the result ----
// The distance texture: one byte a sample, value = (distance + 3) * 255 / 4. The shader's GlyphShape reads it back.
constexpr int kRoom = 3;  // texels round each letter
std::uint8_t EncodeDistance(float d);
float DecodeDistance(std::uint8_t b);

struct Shape {
  TableGlyph t;
  bool drawn = false;            // false: the letter keeps its atlas look (the TM sign, a blank, a letter that did not fit)
  float tx = 0, ty = 0, tw = 0, th = 0;  // its tile in the distance texture, samples
  float ox = 0, oy = 0;          // the tile's corner from the corner of the letter's atlas rectangle, texels
  Loops loops;                   // atlas texels from the cell's corner; emptied when the font is built
};
struct Texture {
  std::vector<std::uint8_t> bytes;
  std::uint32_t w = 0, h = 0;
};
struct FontData {
  int font = -1;
  std::vector<Shape> shapes;
  std::vector<std::uint32_t> at;  // (v << 16 | u) << nothing: sorted rectangle corners, and
  std::vector<std::uint16_t> atShape;  // the shape at each
  std::vector<float> gap;         // shapes x shapes: ink distance when the second follows the first at its advance; kNoGap: not known
  float space = 0;                // advance of a blank
  int fitted = 0;                 // letters with a shape
};
constexpr float kNoGap = 1e9f;
void IndexShapes(FontData& f);     // fills `at`
int FindShape(const FontData& f, float u0, float v0, float u1);  // index of the letter whose rectangle a quad shows, -1: none
// A letter whose top or bottom rows the game left out (it cuts text at the edge of a menu's panel, so the first row of a small-text menu
// loses its top two): `top` and `bottom` are the texel rows the whole letter would have. shape -1: not such a letter.
struct CutLetter {
  int shape = -1;
  float top = 0, bottom = 0;
};
CutLetter FindCutShape(const FontData& f, float u0, float v0, float u1, float v1);

// Fitted outlines are kept between runs (the fit takes minutes): load returns the bytes saved before, save stores them.
struct Store {
  std::function<bool(std::vector<std::uint8_t>&)> load;
  std::function<void(const std::vector<std::uint8_t>&)> save;
};
// Everything for one atlas. rgba: its texels; cells: texup::BuildFontCells of them. False: the text stays as it was.
bool BuildFont(int font, const std::vector<std::uint32_t>& cells, std::uint32_t w, std::uint32_t h, const std::vector<TableGlyph>& table, const Store& store, FontData& out,
               Texture& tex);

}  // namespace glyphs
