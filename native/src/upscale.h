// Classic image upscaling for texture packs (ADR 0018, hp2-texup): no models, no downloads.
#pragma once
#include <cstdint>
#include <vector>

namespace texup {

// Bilinear (a tent, never outside the range of its inputs): for alpha, whose faint values the renderer compares exactly
// (smoke haze at 4/128 is cut; Lanczos' ringing lifted it above the cut and drew square smoke).
// Edge: an edge-directed 2x rule (EPX family, our own code) applied once per doubling: flat art keeps its flat colours and its
// hard edges, with diagonals rounded; produces only colours the image has (the real-time upscaler's flat-art filter).
enum class Filter { Nearest, Lanczos, Bilinear, Edge };

// 3 x 3 unsharp mask on the colour channels (alpha untouched): c + (c - mean3x3) * amount, clamped. After a Lanczos enlargement
// of photographic textures (real-time upscaler).
void Sharpen(std::vector<std::uint32_t>& bgra, std::uint32_t w, std::uint32_t h, float amount);

// BGRA texels with straight alpha (as texture_pack's files hold them), w x h, enlarged `scale` times each way.
// Lanczos (3 lobes, edges clamped): colour is interpolated premultiplied by alpha, so transparent texels do not bleed
// their (often black) colour into the edges of cut-outs; where the result is fully transparent the colour is the plain
// interpolation (textures drawn without their alpha still show it). Results are clamped to 0..255 (ringing).
std::vector<std::uint32_t> Upscale(const std::vector<std::uint32_t>& bgra, std::uint32_t w, std::uint32_t h, std::uint32_t scale, Filter filter);

// A visible marker for tests: an opaque magenta frame `thickness` texels wide around the image.
void Mark(std::vector<std::uint32_t>& bgra, std::uint32_t w, std::uint32_t h, std::uint32_t thickness);

// For upscalers that see colour only (ML models): an opaque copy whose fully transparent texels take the colour of the
// nearest visible ones (grown outward one texel at a time), so the model sees no black holes around cut-outs. Unless the
// transparent texels hold a picture of their own (HiddenColourIsPicture): then the copy keeps every texel's colour.
std::vector<std::uint32_t> OpaqueFilled(const std::vector<std::uint32_t>& bgra, std::uint32_t w, std::uint32_t h);
// The colour under the fully transparent texels is a picture (a quarter or more of the neighbour pairs among them differ by
// more than 4 in a channel, at least 64 such texels), not a flat filler such as black. The game draws some textures' colour
// whatever their alpha (the alpha is a mask kept in the frame for a later layer: the forest's dirt under its gravel mask);
// filling it from the visible texels turned that dirt into a flat dark polygon.
bool HiddenColourIsPicture(const std::vector<std::uint32_t>& bgra, std::uint32_t w, std::uint32_t h);
// The colour of `rgb` (opaque, w x h) with the alpha of `alpha` (same size).
std::vector<std::uint32_t> WithAlpha(const std::vector<std::uint32_t>& rgb, const std::vector<std::uint32_t>& alpha);
// Half the size, 2 x 2 averages (a 4x result made 2x).
std::vector<std::uint32_t> Half(const std::vector<std::uint32_t>& bgra, std::uint32_t w, std::uint32_t h);

// What kind of picture a texture is, for choosing its upscaler: Flat (menu art, fonts, line drawings, cut-out sprites:
// 60 % or more of neighbouring texels exactly equal; and soft sheets such as smoke and glows, a quarter or more of their
// texels partly transparent, whose faint alpha a model would sharpen) or Photo (roads, foliage, rock, paint, signs).
enum class Kind { Flat, Photo };
struct KindStats {
  double equalNeighbours = 0;  // share of visible horizontal and vertical neighbour pairs with exactly equal texels
  double transparent = 0;      // share of fully transparent texels
  double partial = 0;          // share of clearly see-through texels (file alpha 1..191)
};
Kind Classify(const std::vector<std::uint32_t>& bgra, std::uint32_t w, std::uint32_t h, KindStats* stats = nullptr);

// Few-colour flat art (fonts, icons, logos): true when the texels with alpha >= 16 hold at most `maxColours` (1..8) distinct colours
// once near-duplicates (within 16 per channel: dither, compression noise) are merged; alpha is coverage, not a colour. More than
// 32 distinct colours before the merge is shading (a dark ramp merges into a few and would come out as bands): false. Empty
// (everything transparent) is not applicable.
bool IsFewColourFlat(const std::vector<std::uint32_t>& bgra, std::uint32_t w, std::uint32_t h, int maxColours = 8);
// Vector-style enlargement of such art (`scale` 2..8): each palette colour's coverage mask (alpha-weighted, 1x) is enlarged
// bilinearly, then cut with a NARROW smoothstep (about one output pixel wide) for the silhouette and for the colour-to-colour
// boundaries; every output colour is a palette colour (or a blend of two across about one output pixel), never an interpolation
// with the hidden colour under transparent texels, so there are no halos. Straight BGRA out, (w*scale) x (h*scale).
// false = not applicable (not few-colour, bad size): `out` untouched, the caller keeps Lanczos. Deterministic.
bool UpscaleFewColour(const std::vector<std::uint32_t>& bgra, std::uint32_t w, std::uint32_t h, std::uint32_t scale, std::vector<std::uint32_t>& out);

// Glyph art (ADR 0027): anti-aliased font and UI-text textures, 8..1024 on a side: cut-out (>= 10 % fully transparent), the antialiasing a
// thin rim (at most 35 % of the visible texels partly transparent: smoke and glows are not glyphs), and holding at most 5 inks once the antialiasing ramp between them is merged (palette radius 56 per channel). The runtime draws such
// textures, with or without their replacement, through the sharp text path wherever they appear (glyphs.txt of the pack).
bool IsGlyph(const std::vector<std::uint32_t>& bgra, std::uint32_t w, std::uint32_t h);
// Enlargement of glyph art (`scale` 2..8): UpscaleFewColour's per-ink coverage masks and narrow (about one output pixel) cuts, over the
// merged inks, so the silhouette and the fill/outline boundary are each one crisp transition; no halo. false = not a glyph / bad size.
bool UpscaleGlyph(const std::vector<std::uint32_t>& bgra, std::uint32_t w, std::uint32_t h, std::uint32_t scale, std::vector<std::uint32_t>& out);

// The inks of a glyph texture (alpha in 8-bit file units, 240+ solid; channel-symmetric: byte 0 is whatever channel the caller keeps there).
// mode 1: two inks (lo = darkest ink holding >= 5 % of the visible texels, the outline; hi = brightest ink holding >= 10 % with a channel
// >= 176, the fill) that together hold >= 85 % of the visible texels; mode 2: other glyph art (alpha cut only, colour follows the texels);
// mode 0: not a glyph.
struct GlyphInks {
  int mode = 0;
  std::uint8_t lo[3]{}, hi[3]{};
};
// `uiArt`: also accept any other cut-out art as mode 3 (UI art: logos, button legends), for callers that already know the primitive is screen-space UI.
bool ClassifyGlyph(const std::vector<std::uint32_t>& px, std::uint32_t w, std::uint32_t h, GlyphInks& out, bool uiArt = false);
// The per-pixel kernel of the glyph renderer (the GPU's GlyphSample mirrors it): the 4 x 4 cubic B-spline (C2) field of the alpha (capped
// at `opaque`) around texel coordinate (u, v) (texel centres at +0.5), cut by a smoothstep of half width `hw` at 0.5 of `opaque`; colour in
// mode 1 is the B-spline field of the position between the two inks cut the same way, in mode 2 the alpha-weighted B-spline mean. Taps are
// clamped to the texture or, when `rect` (x0, y0, x1, y1 inclusive) is given, to it. Returns a packed texel (alpha in the top byte), 0 where
// nothing is near.
std::uint32_t GlyphSampleCpu(const std::vector<std::uint32_t>& px, std::uint32_t w, std::uint32_t h, float u, float v, const GlyphInks& ink,
                             float opaque, float hw, const int* rect = nullptr);
// Mode 3 (UI art: logos, button legends; GlyphInks::mode 3): cut-out art of any colours, soft glows allowed, on a screen-space UI primitive.
// Per-pixel kernel (the GPU's UiArtSample mirrors it): alpha is a Catmull-Rom field held to the central 2x2 range, replaced by a crisp
// B-spline cut where the local alpha contrast is high (hard silhouettes crisp, glows smooth); colour is Catmull-Rom (held to the central
// visible texels), turned into a crisp local two-tone where the 4 x 4 taps are strongly bimodal in luminance (letters on a band, outlines).
// Same units and taps/rect clamping as GlyphSampleCpu.
std::uint32_t UiArtSampleCpu(const std::vector<std::uint32_t>& px, std::uint32_t w, std::uint32_t h, float u, float v, float opaque, float hw,
                             const int* rect = nullptr);

// A screen-space 2D primitive (menu text, HUD labels), told from its geometry alone: flat in depth (every vertex at the same z, a
// 3D surface slopes), in the UI's depth bands (menu text near 0, the HUD at the far end) and, for STQ primitives (`useQ`), without
// perspective (the same Q everywhere). The frozen 3D world drawn under a menu (foliage, trees) fails this whatever the frame is.
inline bool IsScreenSpaceUi(const float* z, const float* q, int n, bool useQ) {
  if (n < 3) return false;
  float lo = z[0], hi = z[0];
  for (int i = 1; i < n; ++i) lo = z[i] < lo ? z[i] : lo, hi = z[i] > hi ? z[i] : hi;
  if (hi - lo > 1e-3f) return false;
  if (!(hi <= 0.01f || lo >= 0.99f)) return false;
  if (useQ) {
    if (q[0] == 0.f) return false;
    for (int i = 1; i < n; ++i) {
      const float d = q[i] - q[0];
      if ((d < 0 ? -d : d) > 1e-5f * (q[0] < 0 ? -q[0] : q[0])) return false;
    }
  }
  return true;
}

// Sharp font (reports 93, 100, 119): the game's outlined font atlases, cut sharp from their 1x texels at draw time. By the exact
// content hash of the GS texture: nothing else is touched. HP2_FONT_SHARP=0 turns it off.
constexpr float kFontMaxQuad = 40.0f;  // widest / tallest sample range (texels) taken for one glyph, unless an atlas says otherwise
struct SharpFont {
  std::uint64_t hash;
  std::uint32_t w, h;
  std::uint32_t row;               // texel rows per line of glyphs; 0: the lines are split at the atlas's empty rows
  float maxQuad = kFontMaxQuad;    // (large fonts have larger quads)
  bool cellExact = false;          // today's sample too is nothing outside the glyph's cell (HP2_FONT_CELL=0: off), with or without the cut
  bool keepMenus = false;          // left as before on menu screens other than the pause and its pages
  bool smooth = true;              // the cut's kernel: B-spline along straight edges (no dents at the texel rows), Catmull-Rom at corners
  std::uint8_t plain[12] = {};     // glyph cells (BuildFontCells' numbers, 0 ends) drawn without `smooth`: it would change a hole of theirs
  bool trim = false;               // detached outline dots inside the fill are taken out of the cells (TrimFontSpecks)
};
constexpr SharpFont kSharpFonts[] = {
    {0xC45B333E1F415668ull, 256, 256, 24, 40.0f, false, false, true, {}},  // lists, Help, track facts, "Coastal Parklands"
    {0xA483995FEB1A5199ull, 128, 256, 20, 40.0f, false, false, true, {84}},  // race HUD: lap, lead / trail, record, current and their digits
    {0x1B3F064459C26901ull, 512, 512, 0, 48.0f, true, false, true, {26, 83, 108, 119}},  // wide italic: BUSTED, the pause, front-end menus, results (report 106)
    {0x51EA93415B866E0Dull, 256, 256, 0, 40.0f, true, false, true, {32, 73, 88, 102}},  // heavy condensed: menu text (report 119)
    {0x16BD31EBF8755231ull, 256, 512, 0, 48.0f, true, false, true, {20, 32, 44, 56, 63, 71, 114, 125}},  // upright condensed, 42-row lines: menu screens (report 119)
    {0x9D21E8CF7A0C144Eull, 512, 1024, 0, 64.0f, true, false, true, {2, 9, 31, 36, 44, 54, 63, 70, 75}, true},  // large italic: the screen titles ("World Racing", "Main Menu")
};
constexpr int kSharpFontCount = 6;
constexpr float kFontCovCut = 0.65f;  // silhouette cut: above 0.5 so the faint fringe does not turn into solid outline
constexpr float kFontFillCut = 0.50f;  // fill / outline cut: keeps the fill's area (0.996 and 1.001 of the atlases' own)
constexpr float kFontDarkLum = 0.0f, kFontFillLum = 222.0f;  // the atlases' outline (black) and fill greys
// Index into kSharpFonts, -1 for every other texture.
inline int SharpFontIndex(std::uint64_t hash, std::uint32_t w, std::uint32_t h) {
  for (int i = 0; i < kSharpFontCount; ++i)
    if (kSharpFonts[i].hash == hash && kSharpFonts[i].w == w && kSharpFonts[i].h == h) return i;
  return -1;
}

// The atlas rewritten for the sampler: byte 0 luminance, byte 1 the glyph cell's number (0: none), byte 3 alpha with `opaque` (the
// atlas's largest alpha, returned) scaled to 255. Cells are found in the texels: per line of glyphs, the runs of bright columns; a
// boundary halfway between two runs (between the two glyphs' outlines). `row`: texel rows per line of glyphs; 0: a line is a run of
// rows with any alpha, its cells reaching halfway into the empty rows above and below.
std::vector<std::uint32_t> BuildFontCells(const std::vector<std::uint32_t>& rgba, std::uint32_t w, std::uint32_t h, std::uint32_t row, std::uint32_t& opaque);

// Sets byte 2 of every texel of the `plain` cells: FontSharpPixel and the shader draw those without the smooth kernel.
void MarkPlainCells(std::vector<std::uint32_t>& cells, const std::uint8_t (&plain)[12]);

// The thin slits of an italic font fade out over two texels a row: the cut breaks their ends into separate dark dots. Takes out every
// dark dot under 2 texels of area that is surrounded by fill (raises the luminance of the texels behind it); a slit then ends once.
void TrimFontSpecks(std::vector<std::uint32_t>& cells, std::uint32_t w, std::uint32_t h);

// One sample at (u, v) texels of the glyph in `cell`: 4 x 4 Catmull-Rom of coverage and fill, texels of any other cell count as
// transparent. `hw`: half width of the cuts (about 0.6 x texels per internal pixel). Returns grey RGBA, alpha up to `opaque`.
// FontSharp in gs_gpu.cpp mirrors this line by line.
std::uint32_t FontSharpSample(const std::vector<std::uint32_t>& cells, std::uint32_t w, std::uint32_t h, float u, float v, int cell, float opaque, float hw,
                              bool smooth = false);

// How much of the sharp sample replaces today's: 0 below 1.4 internal pixels per texel (the glyph cannot get sharper there), 1 from
// 1.8. fwx / fwy: texels per internal pixel. 0 also when the sample range (limW x limH texels) is not one glyph's.
float FontSharpWeight(float fwx, float fwy, float limW, float limH, float maxQuad = kFontMaxQuad);

// Cell-exact sampling: true when (u, v) is at least a quarter texel inside the columns of `cell` (a 2x replacement's bilinear then
// reads no other cell).
bool FontCellOwns(const std::vector<std::uint32_t>& cells, std::uint32_t w, std::uint32_t h, float u, float v, int cell);

// Today's sample and the sharp one mixed by `w`, colour weighted by alpha.
std::uint32_t FontSharpBlend(std::uint32_t today, std::uint32_t sharp, float w);

// The shader's whole sharp-font step for one pixel. (u, v): the pixel's own texture coordinate; lim: the quad's sample limits
// (u min, v min, u max, v max), the first and last positions the 1x GS samples; today: the sample at (u, v) clamped to them. A quad
// drawn wider than that has pixels past the limits: there the clamp repeats one column (a grey block without outline), so the sharp
// sample reads the atlas at (u, v) itself, inside the glyph's cell only, and replaces today's entirely.
std::uint32_t FontSharpPixel(const std::vector<std::uint32_t>& cells, std::uint32_t w, std::uint32_t h, std::uint32_t today, float u, float v, const float lim[4],
                             float fwx, float fwy, float opaque, float maxQuad = kFontMaxQuad, bool cut = true, bool cellExact = false, bool smooth = false);

}  // namespace texup
