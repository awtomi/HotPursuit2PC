// Side bars of 4:3 content ("Side bars: Matched edges", ADR 0019): which GS columns of the picture are the content, decided
// from the GPU's per-frame measurement (the first and last column that is not black) with hysteresis, and how far the picture
// moves so that the content sits in the middle of the window. Pure logic (the presenter feeds it; a test checks it).
#pragma once
#include <algorithm>
#include <cstdlib>

namespace sidebars {

struct State {
  bool on = false;       // bars are drawn
  int x0 = 0, x1 = 0;    // the content's columns (first, last + 1)
  int shift = 0;         // columns the picture moves right to centre the content
  bool fresh = false;    // bars just turned on: their colours start from this frame's (nothing older to fade from)
  int cols = 0;          // (the measurement's grid; a new one starts over)
  int cand0 = 0, cand1 = 0, seen = 0;  // bounds measured in `seen` frames in a row
  int full = 0;          // frames in a row with a picture that fills its sides (a race: no bars)
};

constexpr int kAdopt = 2;      // frames before bars appear, or before they move out to content that reaches into them
constexpr int kNarrow = 45;    // frames before bars move in (content narrower than before: a fade, a highlight that moved)
constexpr int kMaxShift = 16;  // the most a picture is moved to centre its content (columns)

// One measurement: content columns m0..m1 (m1 <= m0: nothing visible) of `cols`; `full`: the picture fills both sides on
// most rows (a race; a single menu element that slides out to the side is not). area0..area1 are the columns the content
// is meant to fill: the front end's 4:3 area inside its 16:9 frame. With `clamp`, elements the game draws past it (menu bars
// that stick out) are covered by the bars; without (a movie, which may be wider), the area only serves the centring.
inline void Update(State& s, int m0, int m1, bool full, int cols, int area0, int area1, bool clamp = true) {
  s.fresh = false;
  if (cols != s.cols) s = State{false, 0, 0, 0, false, cols};
  if (m1 <= m0 || (m1 - m0) * 10 < cols * 4) {  // black or little: a fade or a cut - the bars stay as they are
    s.seen = 0;
    return;
  }
  if (full) {  // no bars
    s.seen = 0;
    if (++s.full >= kAdopt) s.on = false, s.shift = 0;
    return;
  }
  s.full = 0;
  if (m0 * 100 < cols * 3 || m1 * 100 > cols * 97) {  // something out to a side, not a full picture: bars stay as they are
    s.seen = 0;                                       // (never turned on by it: a race picture with dark sides)
    return;
  }
  const int x0 = clamp ? std::max(m0, area0) : m0, x1 = clamp ? std::min(m1, area1) : m1;
  if (x1 <= x0) return;
  const bool same = std::abs(x0 - s.cand0) <= 1 && std::abs(x1 - s.cand1) <= 1;
  s.seen = same ? s.seen + 1 : 1;
  if (!same) s.cand0 = x0, s.cand1 = x1;
  if (s.on && std::abs(x0 - s.x0) <= 1 && std::abs(x1 - s.x1) <= 1) return;  // (where they are)
  const bool into = s.on && (x0 < s.x0 || x1 > s.x1);
  if (s.seen < (!s.on || into ? kAdopt : kNarrow)) return;
  s.fresh = !s.on;
  s.on = true;
  s.x0 = s.cand0;
  s.x1 = s.cand1;
  // Content that fills the area up to one side and stops a few columns short of the other was drawn shifted (the EA logo:
  // the game draws the front end's picture 8 GS pixels to the left, its first columns cut off): moved back by the gap.
  const int gap0 = s.x0 - area0, gap1 = area1 - s.x1;
  s.shift = gap0 <= 1 && gap1 > 1 && gap1 <= kMaxShift ? gap1 : gap1 <= 1 && gap0 > 1 && gap0 <= kMaxShift ? -gap0 : 0;
}

// The tail of a known full-screen movie (the EA logo): when the player stops, the game keeps its last picture up and fades it
// out. Until the picture is gone the bars, their centring shift and the movie's look stay exactly as they were (re-measured, the
// picture's columns came out as the whole area and the shift dropped to 0: the logo slid sideways while it faded). Gone = black
// or little left (the same test as Update's "a fade or a cut"); kTailMax presents at most.
constexpr int kTailMax = 120;
inline bool TailGone(int m0, int m1, int cols) { return m1 <= m0 || (m1 - m0) * 10 < cols * 4; }

}  // namespace sidebars
