// Internal resolution limits (ADR 0020): which scales a render target can have. A GPU target is (fbw * 64) x 1024 GS pixels
// times the scale, and Direct3D 11 textures are at most 16384 pixels per side (8192 on feature level 10). Pure logic (the
// renderer asks; a test checks it).
#pragma once

#include <cmath>
#include <cstdint>

namespace gpuscale {

constexpr int kScales[] = {1, 2, 3, 4, 6, 8, 16};  // the Internal resolution choices, ascending
constexpr int kScaleCount = sizeof kScales / sizeof kScales[0];
constexpr int kLimit11 = 16384;  // largest texture side, feature level 11
constexpr int kLimit10 = 8192;   // feature level 10

// A target of fbw * 64 x height GS pixels at `scale` stays within `limit` pixels per side (inclusive).
inline bool Fits(int fbw, int height, int scale, int limit) {
  const long long w = (fbw < 1 ? 1LL : fbw) * 64 * scale, h = static_cast<long long>(height) * scale;
  return w <= limit && h <= limit;
}

// The largest scale in kScales that is <= `want` and fits (1 always: the PS2's own size is the floor).
inline int Fit(int want, int fbw, int height, int limit) {
  int best = 1;
  for (int s : kScales)
    if (s <= want && Fits(fbw, height, s, limit)) best = s;
  return best;
}

// Rows a new target's texture starts with (GrowTarget adds more when a draw reaches further). The game clears GS memory with
// sprites one 16-bit page wide (64 rows): 256 such targets at 512 rows were 2 GB at 8x.
constexpr int kSmallRows = 64;
inline int InitialTargetRows(unsigned fbw, bool is16, int usual) { return is16 && fbw <= 1 ? kSmallRows : usual; }

// Small targets not drawn, sampled or read for this many refreshes are freed (their picture written back to GS memory first).
constexpr std::uint64_t kIdleTargetRefreshes = 600;
inline bool IdleSmallTarget(unsigned fbw, std::uint64_t now, std::uint64_t lastUsed) {
  return fbw <= 1 && now >= lastUsed + kIdleTargetRefreshes;
}

// The next lower scale in kScales than `scale` (1 stays 1): after a failed allocation.
inline int Lower(int scale) {
  int best = 1;
  for (int s : kScales)
    if (s < scale) best = s;
  return best;
}

// An allocation counts as done only with a success HRESULT (>= 0) and an object: E_OUTOFMEMORY, device removal and every other
// failure take the step-down path.
inline bool Allocated(long hr, bool haveObject) { return hr >= 0 && haveObject; }

// Sample limits along one axis of a flat 2D quad covering [a0, a1] (GS pixels) whose texture coordinate runs from `ua` at a0 with
// slope `s` (texels per pixel, signed). The 1x GS draws only the pixels whose centres (k + 0.5) fall inside the quad, so its
// edge pixels sample at the first and last such centres, which are NOT always half a pixel inside (a fractional edge puts the
// last centre closer to it). Samples at N x stay between those two centres: nothing past what 1x samples, nothing less. `inset`
// (pixels, 0 for textures) pulls both further in (a render target's border texels hold leftovers). Narrower than the inset
// allows: both limits sit at the middle. lo <= hi on return.
inline void AxisLimit(float a0, float a1, float ua, float s, float inset, float& lo, float& hi) {
  float c0 = std::ceil(a0 - 0.5f) + 0.5f + inset, c1 = std::ceil(a1 - 0.5f) - 0.5f - inset;
  if (c0 > c1) c0 = c1 = 0.5f * (a0 + a1);
  const float p = ua + (c0 - a0) * s, q = ua + (c1 - a0) * s;
  lo = p < q ? p : q;
  hi = p < q ? q : p;
}

// A vertex's sample limits (u min, v min, u max, v max) where nothing sets them (1x, nearest filter), and the mark of a quad that shows
// an even letter (ADR 0054). The mark is read from the upper limit: the lower one is just as negative on a quad without limits, and at 1x
// every letter was drawn from the wrong texture. The pixel shader's `even` is the same test.
constexpr float kNoLimits[4] = {-1e9f, -1e9f, 1e9f, 1e9f};
constexpr float kEvenLetter = -4096.0f;
constexpr bool ShowsEvenLetter(const float (&lim)[4]) { return lim[2] < -1000.0f; }

// Soft outlines cut by a sprite's texture rectangle (the HUD's glyphs: the rectangle ends in the middle of the outline's fade,
// the texels just outside it are empty). Per side: how many texels (0..2) the rectangle may grow. Only when the rectangle's
// own edge texel row/column has some alpha (`edgeHasAlpha`) and the next texel(s) outside it, inside the texture, are fully
// transparent along the whole side (`next1Clear`, `next2Clear`: false when out of the texture or not empty). Never grows into
// a visible texel.
inline int ExtraTexels(bool edgeHasAlpha, bool next1Clear, bool next2Clear) {
  if (!edgeHasAlpha || !next1Clear) return 0;
  return next2Clear ? 2 : 1;
}

// The mirror image: a rectangle whose outermost texel row/column holds some alpha but is separated from the rest by a fully
// transparent one (`innerClear`) is a sliver of the neighbouring glyph in the atlas: 1 texel to drop from that side.
inline int StrayTexels(bool edgeHasAlpha, bool innerClear, bool roomToSpare) {
  return edgeHasAlpha && innerClear && roomToSpare ? 1 : 0;
}

// The first and last texel a texture-coordinate range [umin, umax] covers (a coordinate on a texel's centre covers it; one on
// a boundary covers the texel it runs into).
inline int FirstTexel(float umin) { return static_cast<int>(std::floor(umin)); }
inline int LastTexel(float umax) { return static_cast<int>(std::ceil(umax)) - 1; }

// Grows one axis of a flat quad: it covers [a0, a1] (pixels) with texture coordinate ua at a0 and ub at a1 (either order);
// `eMin` texels are added at the lower texture coordinate's end and `eMax` at the higher one's. The texture coordinates move by
// that many texels and the edges by the matching number of pixels (the quad's own texels-per-pixel slope), so the texture keeps
// its scale. A zero slope or no growth: unchanged.
inline void ExtendAxis(float& a0, float& a1, float& ua, float& ub, int eMin, int eMax) {
  const float w = a1 - a0, d = ub - ua;
  if ((eMin == 0 && eMax == 0) || w <= 0.f || d == 0.f) return;
  const float s = std::fabs(d / w);
  if (d > 0.f) {
    a0 -= static_cast<float>(eMin) / s; ua -= static_cast<float>(eMin);
    a1 += static_cast<float>(eMax) / s; ub += static_cast<float>(eMax);
  } else {
    a0 -= static_cast<float>(eMax) / s; ua += static_cast<float>(eMax);
    a1 += static_cast<float>(eMin) / s; ub -= static_cast<float>(eMin);
  }
}

// HUD at the screen's edges (ADR 0021). The 16:9 patch squeezes the race HUD into the middle three quarters of the frame
// (`frameW` GS columns): [frameW/8, 7*frameW/8]. A flat quad inside that band moves out by the squeeze's margin (frameW/8) on
// its own side of the middle; the elements around the middle (rear-view mirror and its rev bar, whose pieces straddle the
// centre) form a dead zone that does not move, so a mirror or a string is never split. The decision is the quad's centre's
// (all glyphs of a string lie on one side). Returns the x offset in GS columns (0: stays).
inline float HudEdgeShift(float x0, float x1, float frameW) {
  const float margin = frameW * 0.125f;
  if (x1 < x0) { const float t = x0; x0 = x1; x1 = t; }
  if (x0 < margin - 2.f || x1 > frameW - margin + 2.f) return 0.f;  // outside the squeezed band: not HUD (the 3D picture)
  const float lo = frameW * (180.f / 512.f), hi = frameW * (330.f / 512.f);  // the mirror's 187..325 plus its frame
  const float c = 0.5f * (x0 + x1);
  if (x0 < lo && x1 > hi) return 0.f;  // spans the whole zone
  if (c <= lo) return -margin;
  if (c >= hi) return margin;
  return 0.f;
}

// A piece that flies from the picture's centre to its place in a corner group (report 108): its 16:9 shift from where it is on the
// path - 0 at `start`, `full` at `edge` and beyond, linear between, so there is no step and no memory of earlier frames.
// `edge` may lie on either side of `start`; take it no farther than the resting centre, so that a resting piece has the full shift.
// The limits, from report 95's per-refresh paths (whole columns; box centres). Stars: flights start at 235 .. 257.5 and rest at
// 393.5 / 404.5 / 416 (X mark 352.5). Wrong-way sign: starts at 229 (box 199..259), rests at 166.5 (box 155..178).
constexpr float kStarsStartCol = 258.f;
constexpr float kStarsEdgeCol = 330.f;  // the right zone's edge (HudEdgeShift)
constexpr float kSignStartCol = 229.f;
constexpr float kSignEdgeCol = 168.f;
inline float FlyInShift(float centre, float start, float edge, float full) {
  const float t = (centre - start) / (edge - start);
  return full * (t <= 0.f ? 0.f : t >= 1.f ? 1.f : t);
}

// Strings of centred text in a race (ADR 0021 addendum). A message such as "You took 7th place" is wider than the dead zone, so
// the per-glyph rule above would send its outer glyphs to the edges and split it. The HUD primitives of a frame (pre-shift
// boxes) are joined into runs (same row, small gaps); a run whose box as a whole stays put keeps all its glyphs where they are
// in the next frame. Only small primitives (glyph-sized) take part: the mirror's frame and the HUD's bars never join a string.
struct HudBox {
  float x0, x1, y0, y1;
};
constexpr float kRunGap = 10.f;      // GS columns between neighbouring glyphs/words of one string
constexpr float kGlyphMax = 40.f;    // largest glyph-sized primitive side
inline bool GlyphSized(const HudBox& b) { return b.x1 - b.x0 <= kGlyphMax && b.y1 - b.y0 <= kGlyphMax; }

// The radar bar under the mirror: ten 16x16-textured cells, rows 84..94, 9 columns wide, drawn by the game at lefts 203 + 10 per cell
// with one column more after the 4th and the 9th (logged boxes, report 109). Returns the x offset that spaces the ten evenly between
// the first and the last (both stay); 0 for every quad that is not one of these cells.
inline float RadarCellEvenDx(const HudBox& b, std::uint32_t texW, std::uint32_t texH) {
  constexpr float kLeft[10] = {203.f, 213.f, 223.f, 233.f, 244.f, 254.f, 264.f, 274.f, 284.f, 295.f};
  if (texW != 16 || texH != 16 || std::fabs(b.y0 - 84.f) > 0.5f || std::fabs(b.y1 - 94.f) > 0.5f || std::fabs(b.x1 - b.x0 - 9.f) > 0.25f) return 0.f;
  for (int i = 0; i < 10; ++i)
    if (std::fabs(b.x0 - kLeft[i]) <= 0.25f) return kLeft[0] + static_cast<float>(i) * ((kLeft[9] - kLeft[0]) / 9.f) - kLeft[i];
  return 0.f;
}

inline bool RunsJoin(const HudBox& a, const HudBox& b) {
  if (b.x0 - a.x1 > kRunGap || a.x0 - b.x1 > kRunGap) return false;
  const float ha = a.y1 - a.y0 > 1.f ? a.y1 - a.y0 : 1.f, hb = b.y1 - b.y0 > 1.f ? b.y1 - b.y0 : 1.f;
  const float lo = a.y0 > b.y0 ? a.y0 : b.y0, hi = a.y1 < b.y1 ? a.y1 : b.y1;
  const float m = (ha < hb ? ha : hb) * 0.5f;
  return hi - lo >= m;
}

// The box that holds both (a remembered element group whose pieces are drawn only every other frame keeps its largest extent).
inline HudBox RunUnion(const HudBox& a, const HudBox& b) {
  return {a.x0 < b.x0 ? a.x0 : b.x0, a.x1 > b.x1 ? a.x1 : b.x1, a.y0 < b.y0 ? a.y0 : b.y0, a.y1 > b.y1 ? a.y1 : b.y1};
}

// Joins the boxes of `n` (those with ok[i]) that RunsJoin into one set each (union-find over `parent`). Swept by x (boxes sorted by
// left edge, the inner loop stops at the first one past the gap), not all pairs: the menus draw up to hundreds of glyphs.
template <class Ok, class Join>
inline void JoinRunsSwept(const HudBox* boxes, int n, int* parent, Ok ok, Join join, float reach) {
  int ord[768];
  int m = 0;
  for (int i = 0; i < n; ++i) if (ok(i)) ord[m++] = i;
  for (int a = 1; a < m; ++a) {  // (insertion sort: the boxes come nearly in x order)
    const int v = ord[a];
    int b = a - 1;
    while (b >= 0 && boxes[ord[b]].x0 > boxes[v].x0) { ord[b + 1] = ord[b]; --b; }
    ord[b + 1] = v;
  }
  auto find = [&](int i) { while (parent[i] != i) i = parent[i] = parent[parent[i]]; return i; };
  for (int a = 0; a < m; ++a)
    for (int b = a + 1; b < m; ++b) {
      if (boxes[ord[b]].x0 - boxes[ord[a]].x0 > reach) break;  // (widest member plus the largest gap: nothing later can join a)
      if (join(boxes[ord[a]], boxes[ord[b]])) parent[find(ord[b])] = find(ord[a]);
    }
}
template <class Ok>
inline void JoinRunsSwept(const HudBox* boxes, int n, int* parent, Ok ok) {  // (members are at most 150 columns wide)
  JoinRunsSwept(boxes, n, parent, ok, [](const HudBox& a, const HudBox& b) { return RunsJoin(a, b); }, 150.f + kRunGap);
}

// The runs of `n` boxes (glyph-sized ones only) with at least `minMembers` members whose box as a whole does not move
// (HudEdgeShift 0) although one of its members alone would. Written to `out` (at most `maxOut`); returns the count.
inline int KeepRuns(const HudBox* boxes, int n, HudBox* out, int maxOut, float frameW, int minMembers = 3) {
  constexpr int kMax = 512;
  if (n > kMax) n = kMax;
  int parent[kMax];
  for (int i = 0; i < n; ++i) parent[i] = i;
  auto find = [&](int i) { while (parent[i] != i) i = parent[i] = parent[parent[i]]; return i; };
  JoinRunsSwept(boxes, n, parent, [&](int i) { return GlyphSized(boxes[i]); });
  int count = 0;
  for (int r = 0; r < n && count < maxOut; ++r) {
    if (!GlyphSized(boxes[r]) || find(r) != r) continue;
    HudBox u = boxes[r];
    int members = 0;
    bool anyMoves = false;
    for (int i = 0; i < n; ++i) {
      if (!GlyphSized(boxes[i]) || find(i) != r) continue;
      ++members;
      if (boxes[i].x0 < u.x0) u.x0 = boxes[i].x0;
      if (boxes[i].x1 > u.x1) u.x1 = boxes[i].x1;
      if (boxes[i].y0 < u.y0) u.y0 = boxes[i].y0;
      if (boxes[i].y1 > u.y1) u.y1 = boxes[i].y1;
      if (HudEdgeShift(boxes[i].x0, boxes[i].x1, frameW) != 0.f) anyMoves = true;
    }
    if (members >= minMembers && anyMoves && HudEdgeShift(u.x0, u.x1, frameW) == 0.f && u.x0 >= frameW * 0.125f - 2.f &&
        u.x1 <= frameW * 0.875f + 2.f)
      out[count++] = u;
  }
  return count;
}

// A glyph box belongs to a kept run when it touches the run's box widened by 16 columns / 24 rows (glyphs of an exit animation
// grow and drift out of the box they were measured in) and is itself no bigger than a glyph (96x64).
inline bool InKeptRun(const HudBox& b, const HudBox* runs, int n) {
  if (b.x1 - b.x0 > 96.f || b.y1 - b.y0 > 64.f) return false;
  for (int i = 0; i < n; ++i)
    if (b.x1 >= runs[i].x0 - 16.f && b.x0 <= runs[i].x1 + 16.f && b.y1 >= runs[i].y0 - 24.f && b.y0 <= runs[i].y1 + 24.f) return true;
  return false;
}

// Strings on a side of the race HUD (the now-playing title) that reach into the dead zone: the run's box decides for all its glyphs.
// The runs (as KeepRuns) whose box as a whole moves by `want` (-64 left, +64 right) although one of its members alone would not.
inline int MoveRuns(const HudBox* boxes, int n, HudBox* out, int maxOut, float frameW, float want, int minMembers = 3) {
  constexpr int kMax = 512;
  if (n > kMax) n = kMax;
  int parent[kMax];
  for (int i = 0; i < n; ++i) parent[i] = i;
  auto find = [&](int i) { while (parent[i] != i) i = parent[i] = parent[parent[i]]; return i; };
  JoinRunsSwept(boxes, n, parent, [&](int i) { return GlyphSized(boxes[i]); });
  int count = 0;
  for (int r = 0; r < n && count < maxOut; ++r) {
    if (!GlyphSized(boxes[r]) || find(r) != r) continue;
    HudBox u = boxes[r];
    int members = 0;
    bool anyDiffers = false;
    for (int i = 0; i < n; ++i) {
      if (!GlyphSized(boxes[i]) || find(i) != r) continue;
      ++members;
      if (boxes[i].x0 < u.x0) u.x0 = boxes[i].x0;
      if (boxes[i].x1 > u.x1) u.x1 = boxes[i].x1;
      if (boxes[i].y0 < u.y0) u.y0 = boxes[i].y0;
      if (boxes[i].y1 > u.y1) u.y1 = boxes[i].y1;
      if (HudEdgeShift(boxes[i].x0, boxes[i].x1, frameW) != want) anyDiffers = true;
    }
    if (want != 0.f && members >= minMembers && anyDiffers && HudEdgeShift(u.x0, u.x1, frameW) == want) out[count++] = u;
  }
  return count;
}

// A glyph belongs to a moved run when its centre lies in the run's box (4 columns/rows of slack).
inline bool InMovedRun(const HudBox& b, const HudBox* runs, int n) {
  if (!GlyphSized(b)) return false;
  const float cx = 0.5f * (b.x0 + b.x1), cy = 0.5f * (b.y0 + b.y1);
  for (int i = 0; i < n; ++i)
    if (cx >= runs[i].x0 - 4.f && cx <= runs[i].x1 + 4.f && cy >= runs[i].y0 - 4.f && cy <= runs[i].y1 + 4.f) return true;
  return false;
}

// The arrest camera's BUSTED picture (16:9, reports 111 and 95): the date (bottom left), the time (bottom right) and "REC" with its
// dot (top right) keep their distance to the picture's edges; BUSTED! and everything else stay. Per quad from what it is, so no
// first-frame jump. Logged boxes: date x 87..196 and time x 368..422, rows 334..356, glyphs of a 256 x 256 atlas; "REC" x 373..398,
// rows 104..126, the same atlas; its dot x 404..413, rows 108..123, a 16 x 16 texture (blinks). The date has room to column 330.
constexpr float kArrestSplitCol = 330.f;
inline float ArrestTextShift(const HudBox& b, std::uint32_t texW, std::uint32_t texH) {
  // The stars panel (X marks, strips, stars: 16-row textures) is drawn on this screen too, 16 rows lower than in the race (rows
  // 91..106, sharing two rows with "REC" as in 4:3): to the right with the rest, at any row it slides to in the upper part.
  if (texH == 16 && (texW == 16 || texW == 32 || texW == 128 || texW == 256) && b.x0 >= 200.f && b.y0 < 160.f && b.y1 - b.y0 <= 60.f && b.x1 - b.x0 <= 128.f)
    return 64.f;
  if (b.x1 - b.x0 > 40.f) return 0.f;  // (no glyph or dot)
  const float cx = 0.5f * (b.x0 + b.x1);
  const bool glyph = texW == 256 && texH == 256, dot = texW == 16 && texH == 16;
  if ((glyph || dot) && b.y0 >= 102.5f && b.y1 <= 127.5f) return cx < kArrestSplitCol ? 0.f : 64.f;
  if (glyph && b.y0 >= 332.5f && b.y1 <= 357.5f) return cx < kArrestSplitCol ? -64.f : 64.f;
  return 0.f;
}

// Strings are made of glyphs only, and every font atlas of the game is at least 128 x 256 texels (A483995F 128x256, C45B333E and
// 3A7980E1 256x256, the large HUD fonts 512x512 and up; report 93). The HUD's icons are not (stars 32x16, X mark 16x16, map marks
// 8x8 / 32x32, wrong-way sign 128x128, the panel's strips 128x16): none of them may join a string (report 108).
inline bool GlyphAtlasSize(std::uint32_t texW, std::uint32_t texH) { return texW >= 128 && texH >= 256; }

// The stars panel at the top right: its strips, X marks and stars (landed, and flying in: they fly with their top on the row) are
// drawn from 16-row textures with their top at row 75 (report 108, probe frames 11070..11849). One group at the right: neither a
// string nor a kept run may decide for one of its pieces (a star in flight: FlyInShift).
inline bool AwardRowPiece(const HudBox& b, std::uint32_t texW, std::uint32_t texH) {
  return texH == 16 && (texW == 16 || texW == 32 || texW == 128 || texW == 256) && std::fabs(b.y0 - 75.f) <= 0.5f && b.x0 >= 200.f &&
         b.x1 <= 450.f && b.x1 - b.x0 <= 128.f;
}

// The coloured marker below the car (16x16, top row 398 always; it changes size: bottom 417..426 and width 12..18 logged; reports 113,
// 112 M2). Its hash was never logged and its colour varies, so it is told by texture size, top row and quad size; no lower bound on
// the height, the smallest sizes may not have been seen. It follows something in the 3D picture,
// and the 16:9 patch narrows the camera and the HUD by the same 0.75 about the centre: the game's own column is already the right
// one, at every x. No corner rule, no kept run and no string may move it (the per-piece rule stepped it 64 columns at 180 and 330).
inline bool CarMarkerPiece(const HudBox& b, std::uint32_t texW, std::uint32_t texH) {
  return texW == 16 && texH == 16 && b.y0 >= 397.5f && b.y0 <= 398.5f && b.y1 > b.y0 && b.y1 <= 427.f && b.x1 - b.x0 <= 20.f;
}

// One decision per string of the race HUD, at any size. A message that grows as it leaves ("150") passes the per-glyph rule's limits
// one digit at a time (column 180, column 330, then the band's edges), each digit jumping 64 columns by itself; it is also too
// big for the runs above (kGlyphMax) long before that. Here the glyphs of a frame are joined whatever their size (gap by glyph
// height), the string's box decides, and while the string is larger than it first was it keeps the decision it had then.
struct StringRun {
  HudBox box;                 // where it was last seen
  float shift;                // the x offset of all its glyphs
  float h0;                   // its smallest height so far
  std::uint64_t seen;         // the drawn frame it was last seen in
  std::uint64_t left, right;  // the frames its left and right ends were last seen in (a refresh can show half a picture)
  std::uint64_t born;
};
struct StringRunSet {
  static constexpr int kMax = 48;
  StringRun run[kMax];
  int n = 0;
};
constexpr float kStringGlyphW = 192.f, kStringGlyphH = 320.f;  // larger pieces are no glyphs
inline float BoxH(const HudBox& b) { return b.y1 - b.y0; }

// A piece that can be a glyph: not wider than 1.25 x its height (the mirror's frame and the HUD's bars are), or small.
inline bool StringPiece(const HudBox& b) {
  const float w = b.x1 - b.x0, h = BoxH(b);
  return w > 0.f && h > 0.f && w <= kStringGlyphW && h <= kStringGlyphH && w <= std::fmax(kGlyphMax, 1.25f * h);
}

// Neighbours in one string: glyphs of like size (within a factor of 2: small text beside a big message is another string), the same
// row, and a gap of at most kRunGap columns or 0.35 x the smaller height. A mark ("." "-" ",": far lower than its neighbour and
// narrow) joins too, its gap measured by the tall one. (Small text passes as a mark; its own string's shift keeps it apart.)
inline bool StringsJoin(const HudBox& a, const HudBox& b) {
  const HudBox& lo = BoxH(a) < BoxH(b) ? a : b;
  const float m = BoxH(lo), t = std::fmax(BoxH(a), BoxH(b));
  const bool mark = m < 0.4f * t && lo.x1 - lo.x0 <= 0.6f * t;
  if (t > 2.f * m && !mark) return false;
  const float gap = std::fmax(kRunGap, 0.35f * (mark ? t : m));
  return b.x0 - a.x1 <= gap && a.x0 - b.x1 <= gap && std::fmin(a.y1, b.y1) - std::fmax(a.y0, b.y0) >= 0.5f * m;
}

// The string's own shift: HudEdgeShift's limits on its centre. One that hangs over the band's edge is still a HUD string.
inline float StringShift(const HudBox& u, float frameW) {
  const float margin = frameW * 0.125f;
  return HudEdgeShift(std::fmax(u.x0, margin), std::fmin(u.x1, frameW - margin), frameW);
}

// The remembered string a piece belongs to (nullptr: none): its centre lies in the string's box, widened by what a string grows and
// moves in a frame, and it is not much taller. In several boxes: one that holds the centre unwidened, then one of the piece's own
// height, then the smallest.
inline const StringRun* FindString(const HudBox& b, const StringRunSet& s) {
  if (!StringPiece(b)) return nullptr;
  const float cx = 0.5f * (b.x0 + b.x1), cy = 0.5f * (b.y0 + b.y1), bh = BoxH(b);
  const StringRun* in = nullptr;
  float area = 0.f;
  int worst = 0;
  for (int j = 0; j < s.n; ++j) {
    const HudBox& o = s.run[j].box;
    const float w = o.x1 - o.x0, h = BoxH(o), mx = 0.1f * w + 4.f, my = 0.15f * h + 2.f;
    if (bh > 1.4f * h || cx < o.x0 - mx || cx > o.x1 + mx || cy < o.y0 - my || cy > o.y1 + my) continue;
    const bool outside = cx < o.x0 || cx > o.x1 || cy < o.y0 || cy > o.y1, otherSize = bh > 1.2f * h || h > 1.2f * bh;
    const int score = (outside ? 2 : 0) + (otherSize ? 1 : 0);
    if (!in || score < worst || (score == worst && w * h < area)) in = &s.run[j], area = w * h, worst = score;
  }
  return in;
}

// End of a drawn frame: the strings among its `n` pieces refresh the remembered ones, or are added (two pieces at least, touching
// the band). Unseen for `hold` frames: gone.
// - Glyphs of two remembered strings with different shifts are not joined: a growing message does not take the standings or the
//   lap times it touches with it. (Except when both are under kStringYoung frames old and of like size: the two halves of a string
//   whose first picture was cut in two.)
// - A refresh can come while the game is still drawing: an end of a string that is not there keeps its place for `hold` frames, so
//   the half that is there neither shrinks the string nor decides for it.
constexpr std::uint64_t kStringYoung = 4;
inline void StringRunsUpdate(StringRunSet& s, const HudBox* boxes, int n, std::uint64_t frame, float frameW, std::uint64_t hold = 8) {
  constexpr int kMax = 512;
  if (n > kMax) n = kMax;
  int parent[kMax], owner[kMax];
  for (int i = 0; i < n; ++i) {
    parent[i] = i;
    const StringRun* o = FindString(boxes[i], s);
    owner[i] = o && 1.67f * BoxH(boxes[i]) >= BoxH(o->box) ? static_cast<int>(o - s.run) : -1;  // (small text over a big message: not its)
  }
  bool gone[StringRunSet::kMax] = {};
  const auto young = [&](int j) { return s.run[j].born + kStringYoung >= frame; };
  auto find = [&](int i) { while (parent[i] != i) i = parent[i] = parent[parent[i]]; return i; };
  const auto join = [&](const HudBox& a, const HudBox& b) {
    if (!StringsJoin(a, b)) return false;
    const int p = owner[&a - boxes], q = owner[&b - boxes];
    if (p < 0 || q < 0 || s.run[p].shift == s.run[q].shift) return true;
    return young(p) && young(q) && std::fmin(BoxH(a), BoxH(b)) >= 0.8f * std::fmax(BoxH(a), BoxH(b));
  };
  JoinRunsSwept(boxes, n, parent, [&](int i) { return StringPiece(boxes[i]); }, join, kStringGlyphW + 0.35f * kStringGlyphH);
  for (int r = 0; r < n; ++r) {
    if (!StringPiece(boxes[r]) || find(r) != r) continue;
    HudBox u = boxes[r];
    int members = 0, same = -1;
    bool conflict = false;
    for (int i = 0; i < n; ++i) {
      if (!StringPiece(boxes[i]) || find(i) != r) continue;
      u = RunUnion(u, boxes[i]);
      ++members;
      const int o = owner[i];
      if (o < 0 || gone[o] || o == same) continue;
      if (same >= 0 && s.run[o].shift != s.run[same].shift && !(young(o) && young(same))) conflict = true;
      if (same < 0 || s.run[o].born < s.run[same].born) same = o;  // (the oldest one goes on)
    }
    if ((members < 2 && same < 0) || u.x1 <= frameW * 0.125f || u.x0 >= frameW * 0.875f) continue;
    if (conflict) {  // (a new piece between two strings bridged them: both stay as they were)
      for (int i = 0; i < n; ++i)
        if (StringPiece(boxes[i]) && find(i) == r && owner[i] >= 0) {
          StringRun& o = s.run[owner[i]];
          o.seen = o.left = o.right = frame;
        }
      continue;
    }
    const float h = BoxH(u);
    if (same < 0) {  // no piece was recognised (pictures were missing): the same row, nearly the same centre, a height within 1.67
      float best = 0.f;
      for (int j = 0; j < s.n; ++j) {
        const StringRun& o = s.run[j];
        const float oh = BoxH(o.box), ow = std::fmax(o.box.x1 - o.box.x0, u.x1 - u.x0);
        const float dx = 0.5f * std::fabs(u.x0 + u.x1 - o.box.x0 - o.box.x1), dy = 0.5f * std::fabs(u.y0 + u.y1 - o.box.y0 - o.box.y1);
        if (gone[j] || o.seen == frame || h > 1.67f * oh || oh > 1.67f * h || dx > 0.25f * ow + 8.f || dy > 0.6f * std::fmax(h, oh)) continue;
        if (same < 0 || dx + dy < best) same = j, best = dx + dy;
      }
    }
    if (same < 0) {
      if (s.n == StringRunSet::kMax) continue;
      same = s.n++;
      s.run[same] = {u, 0.f, h, frame, frame, frame, frame};
    }
    StringRun& o = s.run[same];
    const HudBox was = o.box;
    const float m = 0.1f * (was.x1 - was.x0) + 4.f;
    const bool inside = members < 2 || (u.x0 >= was.x0 - m && u.x1 <= was.x1 + m);  // (one glyph never replaces the box)
    const bool atLeft = !inside || u.x0 <= was.x0 + m, atRight = !inside || u.x1 >= was.x1 - m;
    if (atLeft) o.left = frame;
    if (atRight) o.right = frame;
    o.box.x0 = !atLeft && o.left + hold >= frame ? was.x0 : u.x0;
    o.box.x1 = !atRight && o.right + hold >= frame ? was.x1 : u.x1;
    if (members < 2) continue;  // (one glyph shows an end of its string, but does not keep a string alive)
    o.box.y0 = u.y0;
    o.box.y1 = u.y1;
    o.seen = frame;
    if (h <= 1.05f * o.h0) o.shift = StringShift(o.box, frameW);  // (not grown: where the whole string is now decides)
    if (atLeft && atRight) o.h0 = std::fmin(o.h0, h);
    for (int i = 0; i < n; ++i)  // the other half's run is part of this one now
      if (StringPiece(boxes[i]) && find(i) == r && owner[i] >= 0 && owner[i] != same) gone[owner[i]] = true;
  }
  int k = 0;
  for (int j = 0; j < s.n; ++j)
    if (!gone[j] && s.run[j].seen + hold >= frame) s.run[k++] = s.run[j];
  s.n = k;
}

// A frame of the pause: the strings are not drawn, and are still there afterwards.
inline void StringRunsHold(StringRunSet& s, std::uint64_t frame) {
  for (int j = 0; j < s.n; ++j) s.run[j].seen = s.run[j].left = s.run[j].right = frame;
}

// The glyph pieces of a frame. The two triangles of one quad come one after the other with the same box: one piece.
struct StringPieces {
  static constexpr int kMax = 512;
  HudBox box[kMax];
  int n = 0;
  void Add(const HudBox& b) {
    if (!StringPiece(b) || n >= kMax) return;
    if (n > 0 && box[n - 1].x0 == b.x0 && box[n - 1].x1 == b.x1 && box[n - 1].y0 == b.y0 && box[n - 1].y1 == b.y1) return;
    box[n++] = b;
  }
};

// A right slide-in of the front end (a panel or row bar up to 320 columns wide and 4..60 high, coming from the right and resting
// at 447): while any part is past the band's edge (448.5: a row bar resting at 448..456 neither pops its clip on and off) it
// enters from the frame's real right edge instead of being clipped at 447 (64 columns at least: text glyphs and the Track Select
// carousel's thumbnails past the band are not slide-ins).
inline bool IsRightSlideIn(float xa, float xb, float ya, float yb) {
  return xa >= 100.f && xb > 448.5f && xb <= 560.f && xb - xa <= 320.f && xb - xa >= 64.f && yb - ya <= 60.f && yb - ya >= 4.f;
}

// Whether a glyph / UI-art texture that has an HD pack replacement is drawn through the analytic glyph shader on the 1x texture
// instead (HP2_GLYPH_SHADER=1, an A/B switch; off: the replacement is drawn, as always). Only a classified glyph on the sharp text path.
inline bool UseGlyphShaderPath(bool isGlyph, bool textSharp, bool forceShader) { return forceShader && isGlyph && textSharp; }

// The column where an edge strip meets the quad it continues: the band's edge (448 / 64) when the quad reaches past it - it is
// clipped there (the pause menu's row bars and bottom line end at 455) - else the quad's own edge. The strip takes the colour and
// texture coordinate the quad has at this column: those at the quad's far end differ by its ramp (the bottom line: 4/255).
inline float StripSeamX(float xa, float xb, bool right) { return right ? std::fmin(xb, 448.f) : std::fmax(xa, 64.f); }

// State::scissor's unused bit 15: a HUD primitive, magnified with the sharp bilinear filter (set by HudEdges).
constexpr std::uint64_t kHudSharpBit = 1ull << 15;
// State::scissor's unused bit 31: drawn on a menu screen other than the pause (an atlas with texup::SharpFont::keepMenus is left alone there).
constexpr std::uint64_t kFontMenuBit = 1ull << 31;
// The scissor an edge strip is drawn with: its own clip, and the texture filter the quad it continues was drawn with. The strip's
// state is copied before HudEdges marks the quad sharp; a strip filtered differently shifts a 1-texel bevel by half a texel
// vertically (the pause header's top highlight: a step of 15/255 beside the band).
inline std::uint64_t StripScissor(std::uint64_t strip, std::uint64_t drawnQuad) {
  return (strip & ~kHudSharpBit) | (drawnQuad & kHudSharpBit);
}

// The race HUD is drawn at the far end of the depth range; an additive sprite there (tachometer face, countdown 3-2-1) is HUD art,
// never a brake-light halo (SoftHalo's radial falloff made it dark).
inline bool IsHudFarZ(float z) { return z >= 0.99f; }

// Whether a quad's edge may be extended into the side bars with a strip: a picture of 256x256 or more (the main menu's changing
// preview) is never repeated; its edge strip would toggle on and off with the image.
inline bool EdgeStripAllowed(unsigned tw, unsigned th) { return !(tw >= 256 && th >= 256); }

// The title screen's picture (Press Start): a big picture across the whole band (columns 64..448), not full height (rows 75..259:
// black with a grey rule on top and an orange one below), over a frame the game cleared black edge to edge. Its edge columns are
// continued like a panel's (when they are flat, EdgeUniform) and the side bars go: the sides are the frame's own black, the rules
// and the Press Start bar run on to the window's edges (no blurred mirror beside a black band). Also the race loading screen
// (same layout, no screen name).
inline bool TitleBandPicture(float x0, float x1, float y0, float y1, unsigned tw, unsigned th) {
  return !EdgeStripAllowed(tw, th) && x0 <= 64.5f && x1 >= 447.5f && y1 - y0 >= 100.f && y1 - y0 <= 220.f;
}

// A full-height band layer of the front end is mirrored onto the sides when it is the blueprint grid, or any picture of 64x64 or
// more drawn in the frame's background phase (before any other primitive) of a screen known to be a front-end one.
inline bool FeMirrorLayer(bool grid, bool feActive, bool bgPhase, unsigned tw, unsigned th) {
  return tw >= 64 && th >= 64 && (grid || (feActive && bgPhase));
}

// The value a triangle's Gouraud attribute (a colour channel, alpha) takes at (px, py): the plane through its three vertices,
// extrapolated outside it and kept within the vertices' range. An edge strip continues a quad with the colour its edge has, not
// with the quad's own left-to-right ramp started over. A degenerate triangle gives the vertex nearest in x.
inline float PlaneAt(const float x[3], const float y[3], const float c[3], float px, float py) {
  const float lo = std::fmin(c[0], std::fmin(c[1], c[2])), hi = std::fmax(c[0], std::fmax(c[1], c[2]));
  const float dx1 = x[1] - x[0], dy1 = y[1] - y[0], dx2 = x[2] - x[0], dy2 = y[2] - y[0];
  const float d = dx1 * dy2 - dx2 * dy1;
  if (std::fabs(d) < 1e-6f) {
    int k = 0;
    for (int i = 1; i < 3; ++i)
      if (std::fabs(x[i] - px) < std::fabs(x[k] - px)) k = i;
    return c[k];
  }
  const float dc1 = c[1] - c[0], dc2 = c[2] - c[0];
  const float inv = 1.f / std::copysign(std::fmax(std::fabs(d), 1e-6f), d);  // (|d| >= 1e-6 here; the form keeps C4723 quiet)
  const float a = (dc1 * dy2 - dc2 * dy1) * inv, b = (dx1 * dc2 - dx2 * dc1) * inv;
  const float v = c[0] + a * (px - x[0]) + b * (py - y[0]);
  return v < lo ? lo : v > hi ? hi : v;
}

// How a full-height front-end layer continues past the band (FeGrid): Mirror (a detailed picture: the blueprint grid's lines
// continue across the edge) or Hold (a smooth one - a vignette, a tint ramp: its edge column held flat to the frame's edge; a
// mirrored ramp would double its darkest part at the seam into a dark stripe). `cols` are the layer's samples (luma x alpha, 0..255)
// at 0, 1, 2 ... n-1 GS columns in from its edge, averaged over the rows; a step of more than `detail` between neighbours is detail.
enum class FeExtend { Mirror, Hold };
inline FeExtend FeLayerExtend(const float* cols, int n, float detail = 6.f) {
  for (int i = 1; i < n; ++i)
    if (std::fabs(cols[i] - cols[i - 1]) > detail) return FeExtend::Mirror;
  return FeExtend::Hold;
}

// A layer of evenly spaced vertical lines (the blueprint grid): `p` its profile at texel columns 0, 1, ... n-1 in from the edge.
// Mirrored about the band's edge, the line nearest it would come back as a close pair (a seam); mirrored about that line's
// centre, every line keeps the grid's spacing. Returns the centre (in columns, 0 = the edge column's centre) of the first line
// that does not touch the edge, or -1 when the profile is not such a grid (contrast under `minContrast`, fewer than 3 lines, or
// spacings more than 15 % apart).
inline float FePeriodicAxis(const float* p, int n, float minContrast = 40.f) {
  if (n < 3) return -1.f;
  float lo = p[0], hi = p[0];
  for (int i = 1; i < n; ++i) { lo = std::fmin(lo, p[i]); hi = std::fmax(hi, p[i]); }
  if (hi - lo < minContrast) return -1.f;
  const float thr = lo + 0.5f * (hi - lo);
  float centre[32];
  int k = 0, first = -1;
  for (int i = 0; i < n && k < 32;) {
    if (p[i] <= thr) { ++i; continue; }
    int j = i;
    while (j + 1 < n && p[j + 1] > thr) ++j;
    float w = 0, s = 0;
    for (int m = (i > 0 ? i - 1 : i); m <= (j + 1 < n ? j + 1 : j); ++m) { w += p[m] - lo; s += (p[m] - lo) * static_cast<float>(m); }
    if (i > 0 && j + 1 < n) {  // (a line cut by the edge or by the profile's far end is not counted: its centre is off)
      if (first < 0) first = k;
      centre[k++] = s / w;
    }
    i = j + 1;
  }
  if (k < 3 || first < 0) return -1.f;
  const float mean = (centre[k - 1] - centre[0]) / static_cast<float>(k - 1);
  for (int i = 1; i < k; ++i)
    if (std::fabs(centre[i] - centre[i - 1] - mean) > 0.15f * mean) return -1.f;
  return centre[first];
}

// Kept runs remembered across frames: a string whose width changes from frame to frame ("+150" growing to "+1500") or that is
// missing from one frame keeps its decision (stay put) for `hold` frames, instead of flipping between kept and shifted. A fresh run
// that joins a remembered one (RunsJoin) widens it to the union and refreshes it; unseen ones expire.
struct KeptRunSet {
  static constexpr int kMax = 16;
  HudBox box[kMax];
  std::uint64_t seen[kMax];
  int n = 0;
};
inline void KeptRunsUpdate(KeptRunSet& s, const HudBox* fresh, int k, std::uint64_t frame, std::uint64_t hold = 30) {
  for (int i = 0; i < k; ++i) {
    bool merged = false;
    for (int j = 0; j < s.n && !merged; ++j)
      if (RunsJoin(s.box[j], fresh[i])) {
        s.box[j] = RunUnion(s.box[j], fresh[i]);
        s.seen[j] = frame;
        merged = true;
      }
    if (!merged && s.n < KeptRunSet::kMax) {
      s.box[s.n] = fresh[i];
      s.seen[s.n] = frame;
      ++s.n;
    }
  }
  for (int j = s.n; j-- > 0;)
    if (s.seen[j] + hold < frame) {
      for (int m = j + 1; m < s.n; ++m) s.box[m - 1] = s.box[m], s.seen[m - 1] = s.seen[m];
      --s.n;
    }
}

// The 4:3 band's full-height panel (the pause menu's dim, the Starting Grid's panel: a flat quad over the squeezed band, not
// as wide as the frame). Its presence marks a menu screen: the race HUD rule does not apply to it.
inline bool IsBandPanel(float x0, float x1, float y0, float y1, float frameW) {
  const float w = x1 - x0;
  return x0 <= frameW * (70.f / 512.f) && x1 >= frameW * (442.f / 512.f) && w >= frameW * (370.f / 512.f) &&
         w <= frameW * (460.f / 512.f) && y1 - y0 >= 150.f;
}

// Menu screens in a 16:9 picture (ADR 0021 addendum 2): the game lays its 2D screens out in the middle three quarters of the
// frame (the squeezed 4:3 band, columns frameW/8 .. 7*frameW/8). Per flat element (decided from its box alone, so every frame
// gives the same answer): a quad that touches the band's left and/or right edge runs on to the frame's edge on that side (full
// panels, strips, header bars, rules; a picture as tall as the screen is left to the side bars); a small element in a corner
// of the band (logo, button prompts) moves out by the margin to the same corner of the frame; everything else (centred
// titles, lists, text inside panels) stays.
constexpr float kFrameH = 448.f;  // the GS frame's rows the menu/HUD placement rules are written for (movie_fit.h measures the movie picture: 444)
enum class UiMode { None, Stretch, ExtendLeft, ExtendRight, ShiftLeft, ShiftRight };
inline UiMode UiAnchorMode(float x0, float x1, float y0, float y1, float frameW, float frameH) {
  const float s = frameW / 512.f, margin = frameW * 0.125f;
  const float lo = margin, hi = frameW - margin;
  if (x1 < x0) { const float t = x0; x0 = x1; x1 = t; }
  if (y1 < y0) { const float t = y0; y0 = y1; y1 = t; }
  if (x0 < lo - 8.f * s || x1 > hi + 8.f * s) return UiMode::None;  // (the game's menu panels reach column 454, a few past the band)  // outside the band: not a squeezed 2D element
  const float w = x1 - x0, h = y1 - y0;
  const bool l = x0 <= lo + 3.f * s, r = x1 >= hi - 3.f * s;
  const bool cornerY = y1 <= frameH * (100.f / 448.f) || y0 >= frameH * (335.f / 448.f);
  if (w <= 170.f * s && h <= 110.f * s && cornerY) return UiMode::None;  // (a corner group: UiCornerMode, decided for the whole group)
  if (l && r) return h < frameH * (380.f / 448.f) && h > 0.f ? UiMode::Stretch : UiMode::None;
  if (l && w > 24.f * s && h < frameH * (380.f / 448.f)) return UiMode::ExtendLeft;
  if (r && w > 24.f * s && h < frameH * (380.f / 448.f)) return UiMode::ExtendRight;
  return UiMode::None;
}

// A group of small elements (a logo's sprites, a line of credits text, a button prompt: joined as in KeepRuns, any size of
// member up to a panel's) in a corner of the band moves to the same corner of the frame as a whole. Returns ShiftLeft,
// ShiftRight or None for the group's box; the decision belongs to the group, so no piece is left behind.
inline UiMode UiCornerMode(float x0, float x1, float y0, float y1, float frameW, float frameH) {
  const float s = frameW / 512.f, lo = frameW * 0.125f, hi = frameW - lo;
  if (x1 < x0) { const float t = x0; x0 = x1; x1 = t; }
  if (y1 < y0) { const float t = y0; y0 = y1; y1 = t; }
  if (x1 > hi + 8.f * s) return UiMode::None;  // (past the right edge of the band: leftovers the bars always hid; past the left edge: a slide-in on its way)
  const bool cornerY = y1 <= frameH * (100.f / 448.f) || y0 >= frameH * (335.f / 448.f);
  const float w = x1 - x0, h = y1 - y0, c = 0.5f * (x0 + x1);
  if (cornerY && x1 < lo - 8.f * s && w <= 170.f * s) return UiMode::ShiftLeft;  // (wholly left of the band: a slide-in on its way)
  if (!cornerY || w > 170.f * s || h > 110.f * s) return UiMode::None;
  if (c < lo + 80.f * s) return UiMode::ShiftLeft;
  if (c > hi - 80.f * s) return UiMode::ShiftRight;
  // (resting on the band's edge, not reaching its middle: the main menu's now-playing banner over the Help prompt, 79..221 for
  // a long song title - its centre 150 is past the rule above, and the whole corner stayed in the band, banner over Help)
  if (x0 <= lo + 20.f * s && x1 <= 0.5f * frameW) return UiMode::ShiftLeft;
  if (x1 >= hi - 20.f * s && x0 >= 0.5f * frameW) return UiMode::ShiftRight;
  return UiMode::None;
}

// Whether a primitive takes part in the corner groups (is remembered for them and moved with them). While the pause is up the frozen
// 3D scene is drawn through the menu path too: its hundreds of small triangles filled the list before the logo was reached, and
// merged with the logo's group into one that no longer counted as a corner's. There only the menu's own pieces take part: flat, at
// the far end of depth, depth not written.
inline bool UiGroupPiece(bool paused, float zlo, bool zmsk) { return !paused || (zlo >= 0.99f && zmsk); }

// Which filter samples a texture pack's replacement: [graphics] hd_filter in hp2native.ini or HP2_HD_FILTER. 0 = the shader's
// (ADR 0023), 1 = the GPU's own sampler, no key = automatic (ADR 0051).
constexpr int kHdFilterAuto = -1;
// Automatic: from this internal scale on, the shader's filter on the 3D scene does not fit a 60 FPS frame (ADR 0051).
constexpr int kHdHardwareFromScale = 6;
// Anisotropy of 3D meshes, under either filter.
constexpr int kHdMeshAniso = 16;

// The shader's hd.z for a draw of an HD replacement. Its size is the anisotropic taps; negative selects the GPU's own sampler.
// `taps` is the setting's value at this scale; 3D meshes (triangles with mip levels, e.g. the road) get kHdMeshAniso instead (the
// grazing asphalt keeps its grain). Region-wrapped textures are always sampled by the shader: with a negative value it takes that
// many taps.
inline float HdTapsForDraw(int filter, int scale, int taps, unsigned primType, bool mipped, bool regionWrap) {
  const bool mesh = primType >= 3 && primType <= 5 && mipped;
  const float shader = static_cast<float>(mesh ? kHdMeshAniso : taps);
  if (filter == kHdFilterAuto) return scale >= kHdHardwareFromScale && mesh && !regionWrap ? -shader : shader;
  if (filter == 0) return shader;
  return -static_cast<float>(mesh && !regionWrap ? kHdMeshAniso : taps);
}

// The corner groups among `n` boxes (boxes up to 150 x 100 columns take part): the group's box and direction (-1 left, +1 right)
// for those that shift. At most `maxOut`; returns the count.
inline int UiCornerGroups(const HudBox* boxes, int n, HudBox* out, int* dir, int maxOut, float frameW, float frameH) {
  constexpr int kMax = 768;
  if (n > kMax) n = kMax;
  int parent[kMax];
  bool in[kMax];
  for (int i = 0; i < n; ++i) {
    parent[i] = i;
    in[i] = boxes[i].x1 - boxes[i].x0 <= 150.f && boxes[i].y1 - boxes[i].y0 <= 100.f;
  }
  auto find = [&](int i) { while (parent[i] != i) i = parent[i] = parent[parent[i]]; return i; };
  JoinRunsSwept(boxes, n, parent, [&](int i) { return in[i]; });
  int count = 0;
  for (int r = 0; r < n && count < maxOut; ++r) {
    if (!in[r] || find(r) != r) continue;
    HudBox u = boxes[r];
    for (int i = 0; i < n; ++i) {
      if (!in[i] || find(i) != r) continue;
      u.x0 = boxes[i].x0 < u.x0 ? boxes[i].x0 : u.x0;
      u.x1 = boxes[i].x1 > u.x1 ? boxes[i].x1 : u.x1;
      u.y0 = boxes[i].y0 < u.y0 ? boxes[i].y0 : u.y0;
      u.y1 = boxes[i].y1 > u.y1 ? boxes[i].y1 : u.y1;
    }
    const UiMode m = UiCornerMode(u.x0, u.x1, u.y0, u.y1, frameW, frameH);
    if (m == UiMode::ShiftLeft || m == UiMode::ShiftRight) {
      out[count] = u;
      dir[count++] = m == UiMode::ShiftLeft ? -1 : 1;
    }
  }
  return count;
}

// A corner picture too wide to be a group member (the main menu's NFS logo: ONE 177 x 74 quad of a 512x128 picture, resting
// against the band's right edge at the bottom): it touches the band's left or right edge, lies wholly in a top/bottom corner
// zone, 150..200 columns wide, at most 110 high. Moves out by the margin to that side like a corner group (its centre is too far
// in for UiCornerMode's centre rule; the edge it rests on decides). The caller only asks for textured pictures (not flat bars).
inline UiMode UiCornerPicture(float x0, float x1, float y0, float y1, float frameW, float frameH) {
  const float s = frameW / 512.f, lo = frameW * 0.125f, hi = frameW - lo;
  if (x1 < x0) { const float t = x0; x0 = x1; x1 = t; }
  if (y1 < y0) { const float t = y0; y0 = y1; y1 = t; }
  const float w = x1 - x0, h = y1 - y0;
  if (w <= 150.f * s || w > 200.f * s || h > 110.f * s || x0 < lo - 8.f * s || x1 > hi + 8.f * s) return UiMode::None;
  if (!(y1 <= frameH * (100.f / 448.f) || y0 >= frameH * (335.f / 448.f))) return UiMode::None;
  const bool l = x0 <= lo + 4.f * s, r = x1 >= hi - 4.f * s;
  if (l == r) return UiMode::None;
  return l ? UiMode::ShiftLeft : UiMode::ShiftRight;
}

// Select Car in a 16:9 picture (owner's list, from the 2026-12-02 shots at 2560x1440: 5 px per column, 3.21 px per row). Pure geometry
// (columns of the 512-wide GS frame; the band is columns 64..448); the draws it is applied to are chosen by the SelectCar* tests below.
// ExtendBarToWide: a bar that rests on the band's edge(s) runs to the frame's edge on that side (x range only).
struct XSpan { float x0, x1; };
inline XSpan ExtendBarToWide(float x0, float x1, float frameW) {
  const float s = frameW / 512.f, lo = frameW * 0.125f, hi = frameW - lo;
  if (x1 < x0) { const float t = x0; x0 = x1; x1 = t; }
  return {x0 <= lo + 3.f * s ? 0.f : x0, x1 >= hi - 3.f * s ? frameW : x1};
}
// CenterOnAxis: the dx that puts the box [x0, x1] on the frame's vertical axis.
inline float CenterOnAxis(float x0, float x1, float frameW) { return 0.5f * frameW - 0.5f * (x0 + x1); }
// ShiftRightKeepMargin: the dx that keeps an element's distance from the RIGHT edge of the picture: in 4:3 the band's edge (column
// 448) is the screen's edge, in 16:9 it is the frame's (512): every right-hand element moves by frameW - bandRight.
inline float ShiftRightKeepMargin(float bandRight, float frameW) { return frameW - bandRight; }
// SelectCarTopStrip: the blueprint-grid strip over the top of the band (full band width, from row 0, 60..200 rows high).
inline bool SelectCarTopStrip(float x0, float x1, float y0, float y1, float frameW, float frameH) {
  const float s = frameW / 512.f, k = frameH / 448.f;
  return x0 <= frameW * 0.125f + 3.f * s && x1 >= frameW * 0.875f - 3.f * s && y0 <= 2.f * k && y1 - y0 >= 60.f * k && y1 - y0 <= 200.f * k;
}
// SelectCarColourSelector: the vertical colour column on the right (arrows and swatches: columns 414..427, rows 96..270 in the shot).
// Its pieces are untextured or small textures (16x16): a glyph in the same box (the "k" of "unlock") comes from a font sheet and stays.
inline bool SelectCarColourSelector(float x0, float x1, float y0, float y1, bool tme, unsigned texW, unsigned texH, float frameW, float frameH) {
  if (tme && (texW > 32 || texH > 32)) return false;
  const float s = frameW / 512.f, k = frameH / 448.f;
  return x0 >= 408.f * s && x1 <= 432.f * s && y0 >= 88.f * k && y1 <= 282.f * k;
}
// PanelScreenCornerShift (pause menu, its pages, Starting Grid): one stateless rule for the small elements of the band's top / bottom
// corners (the NFS logo, button prompts), so they do not depend on what the corner groups remembered: the left half of the band moves
// out by the margin, the right half the same way. Returns -1 / +1 / 0 (columns: the margin, 64 at 512).
inline int PanelScreenCornerShift(float x0, float x1, float y0, float y1, float frameW, float frameH) {
  const float s = frameW / 512.f, k = frameH / 448.f, lo = frameW * 0.125f, hi = frameW - lo;
  if (x1 < x0) { const float t = x0; x0 = x1; x1 = t; }
  if (y1 < y0) { const float t = y0; y0 = y1; y1 = t; }
  const bool top = y1 <= 100.f * k, bottom = y0 >= 390.f * k;
  if (!(top || bottom) || x1 - x0 > 150.f * s || y1 - y0 > 110.f * k || x0 < lo - 8.f * s || x1 > hi + 8.f * s) return 0;
  if (x1 <= 0.5f * frameW) return -1;
  if (x0 >= 0.5f * frameW) return 1;
  return 0;
}

// SelectCarNameShift: the dx (columns) of the make / model name texture in the top-left corner: it moves out by the band's margin
// (frameW/8, 64 at 512) so its distance to the picture's LEFT edge is the 4:3 one (20 columns); a pure translation, so size and
// proportions stay (the pixel scale of the band is the 4:3 one). 0 for anything that is not a small top-left piece.
inline float SelectCarNameShift(float x0, float x1, float y0, float y1, float frameW, float frameH) {
  const float s = frameW / 512.f, k = frameH / 448.f, lo = frameW * 0.125f;
  if (x1 < x0) { const float t = x0; x0 = x1; x1 = t; }
  if (y1 < y0) { const float t = y0; y0 = y1; y1 = t; }
  // (own limits, wider than the shared corner rule's 150 columns: the brand + model header is up to 220 columns wide)
  if (y1 > 100.f * k || y1 - y0 > 110.f * k || x1 - x0 > 220.f * s || x0 < lo - 8.f * s || x1 > 0.5f * frameW) return 0.f;
  return -lo;
}
// SelectCarHeaderShift: the car make / model header quad (selcar-tl: x 81..430 y 24..75, 1024x128; one per brand): the whole texture
// moves left by the band's margin (64 at 512) so 81..430 -> 17..366, aligned with the bottom-left Help button. Top quads only
// (y1 <= 110, x0 >= 64, x1 <= 460); the full-band grid strip (64..448, >= 370 wide) is not a header. 0 otherwise.
inline float SelectCarHeaderShift(float x0, float x1, float y0, float y1, float frameW, float frameH) {
  const float s = frameW / 512.f, k = frameH / 448.f;
  if (x1 < x0) { const float t = x0; x0 = x1; x1 = t; }
  if (y1 < y0) { const float t = y0; y0 = y1; y1 = t; }
  if (y1 > 110.f * k || x0 < 64.f * s || x1 > 460.f * s || x1 - x0 >= 370.f * s) return 0.f;
  return -64.f * s;
}
// ScaleU: a texture coordinate scaled about `anchor` by `ratio` (newWidth / origWidth of the quad it is on). A quad extended in x keeps
// its texel size by taking more of the texture (repeat wrap): the Select Car grid bar's squares keep their width.
inline float ScaleU(float u, float anchor, float ratio) { return anchor + (u - anchor) * ratio; }
// SelectCarTransitionQuad: a quad of the car change's sweep / frame-buffer copy: it spans the band (not a small piece).
inline bool SelectCarTransitionQuad(float x0, float x1, float y0, float y1, float frameW, float frameH) {
  const float s = frameW / 512.f, k = frameH / 448.f;
  if (x1 < x0) { const float t = x0; x0 = x1; x1 = t; }
  if (y1 < y0) { const float t = y0; y0 = y1; y1 = t; }
  return x0 <= 70.f * s && x1 >= 440.f * s && y1 - y0 >= 100.f * k;
}
// SelectCarLetterbox: a flat bar (no picture, or a tiny black texture) over the band's full width that rests on the top or bottom of
// the frame: it runs from column 0 to the frame's full width (ExtendBarToWide), one continuous bar edge to edge.
inline bool SelectCarLetterbox(float x0, float x1, float y0, float y1, bool flat, float frameW, float frameH) {
  const float s = frameW / 512.f, k = frameH / 448.f;
  if (x1 < x0) { const float t = x0; x0 = x1; x1 = t; }
  if (y1 < y0) { const float t = y0; y0 = y1; y1 = t; }
  if (!flat || x0 > frameW * 0.125f + 3.f * s || x1 < frameW * 0.875f - 3.f * s) return false;
  const float h = y1 - y0;
  return h >= 8.f * k && h <= 110.f * k && (y0 <= 2.f * k || y1 >= frameH - 2.f * k);
}
// RadarKeepAspectX: the x of a vertex of an element with its own scissor box (the race radar) scaled about the box's left edge
// `anchor` by `k` (1 = off; 4/3 undoes a 3/4 squeeze), then moved by the side anchor shift `d`. The pixel scale of the picture is
// untouched; only the element's own proportions are kept 1:1.
inline float RadarKeepAspectX(float x, float anchor, float k, float d) { return anchor + (x - anchor) * k + d; }

// RadarGroup: the radar is several quads (left half, right half, sweep, icons), each with its own scissor box. They must move as one
// widget: one anchor (the group's left edge) and one side shift (from the group's whole span). A span is [x0, x1] in scissor columns.
struct RadarSpan { int x0, x1; };
// Adds a span to the list (cap entries at most), merging every span it overlaps or touches (gap <= `gap` columns) into one.
inline void RadarSpanAdd(RadarSpan* s, int& n, int cap, int x0, int x1, int gap = 2) {
  RadarSpan m = {x0, x1};
  for (bool again = true; again;) {
    again = false;
    for (int i = 0; i < n; ++i)
      if (s[i].x0 <= m.x1 + gap && m.x0 <= s[i].x1 + gap) {
        m.x0 = m.x0 < s[i].x0 ? m.x0 : s[i].x0;
        m.x1 = m.x1 > s[i].x1 ? m.x1 : s[i].x1;
        s[i] = s[--n];
        again = true;
        break;
      }
  }
  if (n < cap) s[n++] = m;
}
// The group span of [x0, x1] given the spans seen last frame (`prev`) and so far this frame (`cur`): the closure of everything linked to it.
inline RadarSpan RadarGroupSpan(const RadarSpan* prev, int np, const RadarSpan* cur, int nc, int x0, int x1) {
  RadarSpan all[32];
  int n = 0;
  for (int i = 0; i < np && n < 31; ++i) RadarSpanAdd(all, n, 31, prev[i].x0, prev[i].x1);
  for (int i = 0; i < nc && n < 31; ++i) RadarSpanAdd(all, n, 31, cur[i].x0, cur[i].x1);
  RadarSpanAdd(all, n, 32, x0, x1);
  for (int i = 0; i < n; ++i)
    if (all[i].x0 <= x0 && all[i].x1 >= x1) return all[i];
  return {x0, x1};
}

// LightStripMapX: the x of a vertex of a light strip (police radar / pursuit bar cells) under ONE transform for the whole strip: scale k
// about the strip's centre c, then the shared shift d. Every cell goes through the same map, so the gaps between cells stay
// proportional (all multiplied by k) and uniform, unlike a per-quad shift/scale by each quad's own x / width.
inline float LightStripMapX(float x, float c, float k, float d) { return c + d + (x - c) * k; }
// The shared shift of a strip: the decision of its whole box (HudEdgeShift), not of each cell.
inline float LightStripShift(float stripX0, float stripX1, float frameW) { return HudEdgeShift(stripX0, stripX1, frameW); }

// SelectCarMirrorX: the x of a vertex of the top strip's mirrored copy. The axis is the centre of the band's edge column (edge - 0.5 on
// the right, edge + 0.5 on the left), not the column boundary, so the edge column is not repeated (that doubled the grid line).
inline float SelectCarMirrorX(float x, float edge, bool left) { return 2.f * (left ? edge + 0.5f : edge - 0.5f) - x; }
// SelectCarGridU: the top grid's texture coordinate at column x beside the strip, where `uEdge` is the strip's own on that `edge`. Its
// 36 lines are about 14.38 texels apart (each up to 2 off), not a whole number across the picture, so neither a copy nor a mirror of
// the whole strip meets them: the side shows the part of the strip seven lines further in, set so that the first line past the join
// is one spacing from the last one before it. `dudx` in the units of u, `texel` one texel in those units. 64 columns are less than
// seven lines: it never leaves the picture.
inline constexpr float kSelectCarGridPitch = 14.38f, kSelectCarGridInLow = 102.4f, kSelectCarGridInHigh = 99.9f;  // (at u 0, at u 512)
inline bool SelectCarGridPicture(unsigned texW, unsigned texH) { return texW == 512 && (texH == 384 || texH == 512); }
inline float SelectCarGridU(float uEdge, float edge, float x, float dudx, float texel, bool left) {
  const bool low = left == (dudx >= 0.f);  // (the join is at the picture's u 0 end)
  return uEdge + (x - edge) * dudx + (low ? kSelectCarGridInLow : -kSelectCarGridInHigh) * texel;
}
// SelectCarGridSeam: the column where the side takes over from the strip. The picture's last texels at u 512 are cut out (alpha down to
// 0, at the screen's edge in 4:3; a dark notch in every line here), so there the side starts three columns early, under the last
// vertical line (its own line falls on that one), where the thicker line pieces of that cell end too.
inline constexpr float kSelectCarGridTrim = 3.f;
inline float SelectCarGridSeam(float seam, float dudx, bool left) {
  if (left == (dudx >= 0.f)) return seam;  // (the join at u 0 is whole)
  return left ? seam + kSelectCarGridTrim : seam - kSelectCarGridTrim;
}
// TileU: a texture coordinate that runs on past the quad's edge with the quad's own slope.
inline float TileU(float u, float dx, float dudx) { return u + dx * dudx; }

// SelectCarBottomBar: the brand strip (logos, both arrows, the class dividers, the white box, the shade over the logos: rows 372..398,
// textures up to 64 rows high: the white box's is 128x64), one rigid group from column 185 on. Letters are never part of it: font sheets
// have 256 rows or more.
inline bool SelectCarFont(unsigned /*texW*/, unsigned texH) { return texH > 64; }
// SelectCarBottomLogo: what scrolls in the strip: a brand logo (tex 64x64, rows 375..397) or a class divider (8x8).
inline bool SelectCarBottomLogo(float y0, float y1, unsigned texW, unsigned texH, float frameH) {
  const float k = frameH / 448.f;
  return ((texW == 64 && texH == 64) || (texW == 8 && texH == 8)) && y0 >= 374.f * k && y1 <= 398.f * k;
}
inline bool SelectCarBottomBar(float x0, float x1, float y0, float y1, unsigned texW, unsigned texH, float frameW, float frameH) {
  if (SelectCarFont(texW, texH)) return false;
  const float s = frameW / 512.f, k = frameH / 448.f;
  if (x1 < x0) { const float t = x0; x0 = x1; x1 = t; }
  if (y1 < y0) { const float t = y0; y0 = y1; y1 = t; }
  // (a logo or divider is the strip's wherever it has scrolled to: one half out under the '<' starts left of column 185, and the
  // screen's corner rule took it 64 columns to the left)
  if (SelectCarBottomLogo(y0, y1, texW, texH, frameH)) return true;
  // (x1 up to 1.25 frames: the off-window logos (463..575 at 512) belong to the group too, so they collapse instead of staying unshifted)
  return x0 >= 185.f * s - 0.5f && x1 <= frameW * 1.25f && y0 >= 364.f * k && y1 <= 420.f * k;
}
// SelectCarShiftedScissorX1: the right scissor of a shifted carousel / bar piece: at least 564*s, so the shade right of the '>' (486..576) reaches the frame's edge.
inline unsigned SelectCarShiftedScissorX1(unsigned scisX1, float frameW) {
  const unsigned m = static_cast<unsigned>(564.f * (frameW / 512.f));
  return scisX1 > m ? scisX1 : m;
}
// SelectCarBottomBarShift: the strip keeps its 4:3 distance to the picture's right edge (the '>' ends 32 columns from it: 416 -> 480).
// 0 when the piece is not part of the strip.
inline float SelectCarBottomBarShift(float x0, float x1, float y0, float y1, unsigned texW, unsigned texH, float frameW, float frameH) {
  return SelectCarBottomBar(x0, x1, y0, y1, texW, texH, frameW, frameH) ? ShiftRightKeepMargin(frameW * 0.875f, frameW) : 0.f;
}
// SelectCarCountersShift: the "Cars Unlocked / NFS Points" line under the strip (letters from column 209 on, rows 407..426): it keeps
// its 4:3 distance to the right edge, like the strip. 0 for anything else.
inline float SelectCarCountersShift(float x0, float x1, float y0, float y1, unsigned texW, unsigned texH, float frameW, float frameH) {
  const float s = frameW / 512.f, k = frameH / 448.f;
  if (x1 < x0) { const float t = x0; x0 = x1; x1 = t; }
  if (y1 < y0) { const float t = y0; y0 = y1; y1 = t; }
  const bool letter = SelectCarFont(texW, texH) && x1 - x0 <= 32.f * s;
  return letter && x0 >= 200.f * s && x1 <= 456.f * s && y0 >= 404.f * k && y1 <= 430.f * k ? ShiftRightKeepMargin(frameW * 0.875f, frameW) : 0.f;
}
// SelectCarUiLayer: the screen's flat elements (z 0.0039, the band's scissor from column 64); the 3D scene is at z < 0.001.
inline bool SelectCarUiLayer(float z, unsigned scisX0) { return z >= 0.0030f && z <= 0.0050f && scisX0 >= 60; }
// SelectCarSongPanel: the now-playing box's flat backing (rows 344..428, 16x16; from column 79 to a few columns
// past the song's title, so 189 or 221 or more), drawn before its rows and letters.
inline bool SelectCarSongPanel(float x0, float x1, float y0, float y1, unsigned texW, unsigned texH, float frameW, float frameH) {
  const float s = frameW / 512.f, k = frameH / 448.f;
  if (x1 < x0) { const float t = x0; x0 = x1; x1 = t; }
  if (y1 < y0) { const float t = y0; y0 = y1; y1 = t; }
  return texW <= 16 && texH <= 16 && x0 >= 76.f * s && x0 <= 82.f * s && x1 - x0 >= 60.f * s && x1 <= 400.f * s && y0 >= 340.f * k && y0 <= 348.f * k && y1 >= 424.f * k && y1 <= 432.f * k;
}
// SelectCarLeftCornerShift: Help (columns 78..120, rows 398..424) and the now-playing box over it (from column 79, rows 344..428)
// keep their 4:3 distance to the left edge, whether the box shows or not. The strip's pieces and the counters line reach into the
// same columns and are not theirs; the letters of the info panel do too, in the same rows and font, so there the box itself decides
// (`boxX1`: the right edge of its panel, already drawn in this frame; 0: no box). 0: not a piece of either.
inline float SelectCarLeftCornerShift(float x0, float x1, float y0, float y1, unsigned texW, unsigned texH, float boxX1, float frameW, float frameH) {
  const float s = frameW / 512.f, k = frameH / 448.f;
  if (x1 < x0) { const float t = x0; x0 = x1; x1 = t; }
  if (y1 < y0) { const float t = y0; y0 = y1; y1 = t; }
  if (x0 < 76.f * s || x1 > (boxX1 > 0.f ? boxX1 + 4.f * s : 184.f * s) || y0 < 335.f * k || y1 > 432.f * k) return 0.f;
  const bool font = SelectCarFont(texW, texH);
  if (font && x0 >= 200.f * s && y0 >= 404.f * k) return 0.f;  // "Cars Unlocked"
  if (!font && y0 >= 371.f * k && y1 <= 399.f * k) return 0.f;  // the strip (the box's own rows are 366..385, 387..406)
  return -frameW * 0.125f;
}
// SelectCarInfoPanel: the car's figures (Square: Top Speed, 0-60, Power), shown in place of the strip: letters of the 128x256 font
// (columns 185..320, rows 366..418) over three bars (16x16, columns 184..322). It is centred in 4:3, so it is never moved.
inline bool SelectCarInfoPanel(float x0, float x1, float y0, float y1, unsigned texW, unsigned texH, float frameW, float frameH) {
  const float s = frameW / 512.f, k = frameH / 448.f;
  if (x1 < x0) { const float t = x0; x0 = x1; x1 = t; }
  if (y1 < y0) { const float t = y0; y0 = y1; y1 = t; }
  if (texW == 128 && texH == 256) return x0 >= 184.f * s && x1 <= 330.f * s && y0 >= 364.f * k && y1 <= 420.f * k;
  return texW == 16 && texH == 16 && std::fabs(x0 - 184.f * s) <= s && std::fabs(x1 - 322.f * s) <= s && y1 - y0 >= 13.f * k && y1 - y0 <= 15.f * k &&
         y0 >= 368.f * k && y1 <= 417.f * k;
}
// SelectCarBottomSegment: the bar segment x 187..289, rows 372..398 (tex 16x16).
inline bool SelectCarBottomSegment(float x0, float x1, float y0, float y1, unsigned texW, unsigned texH, float frameW, float frameH) {
  const float s = frameW / 512.f, k = frameH / 448.f;
  return texW == 16 && texH == 16 && std::fabs(x0 - 187.f * s) <= 1.f * s && std::fabs(x1 - 289.f * s) <= 1.f * s && y0 >= 371.f * k && y1 <= 399.f * k;
}
// The span the carousel's logos show in (pre-shift columns), as in 4:3: from the '<' (194..206) to the '>' (405..416) with the selected
// brand in the white box (289..314) between them, the outer logos fading under the arrows. The game draws more logos further out.
constexpr float kCarouselLeft = 188.f, kCarouselRight = 422.f;
// CarouselLogoInside: a logo with any part inside that span is drawn (the scissor clips it there); the others collapse.
inline bool CarouselLogoInside(float x0, float x1, float frameW) {
  const float s = frameW / 512.f;
  if (x1 < x0) { const float t = x0; x0 = x1; x1 = t; }
  return x1 > kCarouselLeft * s && x0 < kCarouselRight * s;
}
// The bar segment 187..289 is the shade the logos fade under towards the '<': black on its left edge, clear beside the white box. It moves
// with the logos at its own width (stretched, it left the logo under the '<' several times too bright); SelectCarSegmentFillX is the x of a
// vertex of the piece that covers the columns it leaves free, x0 .. x0 + dx, in the colour of its left edge.
inline float SelectCarSegmentFillX(float x, float x0, float dx) { return x > x0 + 0.5f ? x0 + dx : x0; }
// SelectCarPodiumKeep: the podium piece x 0..237.5, rows 274.8..292.9 (tex 128x128) stays at its original X (no outward extension).
inline bool SelectCarPodiumKeep(float x0, float x1, float y0, float y1, unsigned texW, unsigned texH, float frameW, float frameH) {
  const float s = frameW / 512.f, k = frameH / 448.f;
  return texW == 128 && texH == 128 && x0 <= 1.f * s && std::fabs(x1 - 237.5f * s) <= 1.f * s && y0 >= 274.f * k && y1 <= 293.5f * k;
}
// SelectCarSmokeScissor: the 3D scene's background / smoke draws (z < 0.001) arriving with a 4:3 scissor get the whole framebuffer
// (x 0..fbWidth-1) so the smoke fades at both frame edges instead of being cut at the band. Other draws keep their scissor.
inline unsigned long long SelectCarSmokeScissor(unsigned long long scissor, float z, unsigned fbWidth) {
  if (!(z < 0.001f) || fbWidth == 0) return scissor;
  return (scissor & ~0x07FF07FFull) | (static_cast<unsigned long long>(fbWidth - 1) << 16);
}
// SelectCarPodiumEdge: -1 / +1 when the podium piece touches the frame's left / right edge (to be extended outward), else 0.
constexpr float kSelectCarPodiumExtend = 64.f;
inline int SelectCarPodiumEdge(float x0, float x1, float frameW) {
  if (x0 <= 1.f) return -1;
  if (x1 >= frameW - 1.f) return 1;
  return 0;
}
// The turntable stands left of the middle in 4:3 too (columns 237.5 of 512 for the car's axis, measured): in the 16:9 picture the whole
// 3D scene moves right by this many columns, the car keeps its size.
inline constexpr float kSelectCarCentre = 18.5f;
// SelectCarScene: a triangle of that 3D scene: every vertex at z < 0.001 (the flat elements are at 0.0039), at z 0 only a textured one
// (the clears are not). A flat half-quad across the whole band is a full picture (backdrop, transition copy), not part of the scene.
inline bool SelectCarScene(float zMin, float zMax, bool tme, bool halfQuad, float x0, float x1) {
  if (!(zMin >= 0.f && zMax < 0.001f) || (zMax <= 0.f && !tme)) return false;
  return !(halfQuad && x0 <= 70.f && x1 >= 440.f);
}
// The empty turntable, a picture (512x448) shown over the band while a car loads. It moves with the 3D scene it stands in for. Its
// pool of light is about texel 229, so beside its left edge the picture's own right half, mirrored about the pool, goes on with the
// same brightness (SelectCarTableU); its right edge is dark and only fades out.
inline constexpr std::uint64_t kSelectCarTableHash = 0x6708EDA980C3E67Eull;  // (the texture dump's name)
inline bool SelectCarTableQuad(float x0, float x1, float y0, float y1) {
  return x0 >= 62.f && x0 <= 66.f && x1 >= 440.f && x1 <= 456.f && y0 <= 2.f && y1 >= 446.f;
}
inline float SelectCarTableU(float u) { return 2.f * 229.f - u; }
// SelectCarTableEnd: the column where the mirrored half runs out, with the picture's left edge at `xa` and `perColumn` texels a column.
// From there to the frame's edge its last texel (3 of 255 in the pool's rows) goes down to black, like on the right side.
inline constexpr float kSelectCarTableLast = 511.5f;
inline float SelectCarTableEnd(float xa, float perColumn) { return xa - (kSelectCarTableLast - SelectCarTableU(0.f)) / perColumn; }
// SelectCarPodiumPrim: the podium's floor / left strip / circular mesh: whole-frame scissor (0..511) and z in [0.0002, 0.0006].
inline bool SelectCarPodiumPrim(float z, unsigned scisX0, unsigned scisX1) { return scisX0 == 0 && scisX1 == 511 && z >= 0.0002f && z <= 0.0006f; }
// ForceLinearTex1: TEX1 with MMAG = linear (bit 5) and MMIN = linear (bits 6..8 = 1).
inline unsigned long long ForceLinearTex1(unsigned long long tex1) { return (tex1 & ~0x1E0ull) | (1ull << 5) | (1ull << 6); }

// HoldYoungOriginal (Select Car): a texture with no HD copy on the GPU that is not (yet) known as pending - its request may not have
// been made - is not drawn as its 1x original during its first `window` presents on screen, and only when it is big enough to be
// a picture (>= 64 x 64; small pieces are UI parts that never have a replacement worth waiting for). `since` = 0: first use at `now`.
inline bool HoldYoungOriginal(bool onSelectCar, bool pending, bool hasHdOnGpu, unsigned w, unsigned h, std::uint64_t now, std::uint64_t since, std::uint64_t window) {
  if (!onSelectCar || pending || hasHdOnGpu || w < 64 || h < 64) return false;
  return since == 0 || now <= since + window;
}

// HoldPendingHd (Select Car car change): a texture whose replacement is still loading (pending, nothing on the GPU yet) is not drawn
// as its 1x original - a pixelated flash before the HD copy pops in - for at most `maxHold` presents since its first request. After
// that (a load that never finishes) the original shows. `since` = 0: the first request, noted by the caller at `now`.
inline bool HoldPendingHd(bool onSelectCar, bool pending, bool hasHdOnGpu, std::uint64_t now, std::uint64_t since, std::uint64_t maxHold) {
  if (!onSelectCar || !pending || hasHdOnGpu) return false;
  return since == 0 || now <= since + maxHold;
}

// A corner group's flat backing panel (the main menu's now-playing banner: 110 x 84, bottom left) drawn over elements of the
// same corner that came before it in the frame (the Help prompt, 398..424): the game itself lays the banner over the prompt for
// the ~5 s it shows (4:3 too). In a 16:9 picture the banner's corner has room above it, so the banner (panel and everything
// drawn inside it after it) is lifted until its bottom clears the covered elements by `gap` rows. Returns the lift in rows
// (0: nothing covered in the panel's lower half, or no room). `earlier`: this frame's elements drawn before the panel; boxes
// not smaller than the panel (its own other half) do not count.
inline float UiPanelLift(const HudBox& p, const HudBox* earlier, int n, float frameH, float gap = 4.f) {
  const float w = p.x1 - p.x0, h = p.y1 - p.y0;
  if (w < 48.f || w > 150.f || h < 40.f || h > 100.f || p.y0 < frameH * (335.f / 448.f)) return 0.f;
  float top = p.y1;
  for (int i = 0; i < n; ++i) {
    const HudBox& b = earlier[i];
    if (b.x1 - b.x0 >= w - 4.f && b.y1 - b.y0 >= h - 4.f) continue;  // (the panel's own other half, or something as big)
    if (b.x1 <= p.x0 || b.x0 >= p.x1 || b.y1 <= p.y0 || b.y0 >= p.y1) continue;  // not under the panel
    if (b.y0 < p.y0 + 0.5f * h) continue;  // only what the panel covers in its lower half
    top = b.y0 < top ? b.y0 : top;
  }
  if (top >= p.y1) return 0.f;
  const float lift = p.y1 - top + gap;
  return p.y0 - lift >= frameH * (100.f / 448.f) ? lift : 0.f;  // (stays below the top corner zone)
}

// The automatic choice again, once a primitive's vertices are known: the interface keeps the shader's filter, so it looks as
// before. Two kinds of draw. Those at the far end of depth (IsHudFarZ: the race HUD and the pause menu, the HUD's tilted map among
// them): HdTapsForDepth. `zMax`: the primitive's largest depth.
inline float HdTapsForDepth(int filter, float taps, float zMax) {
  return filter == kHdFilterAuto && taps < 0.f && IsHudFarZ(zMax) ? -taps : taps;
}

// The depth buffer the front-end menus are drawn with: ZBUF's base 0x100 (ZBP) with the 16-bit format PSMZ16S (low nibble 0xA).
// The race draws its world with a PSMZ24 buffer at that base, and its mirror view with a PSMZ16S buffer at another one.
inline bool IsFrontEndDepth(std::uint64_t zbuf) { return (zbuf & 0x1FF) == 0x100 && ((zbuf >> 24) & 0xF) == 0xA; }

// And the front-end menus, drawn far below that depth: q exactly 1 on every vertex (no perspective) AND their own depth buffer.
// q alone would also take the race's mirror frame and particles; their Z does not separate them (the menus' layers and the mirror
// frame share values). AsksForQ: from the draw state alone, whether q matters (a race's primitives must not pay for reading it);
// HdTapsForFrontEnd: the answer for such a primitive, `flatQ` = every vertex has q = 1.
inline bool AsksForQ(int filter, float taps, std::uint64_t zbuf) { return filter == kHdFilterAuto && taps < 0.f && IsFrontEndDepth(zbuf); }
inline float HdTapsForFrontEnd(float taps, bool flatQ) { return taps < 0.f && flatQ ? -taps : taps; }

// Extends a flat quad's x range that covers the squeezed 4:3 band to the whole frame (x0 -> 0, x1 -> frameW) on the side(s) it
// touches: used for the game's letterbox bars and the menu panels in a 16:9 picture.
inline float ExtendLeft(float x, float frameW) { return x <= frameW * (70.f / 512.f) ? 0.f : x; }
inline float ExtendRight(float x, float frameW) { return x >= frameW * (440.f / 512.f) ? frameW : x; }

// Anisotropic filtering (ADR 0023; HdSample in gs_gpu.cpp does the same per pixel): a pixel covers an ellipse of `major` x `minor`
// texels; taps along the long axis (at most `maxTaps`) and the mip level of what is left of it.
struct Aniso {
  float taps, lod;
};
inline Aniso AnisoPlan(float major, float minor, float maxTaps, float lastLevel) {
  if (minor < 1e-6f) minor = 1e-6f;
  float taps = std::ceil(major / minor - 0.01f);
  taps = taps < 1.f ? 1.f : (taps > maxTaps ? (maxTaps < 1.f ? 1.f : maxTaps) : taps);
  float lod = std::log2(std::fmax(major / taps, 1e-6f));
  lod = lod < 0.f ? 0.f : (lod > lastLevel ? lastLevel : lod);
  return {taps, lod};
}

// Asphalt LOD bias for 3D draws (TEX1.K as float `kb`): the exponent of the footprint factor 2^bias, clamp(kb - 1.5, -3, -0.75). It is
// carried apart from the HD scale: hd.x must stay the integer texel scale (the shader indexes the replacement with int(hd.x) >> level),
// and gx/gy = d * hd.x * 2^bias equal the old d * (hd.x * 2^bias), so the LOD is unchanged.
inline float AsphaltLodBias(float kb) {
  const float v = kb - 1.5f;
  return v < -3.0f ? -3.0f : (v > -0.75f ? -0.75f : v);
}

constexpr std::uint64_t kSignHash = 0x747EF52BFCB500DEull;  // the wrong-way sign's texels (the texture dump's name)

// Corner groups are learned from a finished frame and place the next one, so a piece's first frame has no group yet and shows it
// at its 4:3 place (report 108). Whether this frame's `group` has such a piece: a member of `boxes` marked in `unplaced` (a depth-
// masked 2D piece no rule moved) inside it. Only groups that can be seen: 16 x 16 at least, on the 512 x 448 picture's band (the
// 3D menus form sub-pixel and off-picture groups all the time).
inline bool UiGroupShowsUnplaced(const HudBox& group, const HudBox* boxes, const std::uint8_t* unplaced, int n) {
  if (group.x1 - group.x0 < 16.f || group.y1 - group.y0 < 16.f || group.x0 < 56.f || group.x1 > 456.f || group.y0 < 0.f || group.y1 > 448.f) return false;
  for (int i = 0; i < n; ++i)
    if (unplaced[i] && boxes[i].x0 >= group.x0 - 0.5f && boxes[i].x1 <= group.x1 + 0.5f && boxes[i].y0 >= group.y0 - 0.5f && boxes[i].y1 <= group.y1 + 0.5f) return true;
  return false;
}

// Such a frame is not shown: the picture before it stays. Only in the first kFrames drawn frames of a screen and kMax times at most.
// The frame's page may be shown at this refresh or at a later one (double buffer): the order waits kWait refreshes for it. Once
// held it stays held at every refresh that shows the same page with the same content (`serial`: the target's draw / upload
// count), so it cannot come one refresh late; kRepeats bounds it (a picture drawn once and then only shown still appears).
struct UiHold {
  static constexpr int kFrames = 8, kMax = 2, kWait = 4, kRepeats = 60;
  int since = kFrames, held = 0, wait = 0, repeats = 0;  // wait > 0: not shown yet; repeats > 0: held, this many more times at most
  std::uint32_t page = 0;
  std::uint64_t serial = 0;
  void Frame(bool changed, bool unplaced, std::uint32_t drawnPage) {  // the end of a drawn frame
    if (changed) since = held = 0;
    if (since >= kFrames) return;
    ++since;
    if (unplaced && held < kMax) {
      ++held;
      page = drawnPage;
      wait = kWait;
      repeats = 0;
    }
  }
  bool Skip(std::uint32_t shownPage, std::uint64_t shownSerial) {  // a refresh about to show `shownPage`
    if (wait > 0) {
      --wait;
      if (shownPage != page) return false;
      wait = 0;
      serial = shownSerial;
      repeats = kRepeats;
      return true;
    }
    if (repeats <= 0 || shownPage != page) return false;
    if (shownSerial != serial) {  // drawn again: another picture
      repeats = 0;
      return false;
    }
    --repeats;
    return true;
  }
};

}  // namespace gpuscale
