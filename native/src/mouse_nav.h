// Mouse control of the game's own menus (front end and pause family). The game only knows its pad, so the mouse is turned into
// pad presses: the renderer reads the menu's text glyphs of each frame (position and vertex colour), groups them into rows, and
// tells the selected row by its orange colour; the pointer's row is reached by pressing Up/Down (or Left/Right) one step at a
// time, watching the selection move; a left click is Cross, a right click Triangle, the wheel Left/Right on the selected row.
// This header holds the pure part (row grouping, orange test, orientation, window <-> GS mapping: unit tested); mouse_nav.cpp
// holds the state machine and the thread hand-over.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>

#include "gs_scale.h"

namespace mousenav {

constexpr int kMaxRows = 16;       // a list with more rows is not a menu this can drive
constexpr int kMaxGlyphs = 768;    // glyph-sized sprites of one frame that are looked at
constexpr int kMaxRuns = 160;
constexpr float kFrameW = 512.f, kFrameH = 448.f;  // the GS frame the picture shows (all coordinates here are in it)
constexpr float kMaxSelectedH = 64.f, kMaxSelectedW = 380.f;  // a selected row bigger than this is not text (car select, track strips); the main menu's grows to 60
constexpr float kMaxGlyph = 64.f;   // a text glyph's largest side (the main menu's italic letters are 41 high, a selected one's up to 60)
constexpr float kHoverPadX = 8.f, kHoverPadY = 4.f;
constexpr float kHeaderBottom = 66.f;  // the screen title's banner ends here (list items start below it)
constexpr float kAlignTol = 6.f;    // columns: how far a row's left edge (or centre) may be from the list's to be an item of it
constexpr float kSelectedAlignTol = 16.f;  // ... for the selected row, drawn larger and a little off the others' edge
constexpr float kMinTextRunW = 14.f;  // narrower 1-2 glyph runs are decorations

// One text glyph: its box in the 512x448 frame (as drawn, after any 16:9 shift) and its vertex colour (0..255, 128 = neutral).
struct Glyph {
  float x0, x1, y0, y1;
  float r, g, b;
};

// The selected line of a menu is drawn in orange (measured ~RGB 208..223, 96..111, 0..15), the others in grey (128..143 each).
inline bool IsOrange(float r, float g, float b) {
  return r >= 96.f && r > 1.6f * b + 8.f && r >= g && g > 0.35f * r && g <= 0.8f * r;
}

// The highlight's whole range while it pulses: the orange letters (128,64,0) and their red glow copy (128,0,0), whatever the
// green channel's fade has reached. Grey (r ~ g ~ b) is never warm.
inline bool IsWarm(float r, float g, float b) { return r >= 96.f && r > 1.6f * b + 8.f && g <= 0.8f * r; }

struct Row {
  float x0 = 0, x1 = 0, y0 = 0, y1 = 0;
  int glyphs = 0, orange = 0, runs = 0;
  bool selected = false;
  bool warm = false;      // 40% or more of the glyphs are orange or red: a selected row whose highlight has dimmed
  float warmShare = 0;
  float avgR = 0, avgG = 0, avgB = 0;
  float Cx() const { return 0.5f * (x0 + x1); }
  float Cy() const { return 0.5f * (y0 + y1); }
};

enum class Orient { None, Vertical, Horizontal };

struct Layout {
  int n = 0;
  Row rows[kMaxRows];
  Orient orient = Orient::None;
  int selected = -1;       // the one selected row; -1 none; -2 more than one (ambiguous)
  bool excluded = false;   // too many rows, or the selected one is too big to be a line of text
  int lines = 0, glyphs = 0;
};

namespace detail {
struct Run {  // glyphs that RunsJoin (one word or string)
  gpuscale::HudBox box = {0, 0, 0, 0};
  int glyphs = 0, orange = 0, warm = 0;
  float r = 0, g = 0, b = 0;
  bool selected = false, warmSel = false;
  bool Valid() const { return glyphs > 0; }
};
inline float OverlapY(const gpuscale::HudBox& a, const gpuscale::HudBox& b) {
  return std::min(a.y1, b.y1) - std::max(a.y0, b.y0);
}
inline void AddTo(Row& row, const Run& r) {
  if (row.glyphs == 0) {
    row.x0 = r.box.x0; row.x1 = r.box.x1; row.y0 = r.box.y0; row.y1 = r.box.y1;
  } else {
    row.x0 = std::min(row.x0, r.box.x0); row.x1 = std::max(row.x1, r.box.x1);
    row.y0 = std::min(row.y0, r.box.y0); row.y1 = std::max(row.y1, r.box.y1);
  }
  row.avgR += r.r; row.avgG += r.g; row.avgB += r.b;
  row.glyphs += r.glyphs;
  row.orange += r.orange;
  row.runs += 1;
  row.selected = row.selected || r.selected;
  row.warm = row.warm || r.warmSel;
  row.warmShare = std::max(row.warmShare, r.glyphs > 0 ? static_cast<float>(r.warm) / static_cast<float>(r.glyphs) : 0.f);
}
// The now-playing box of the main menu ("Fever for the Flava", "EA GAMES TRAX") sits in the bottom-left corner and has an orange
// line of its own: its runs are no list items.
inline bool CornerRun(const Run& r) { return r.box.x0 < 40.f && r.box.y0 >= 300.f; }
// A slider's orange knob (2 glyphs, 3 px: Audio Options) and the arrows around the selected line's value (2 glyphs, 10 px:
// Display Options) are no text: they made every slider row "selected" and the selected line a horizontal choice.
inline bool DecorationRun(const Run& r) { return r.glyphs <= 2 && r.box.x1 - r.box.x0 < kMinTextRunW; }
inline void Finish(Row& row) {
  if (row.glyphs > 0) {
    const float k = 1.f / static_cast<float>(row.glyphs);
    row.avgR *= k; row.avgG *= k; row.avgB *= k;
  }
}
}  // namespace detail

// Groups the glyphs into rows and finds the selected one. Glyphs that join (gpuscale::RunsJoin) form a run (a word / a string);
// runs that share a text line (their y ranges overlap) form a line. Several lines at different heights: a vertical list, one row
// per line. A single line of runs, or a line of runs that is the only one of its kind (a dialog's "OK   Cancel" under its
// message): a horizontal choice, one row per run. A run is selected when 40% of its glyphs are orange.
inline void BuildLayoutImpl(const Glyph* allGlyphs, int nAll, Layout& out, bool dropCorner, bool& hadCorner) {
  out = Layout();
  hadCorner = false;
  if (nAll <= 0) return;
  if (nAll > kMaxGlyphs) nAll = kMaxGlyphs;
  // Pieces that touch the frame's side edges, and slivers far taller than wide, are no text: the pause panel's row bands end in
  // glyph-sized caps at 505..512, and a 4x49 piece of the paused scene's sign stands between two items; both chained two item
  // lines into one (rows lost, no selection found: the mouse did nothing in the pause menu).
  static thread_local Glyph inner[kMaxGlyphs];
  int n = 0;
  for (int i = 0; i < nAll; ++i) {
    const Glyph& g = allGlyphs[i];
    if (g.x0 > 0.5f && g.x1 < kFrameW - 0.5f && (g.x1 - g.x0) * 6.f >= g.y1 - g.y0) inner[n++] = g;
  }
  if (n <= 0) return;
  const Glyph* glyphs = inner;
  out.glyphs = n;
  static thread_local gpuscale::HudBox boxes[kMaxGlyphs];
  static thread_local int parent[kMaxGlyphs];
  for (int i = 0; i < n; ++i) {
    boxes[i] = {glyphs[i].x0, glyphs[i].x1, glyphs[i].y0, glyphs[i].y1};
    parent[i] = i;
  }
  gpuscale::JoinRunsSwept(boxes, n, parent, [](int) { return true; });
  auto find = [&](int i) { while (parent[i] != i) i = parent[i] = parent[parent[i]]; return i; };
  static thread_local detail::Run runs[kMaxRuns];
  static thread_local int runOf[kMaxGlyphs];
  int nr = 0;
  for (int i = 0; i < n; ++i) runOf[i] = -1;
  for (int i = 0; i < n; ++i) {
    const int root = find(i);
    if (runOf[root] < 0) {
      if (nr >= kMaxRuns) { out.excluded = true; return; }
      runOf[root] = nr++;
      runs[runOf[root]] = detail::Run();
    }
    detail::Run& r = runs[runOf[root]];
    const gpuscale::HudBox& b = boxes[i];
    r.box = r.glyphs == 0 ? b : gpuscale::RunUnion(r.box, b);
    ++r.glyphs;
    if (IsOrange(glyphs[i].r, glyphs[i].g, glyphs[i].b)) ++r.orange;
    if (IsWarm(glyphs[i].r, glyphs[i].g, glyphs[i].b)) ++r.warm;
    r.r += glyphs[i].r; r.g += glyphs[i].g; r.b += glyphs[i].b;
  }
  for (int i = 0; i < nr; ++i) {
    // (the selected line's glyphs come in two kinds, orange and a red glow/shadow copy: about half of them are orange at rest)
    runs[i].selected = runs[i].orange * 10 >= runs[i].glyphs * 4;
    runs[i].warmSel = runs[i].warm * 10 >= runs[i].glyphs * 4;
  }
  { int k = 0; for (int i = 0; i < nr; ++i) if (!detail::DecorationRun(runs[i])) runs[k++] = runs[i]; nr = k; if (nr == 0) return; }
  for (int i = 0; i < nr; ++i)
    if (detail::CornerRun(runs[i])) hadCorner = true;
  if (hadCorner && dropCorner) {  // the corner's now-playing box
    int k = 0;
    for (int i = 0; i < nr; ++i)
      if (!detail::CornerRun(runs[i])) runs[k++] = runs[i];
    nr = k;
    if (nr == 0) return;
  }
  // lines: runs whose y ranges overlap by half of the smaller height, measured against the line's first run (the union grows with
  // every run and would chain lines that sit closer than their own height, like the pause menu's)
  static thread_local int lineOf[kMaxRuns];
  static thread_local gpuscale::HudBox lineBox[kMaxRuns], lineSeed[kMaxRuns];
  int nl = 0;
  for (int i = 0; i < nr; ++i) {
    int found = -1;
    const float h = std::max(1.f, runs[i].box.y1 - runs[i].box.y0);
    for (int l = 0; l < nl && found < 0; ++l) {
      const float lh = std::max(1.f, lineSeed[l].y1 - lineSeed[l].y0);
      if (detail::OverlapY(runs[i].box, lineSeed[l]) >= 0.5f * std::min(h, lh)) found = l;
    }
    if (found < 0) {
      if (nl >= kMaxRuns) { out.excluded = true; return; }
      found = nl++;
      lineBox[found] = lineSeed[found] = runs[i].box;
    } else {
      lineBox[found] = gpuscale::RunUnion(lineBox[found], runs[i].box);
    }
    lineOf[i] = found;
  }
  out.lines = nl;
  // the line that holds a selected run, and how many runs it has
  int selLine = -1, selRuns = 0;
  static thread_local int runsInLine[kMaxRuns];
  for (int l = 0; l < nl; ++l) runsInLine[l] = 0;
  for (int i = 0; i < nr; ++i) ++runsInLine[lineOf[i]];
  for (int i = 0; i < nr; ++i)
    if (runs[i].selected) { selLine = lineOf[i]; selRuns = runsInLine[selLine]; }
  int sameKind = 0;  // lines with as many runs as the selected line
  if (selLine >= 0)
    for (int l = 0; l < nl; ++l)
      if (runsInLine[l] == selRuns) ++sameKind;
  const bool horizontal = nl >= 1 && (nl == 1 ? nr >= 2 : (selLine >= 0 && selRuns >= 2 && sameKind < 3));
  if (horizontal) {
    const int line = nl == 1 ? 0 : selLine;
    if (runsInLine[line] > kMaxRows) { out.excluded = true; return; }
    // (runs of the line in x order)
    int idx[kMaxRows], m = 0;
    for (int i = 0; i < nr && m < kMaxRows; ++i)
      if (lineOf[i] == line) idx[m++] = i;
    std::sort(idx, idx + m, [&](int a, int b) { return runs[a].box.x0 < runs[b].box.x0; });
    for (int k = 0; k < m; ++k) {
      Row& row = out.rows[out.n++];
      detail::AddTo(row, runs[idx[k]]);
      detail::Finish(row);
    }
    out.orient = Orient::Horizontal;
  } else if (nl >= 2) {
    if (nl > kMaxRows) { out.excluded = true; return; }
    int order[kMaxRows];
    for (int l = 0; l < nl; ++l) order[l] = l;
    std::sort(order, order + nl, [&](int a, int b) { return lineBox[a].y0 + lineBox[a].y1 < lineBox[b].y0 + lineBox[b].y1; });
    // distinct heights only: lines whose centres differ by 6 px or less are one line (a run that missed the overlap test)
    int distinct = 1;
    for (int k = 1; k < nl; ++k)
      if (std::fabs(0.5f * (lineBox[order[k]].y0 + lineBox[order[k]].y1) - 0.5f * (lineBox[order[k - 1]].y0 + lineBox[order[k - 1]].y1)) > 6.f) ++distinct;
    if (distinct >= 2) {
      for (int k = 0; k < nl; ++k) {
        Row& row = out.rows[out.n++];
        for (int i = 0; i < nr; ++i)
          if (lineOf[i] == order[k]) detail::AddTo(row, runs[i]);
        detail::Finish(row);
      }
      out.orient = Orient::Vertical;
    }
  }
  if (out.n == 0) return;
  if (out.orient == Orient::Vertical) {
    // The list's items: the lines of text that line up with each other (the same left edge, or the same centre, within 6 columns).
    // A tagline, the Help prompt, the paused race's HUD and the screen's title (in its banner, or taller than the items) are no
    // items: the selection never steps to them and their orange (the HUD has some) is not a selection. The selected line is drawn
    // larger and a little off the others' edge, so it is accepted within 16 columns.
    bool ok[kMaxRows];
    for (int i = 0; i < out.n; ++i) ok[i] = out.rows[i].y1 > kHeaderBottom;
    int bestCount = 0, bestRef = -1;
    bool bestByEdge = true;
    for (int mode = 0; mode < 2; ++mode)  // 0: left edge, 1: centre (centred lists)
      for (int i = 0; i < out.n; ++i) {
        if (!ok[i]) continue;
        const float ref = mode == 0 ? out.rows[i].x0 : out.rows[i].Cx();
        int count = 0;
        for (int j = 0; j < out.n; ++j)
          if (ok[j] && std::fabs((mode == 0 ? out.rows[j].x0 : out.rows[j].Cx()) - ref) <= kAlignTol) ++count;
        if (count > bestCount) { bestCount = count; bestRef = i; bestByEdge = mode == 0; }  // (ties keep the edge, then the topmost)
      }
    int kept = 0;
    if (bestCount >= 2) {
      const float ref = bestByEdge ? out.rows[bestRef].x0 : out.rows[bestRef].Cx();
      for (int i = 0; i < out.n; ++i) {
        if (!ok[i]) continue;
        const float v = bestByEdge ? out.rows[i].x0 : out.rows[i].Cx();
        const float d = std::fabs(v - ref);
        if (d <= kAlignTol || ((out.rows[i].selected || out.rows[i].warm) && d <= kSelectedAlignTol)) out.rows[kept++] = out.rows[i];
      }
    }
    out.n = kept;
    if (kept >= 3) {  // a title above the items is larger than they are (the selected one is drawn larger too: it stays)
      float heights[kMaxRows];
      int nh = 0;
      for (int i = 0; i < kept; ++i)
        if (!out.rows[i].selected && !out.rows[i].warm) heights[nh++] = out.rows[i].y1 - out.rows[i].y0;
      if (nh >= 3) {
        std::sort(heights, heights + nh);
        const float median = heights[nh / 2];
        int k2 = 0;
        for (int i = 0; i < kept; ++i)
          if (out.rows[i].selected || out.rows[i].warm || out.rows[i].y1 - out.rows[i].y0 <= 1.25f * median) out.rows[k2++] = out.rows[i];
        out.n = kept = k2;
      }
    }
    if (kept < 2) { out = Layout(); return; }  // (one line is not a list: nothing to navigate)
  }
  for (int i = 0; i < out.n; ++i)
    if (out.rows[i].selected) { out.selected = out.selected == -1 ? i : -2; }
  if (out.selected == -1) {  // no row passes the orange test: the one clearly warmest (orange or red) is the selected one, dimmed
    int best = -1, nWarm = 0;
    float bestShare = 0, second = 0;
    for (int i = 0; i < out.n; ++i) {
      if (!out.rows[i].warm) continue;
      ++nWarm;
      const float s = out.rows[i].warmShare;
      if (s > bestShare) { second = bestShare; bestShare = s; best = i; }
      else second = std::max(second, s);
    }
    if (best >= 0 && (nWarm == 1 || bestShare >= second + 0.2f)) {
      out.selected = best;
      out.rows[best].selected = true;
    }
  }
  if (out.selected >= 0) {
    const Row& s = out.rows[out.selected];
    if (s.y1 - s.y0 > kMaxSelectedH || s.x1 - s.x0 > kMaxSelectedW) out.excluded = true;
  }
}

// The menu's layout. The corner's now-playing box is left out when what remains is still a list of two rows or more (the real menu
// wins over the box and its orange line); with nothing else on screen it is all there is.
inline void BuildLayout(const Glyph* glyphs, int n, Layout& out) {
  bool hadCorner = false;
  BuildLayoutImpl(glyphs, n, out, true, hadCorner);
  if (hadCorner && out.n < 2) {
    bool unused = false;
    BuildLayoutImpl(glyphs, n, out, false, unused);
  }
}

// A frame whose highlight is too dim to tell the selected row (selected -1) keeps the last frame's selection while the rows are
// the same ones (each row of `cur` is a row of `prev`, within a few pixels): `cur` becomes `prev`. Rows under the held list (the
// help line) do not count. False: `cur` is left alone.
inline bool HoldSelection(const Layout& prev, Layout& cur) {
  if (cur.selected != -1 || cur.excluded || cur.n <= 0 || prev.selected < 0 || prev.excluded || prev.orient != cur.orient) return false;
  float prevBottom = -1e9f;
  for (int j = 0; j < prev.n; ++j) prevBottom = std::max(prevBottom, prev.rows[j].y1);
  int matched = 0, below = 0;
  for (int i = 0; i < cur.n; ++i) {
    bool found = false;
    for (int j = 0; j < prev.n && !found; ++j)
      found = std::fabs(prev.rows[j].Cy() - cur.rows[i].Cy()) <= 3.f && std::fabs(prev.rows[j].x0 - cur.rows[i].x0) <= kSelectedAlignTol &&
              std::fabs(prev.rows[j].x1 - cur.rows[i].x1) <= 2.f * kSelectedAlignTol;
    if (found) ++matched;
    else if (cur.rows[i].y0 > prevBottom) ++below;
    else return false;
  }
  if (matched < 2 || below > 1) return false;
  cur = prev;
  return true;
}

// The row under a pointer at (gx, gy) of the 512x448 frame, -1 for none. Rows of a vertical list stand for their whole band: the x
// range is the union of the rows' (a row's bar is wider than its text); a horizontal choice uses each run's own box.
inline int HoverRow(const Layout& l, float gx, float gy) {
  if (l.n <= 0 || l.orient == Orient::None) return -1;
  float ux0 = 1e9f, ux1 = -1e9f;
  for (int i = 0; i < l.n; ++i) { ux0 = std::min(ux0, l.rows[i].x0); ux1 = std::max(ux1, l.rows[i].x1); }
  int best = -1;
  float bestD = 1e9f;
  for (int i = 0; i < l.n; ++i) {
    const Row& r = l.rows[i];
    const bool vert = l.orient == Orient::Vertical;  // (a vertical list's bars reach past the text: 3x the pad to the left, 8x to the right)
    const float x0 = (vert ? ux0 : r.x0) - kHoverPadX * (vert ? 3.f : 1.f);
    const float x1 = (vert ? ux1 : r.x1) + kHoverPadX * (vert ? 8.f : 1.f);
    if (gx < x0 || gx > x1 || gy < r.y0 - kHoverPadY || gy > r.y1 + kHoverPadY) continue;
    const float d = l.orient == Orient::Vertical ? std::fabs(r.Cy() - gy) : std::fabs(r.Cx() - gx);
    if (d < bestD) { bestD = d; best = i; }
  }
  return best;
}

// Which pad direction moves the selection from row `from` towards row `to`: 0 none, else the pad bit (PS2 order).
constexpr std::uint16_t kUp = 0x0010, kRight = 0x0020, kDown = 0x0040, kLeft = 0x0080, kTriangle = 0x1000, kCross = 0x4000;
inline std::uint16_t StepBit(const Layout& l, int from, int to) {
  if (from < 0 || to < 0 || from >= l.n || to >= l.n || from == to) return 0;
  if (l.orient == Orient::Vertical) return l.rows[to].Cy() > l.rows[from].Cy() ? kDown : kUp;
  if (l.orient == Orient::Horizontal) return l.rows[to].Cx() > l.rows[from].Cx() ? kRight : kLeft;
  return 0;
}
// Distance along the list's axis between two rows (the progress measure of the stepping).
inline float AxisDistance(const Layout& l, int a, int b) {
  if (a < 0 || b < 0 || a >= l.n || b >= l.n) return 1e9f;
  return l.orient == Orient::Horizontal ? std::fabs(l.rows[a].Cx() - l.rows[b].Cx()) : std::fabs(l.rows[a].Cy() - l.rows[b].Cy());
}

// Window pixels -> the 512x448 GS frame, from the rectangle the picture fills in the window (x, y, w, h in client pixels).
// False when the pointer is outside the picture.
inline bool WindowToGs(const float rect[4], float wx, float wy, float& gx, float& gy) {
  if (rect[2] <= 0.f || rect[3] <= 0.f) return false;
  gx = (wx - rect[0]) / rect[2] * kFrameW;
  gy = (wy - rect[1]) / rect[3] * kFrameH;
  return gx >= 0.f && gx <= kFrameW && gy >= 0.f && gy <= kFrameH;
}
// The other way (tests, logs).
inline void GsToWindow(const float rect[4], float gx, float gy, float& wx, float& wy) {
  wx = rect[0] + gx / kFrameW * rect[2];
  wy = rect[1] + gy / kFrameH * rect[3];
}

// Screens the mouse leaves alone (their layout is not a list of text lines: the car showroom, the track strips).
inline bool ScreenExcluded(const char* name) {
  if (!name || !*name) return true;
  return std::strstr(name, "Car") != nullptr || std::strstr(name, "Track") != nullptr;
}

// ---- state machine (mouse_nav.cpp) -------------------------------------------------------------------------------------
// Settings: "Mouse in game menus" (F1 menu / launcher); HP2_MOUSE_NAV=0 turns the feature off whatever the setting says.
void SetEnabled(bool on);
bool Enabled();
// Window thread: the pointer (client pixels), a button press, the wheel (a notch = 120); the pointer's visibility.
void OnMove(int x, int y);
void OnButton(bool left);
void OnWheel(int delta);
void SetCursorHidden(bool hidden);
// GS thread, once per drawn frame: the frame's menu layout (menu false: no menu screen is up).
void Publish(const Layout& layout, std::uint64_t frame, bool menu);
bool CaptureWanted();  // the renderer collects glyphs only while this is true
// EE thread, once per vertical blank (PadPoll), after the real inputs: the pad buttons the mouse presses this refresh (PS2 bit
// order). `real` = what the keyboard, the controller and the scripts press (anything: the mouse stands back for 30 refreshes),
// `scriptVblanks` = refreshes of the scripted run (-1: none; drives HP2_NAV_FAKE).
std::uint16_t Tick(std::uint64_t vblank, const char* screen, std::uint16_t real, bool overlayOpen, long long scriptVblanks);
// HP2_NAV_LOG=1: lines for native.log (at most 2000 per run), cleared on read; HP2_NAV_LOG=2 adds per-primitive detail (LogDetail).
void Logf(const char* fmt, ...);
bool LogDetail();
bool TakeLog(char* out, std::size_t size);

}  // namespace mousenav
