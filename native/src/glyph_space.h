// Even spacing (ADR 0054). The game steps its pen by each letter's advance and the font's kerning, and cuts both edges of
// every letter to whole PS2 columns: the white between letters jumps by up to a column ("Pl ayer") and letters are drawn up to 6 %
// too wide or narrow. From one line's quads this finds where the pen really was, and places the letters there, each pair whose white
// is far from the font's usual one corrected. A string keeps the width the game gave it. Race clocks, whose characters sit in the
// middle of slots as wide as the widest digit, keep the slots, with narrower ones for the separators.
//
// Pure (tests/test_glyph_shape.cpp); the caller (gs_gpu.cpp) keeps the results by the line's content, so a line is worked out once.
#pragma once
#include "glyph_shape.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <unordered_map>
#include <vector>

namespace glyphs {

struct Quad {  // one letter as the game drew it: GS columns before any 16:9 placement
  int shape = -1;
  float x0 = 0, x1 = 0;
};
struct Segment {  // letters of one string
  int first = 0, count = 0;
  bool clock = false;
  bool solved = false;    // false: no common pen found, the letter keeps its own place and width
  double scale = 0;       // columns per texel
  double origin = 0;      // the pen's start (its mean cut position), from the line's first quad
};
struct Line {
  std::vector<Segment> segments;
  std::vector<double> game, even;  // per letter: the pen in texels from the segment's origin, the game's and ours
};
struct Placed {
  double x = 0, scale = 0;  // the left edge of the letter's atlas rectangle, columns; columns per texel
};

inline bool IsAlnum(unsigned c) {
  return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == 0xAA || c == 0xB5 || c == 0xBA || (c >= 0xC0 && c <= 0xFF && c != 0xD7 && c != 0xF7);
}
inline bool IsSeparator(unsigned c) { return c == '.' || c == ':' || c == '/' || c == ','; }
inline bool IsClockChar(unsigned c) { return (c >= '0' && c <= '9') || c == '-' || c == '+' || c == ' ' || IsSeparator(c); }  // (a time is filled up with blanks, which are drawn)

// The slot of a time's characters, texels: the font's widest digit (10 in the race clock's font, 12 in the results table's).
inline double ClockSlot(const FontData& f) {
  double slot = 0;
  for (const Shape& s : f.shapes)
    if (s.t.code >= '0' && s.t.code <= '9') slot = std::max(slot, static_cast<double>(s.t.advance));
  return slot > 0 ? slot : 10;
}
constexpr double kSeparatorPart = .6;  // of a slot

// The least output pixels a texel at which a font's even letters are drawn: its outline must be a line of its own, 1.75 pixels wide; 1.6 for
// the thin-outlined fonts, whose texels are the limit. A fixed 1.6 left the italic (1B3F, outline 2.16) as the game drew it at 3x and 4x in
// the bar under the menus and in PRESS START (1.2 pixels a texel at 4x): soft, cut at the sides and unevenly spaced.
inline double LeastPixels(const FontSpec& spec) { return std::min(1.6, 1.75 / spec.outline); }
// Whether a line shows its even letters. wide: its quads' widths together, columns; texels: their rectangles' widths together. One answer
// a line: letters cut to whole columns differ, and a line half in one look and half in the other is the worst of both.
inline bool LineShows(const FontSpec& spec, double wide, double texels, double rowsPerTexel, double pixelsPerColumn) {
  return texels > 0 && std::min(wide / texels, rowsPerTexel) * pixelsPerColumn >= LeastPixels(spec);
}

// A letter's tile on rows [y0, y1] with its samples [t0, t1], cut to the rows the game shows of the letter.
struct TileRows {
  float y0, y1, t0, t1;
};
inline TileRows CutRows(TileRows r, float from, float to) {
  const float perRow = r.y1 > r.y0 ? (r.t1 - r.t0) / (r.y1 - r.y0) : 0.0f, y0 = std::clamp(r.y0, from, to), y1 = std::clamp(r.y1, from, to);
  return {y0, y1, r.t0 + (y0 - r.y0) * perRow, r.t0 + (y1 - r.y0) * perRow};
}

// What a pair's step changes by, texels: nothing within a fifth of the usual white, most of the excess beyond it.
inline double PairCorrection(double gap, double usual, double capHeight) {
  const double tol = .2 * usual, cap = .23 * capHeight;
  if (gap > usual + tol) return -std::min(.8 * (gap - usual - tol), cap);
  if (gap < usual - tol) return std::min(usual - tol - gap, cap);
  return 0;
}

// Pens of a string (texels, one a character and the end's). text: shape indices, -1 a blank that the game did not draw. kern: what the
// game itself added after each character (empty: nothing).
inline std::vector<double> EvenPens(const FontData& f, const std::vector<int>& text, const std::vector<double>& kern = {}) {
  const FontSpec& spec = kFontSpecs[f.font];
  const std::size_t n = text.size(), shapes = f.shapes.size();
  std::vector<double> pen(n + 1, 0.0), step(n, 0.0), slack(n, 0.0);
  const auto code = [&](int s) { return s < 0 ? 32u : static_cast<unsigned>(f.shapes[static_cast<std::size_t>(s)].t.code); };
  const auto added = [&](std::size_t i) { return i < kern.size() ? kern[i] : 0.0; };
  double sum = 0, room = 0;
  std::vector<double> gap(n, 1e9);  // the white after each character, 1e9: a blank, or none to speak of
  for (std::size_t i = 0; i + 1 < n; ++i) {
    const int a = text[i], b = text[i + 1];
    if (code(a) == 32 || code(b) == 32) continue;
    gap[i] = static_cast<double>(f.gap[static_cast<std::size_t>(a) * shapes + static_cast<std::size_t>(b)]) + added(i);
    if (gap[i] < 1e8 && IsAlnum(code(a)) && IsAlnum(code(b))) step[i] = PairCorrection(gap[i], spec.median, spec.capHeight);
  }
  // A point or colon between two digits stands in the middle ("3: 04. 30"), not tucked under a 7 by the kerning ("7.387").
  const auto digit = [&](std::size_t i) { return code(text[i]) >= '0' && code(text[i]) <= '9'; };
  for (std::size_t i = 1; i + 1 < n; ++i) {
    if ((code(text[i]) != '.' && code(text[i]) != ':') || !digit(i - 1) || !digit(i + 1) || gap[i - 1] > 1e8 || gap[i] > 1e8) continue;
    const double before = gap[i - 1] - added(i - 1), after = gap[i] - added(i), most = .1 * spec.capHeight;
    // (the white after a 7 is measured from its foot, far to the left: it says nothing here)
    const double left = code(text[i - 1]) == '7' ? 0 : std::clamp((after - before) / 2, -most, most);
    step[i - 1] -= added(i - 1);
    step[i] -= added(i);
    step[i - 1] += left;
    step[i] -= left;
  }
  for (std::size_t i = 0; i + 1 < n; ++i) {
    if (code(text[i]) == 32 || code(text[i + 1]) == 32) slack[i] = .5 * spec.median;
    else if (gap[i] < 1e8) slack[i] = std::max(0.0, step[i] + gap[i] - spec.outline - .12 * spec.median);
    sum += step[i];
    room += slack[i];
  }
  // The string keeps its width: what the corrections add or take is shared by the other gaps, never below the outline.
  for (std::size_t i = 0; i + 1 < n; ++i) step[i] -= sum > 0 ? (room > 0 ? std::min(sum / room, 1.0) * slack[i] : 0) : sum / static_cast<double>(n - 1);
  for (std::size_t i = 0; i < n; ++i)
    pen[i + 1] = pen[i] + (text[i] < 0 ? static_cast<double>(f.space) : static_cast<double>(f.shapes[static_cast<std::size_t>(text[i])].t.advance)) + added(i) + step[i];
  return pen;
}

// The scales the game draws a font at, learned from its longer strings: a short one's own quads leave its scale open by some percent.
class Scales {
 public:
  double Pick(double lo, double hi) const {  // a known one inside lo..hi, else the middle
    const double mid = (lo + hi) / 2;
    double best = 0;
    for (const double s : known_)
      if (s >= lo && s <= hi && (best == 0 || std::abs(s - mid) < std::abs(best - mid))) best = s;
    return best != 0 ? best : mid;
  }
  void Learn(double lo, double hi) {
    if (hi - lo > .015 * lo || known_.size() >= 16) return;
    for (const double s : known_)
      if (s >= lo && s <= hi) return;
    known_.push_back((lo + hi) / 2);
  }

 private:
  std::vector<double> known_;
};

// Reads one line of quads (left to right). Both edges are cut down to whole columns, so a left edge says where the pen was to within
// one column, and two of them bound the scale. Letters are taken together for as long as one pen and one scale explain them all:
// text (up to three undrawn blanks between two letters), with the font's kerning or without, or a clock's slots.
inline Line ReadLine(const FontData& f, const std::vector<Quad>& q, Scales& scales) {
  constexpr double kCut = 1.02;  // a column, and float room
  Line out;
  const int n = static_cast<int>(q.size());
  const double slotWide = ClockSlot(f), separatorSlot = kSeparatorPart * slotWide;
  out.game.assign(q.size(), 0.0);
  out.even.assign(q.size(), 0.0);
  const auto quad = [&](int i) -> const Quad& { return q[static_cast<std::size_t>(i)]; };
  const auto letter = [&](int i) -> const TableGlyph& { return f.shapes[static_cast<std::size_t>(quad(i).shape)].t; };
  struct Reading {
    std::vector<double> pen;
    std::vector<int> blanks;  // before each letter: undrawn blanks; a clock: slots from the letter before (1: the next one)
    double lo = 0, hi = 0;
    bool alive = true;
  };
  for (int first = 0; first < n;) {
    Reading words[2], clock;  // words: kerned, plain
    Reading& text = words[0];
    const double w0 = static_cast<double>(quad(first).x1) - quad(first).x0;
    text.lo = clock.lo = std::max(.02, (w0 - kCut) / letter(first).w);
    text.hi = clock.hi = (w0 + kCut) / letter(first).w;
    text.pen.assign(1, 0.0);
    text.blanks.assign(1, 0);
    words[1] = text;
    clock.pen.assign(1, (slotWide - letter(first).advance) / 2);
    clock.blanks.assign(1, 1);
    clock.alive = IsClockChar(letter(first).code);
    int slot = 0;
    // The scales that also explain letter j with its pen at `pen`; false when there are none.
    const auto fits = [&](const Reading& r, int j, double pen, double& lo, double& hi) {
      lo = r.lo;
      hi = r.hi;
      const double wide = static_cast<double>(quad(j).x1) - quad(j).x0;
      lo = std::max(lo, (wide - kCut) / letter(j).w);
      hi = std::min(hi, (wide + kCut) / letter(j).w);
      for (int i = first; i < j && lo <= hi; ++i) {
        const double step = pen - r.pen[static_cast<std::size_t>(i - first)], seen = static_cast<double>(quad(j).x0) - quad(i).x0;
        if (step <= 0) {  // (kerning can take a narrow letter's whole advance; it says nothing about the scale)
          if (seen <= step * lo + kCut && seen >= step * hi - kCut) continue;
          lo = 1;
          hi = 0;
          break;
        }
        lo = std::max(lo, (seen - kCut) / step);
        hi = std::min(hi, (seen + kCut) / step);
      }
      return lo <= hi;
    };
    int end = first + 1;
    for (; end < n; ++end) {
      double lo = 0, hi = 0;
      for (Reading& r : words) {
        if (!r.alive) continue;
        bool found = false;
        for (int k = 0; k <= 3 && !found; ++k) {
          double next = r.pen.back() + letter(end - 1).advance + k * static_cast<double>(f.space);
          if (&r == &text && k == 0) next += letter(end).Kern(letter(end - 1).code);
          if (fits(r, end, next, lo, hi)) {
            found = true;
            r.pen.push_back(next);
            r.blanks.push_back(k);
            r.lo = lo;
            r.hi = hi;
          }
        }
        r.alive = found;
      }
      if (clock.alive) {
        bool found = false;
        if (IsClockChar(letter(end).code))
          for (int k = 1; k <= 3 && !found; ++k) {
            const double pen = slotWide * (slot + k) + (slotWide - letter(end).advance) / 2;
            if (fits(clock, end, pen, lo, hi)) {
              found = true;
              slot += k;
              clock.pen.push_back(pen);
              clock.blanks.push_back(k);
              clock.lo = lo;
              clock.hi = hi;
            }
          }
        clock.alive = found;
      }
      if (!text.alive && !words[1].alive && !clock.alive) break;
    }
    // The kerned reading, unless the plain one explains more letters or needs no blanks.
    const auto plain = [](const std::vector<int>& blanks, int usual) { return std::all_of(blanks.begin() + 1, blanks.end(), [&](int k) { return k == usual; }); };
    const bool kerned = !(words[1].pen.size() > text.pen.size() || (words[1].pen.size() == text.pen.size() && plain(words[1].blanks, 0) && !plain(text.blanks, 0)));
    if (!kerned) text = words[1];
    Segment s;
    s.first = first;
    s.count = end - first;
    bool separator = false;
    for (int i = first; i < end; ++i) separator = separator || IsSeparator(letter(i).code);
    // (a reading that died may hold one letter less than the segment)
    const std::size_t whole = static_cast<std::size_t>(s.count);
    // (slots can pass for text with a blank here and there: "1 /2")
    const bool asText = text.pen.size() == whole && (plain(text.blanks, 0) || clock.pen.size() < whole || !plain(clock.blanks, 1));
    s.clock = separator && s.count >= 3 && !asText && clock.pen.size() >= std::max<std::size_t>(3, text.pen.size() == whole ? whole : text.pen.size() + 1);
    const Reading& r = s.clock ? clock : text;
    if (r.pen.size() < static_cast<std::size_t>(s.count)) s.count = static_cast<int>(r.pen.size());
    end = first + s.count;
    s.solved = true;
    s.scale = scales.Pick(r.lo, r.hi);
    if (s.count >= 6) scales.Learn(r.lo, r.hi);
    // The pen's start lies between the largest left edge's place and one column above the smallest: its middle, less the half column
    // that a cut takes on average, so that the string stays where it was seen.
    double least = -1e18, most = 1e18;
    for (int i = first; i < end; ++i) {
      const std::size_t k = static_cast<std::size_t>(i - first);
      const double at = static_cast<double>(quad(i).x0) - quad(0).x0 - r.pen[k] * s.scale;
      least = std::max(least, at);
      most = std::min(most, at + 1);
      out.game[static_cast<std::size_t>(i)] = r.pen[k];
    }
    s.origin = (least + most) / 2 - .5;
    if (s.clock) {
      double left = 0;
      for (int i = first; i < end; ++i) {
        const double wide = IsSeparator(letter(i).code) ? separatorSlot : slotWide;
        left += slotWide * (clock.blanks[static_cast<std::size_t>(i - first)] - 1);
        out.even[static_cast<std::size_t>(i)] = left + (wide - letter(i).advance) / 2;
        left += wide;
      }
      // the last digit stays where it is: the game sets its times flush right, one above the other
      const double shift = out.game[static_cast<std::size_t>(end - 1)] - out.even[static_cast<std::size_t>(end - 1)];
      for (int i = first; i < end; ++i) out.even[static_cast<std::size_t>(i)] += shift;
    } else {
      std::vector<int> chars, where;
      std::vector<double> kern;
      for (int i = first; i < end; ++i) {
        chars.insert(chars.end(), static_cast<std::size_t>(text.blanks[static_cast<std::size_t>(i - first)]), -1);
        where.push_back(static_cast<int>(chars.size()));
        chars.push_back(quad(i).shape);
        if (!kerned) continue;
        kern.resize(chars.size(), 0.0);
        if (i + 1 < end && text.blanks[static_cast<std::size_t>(i + 1 - first)] == 0) kern.back() = letter(i + 1).Kern(letter(i).code);
      }
      const std::vector<double> pen = EvenPens(f, chars, kern);
      for (int i = first; i < end; ++i) out.even[static_cast<std::size_t>(i)] = pen[static_cast<std::size_t>(where[static_cast<std::size_t>(i - first)])];
    }
    out.segments.push_back(s);
    first = end;
  }
  return out;
}

// Places lines, the same one worked out once. A running clock must not tremble while its digits change: a string that the last known
// pen on its row still explains keeps that pen.
class Placer {
 public:
  // y: the line's row. The answer is one place a quad, valid until the next call.
  const std::vector<Placed>& Place(const FontData& f, const std::vector<Quad>& q, float y) {
    placed_.resize(q.size());
    if (q.empty()) return placed_;
    std::uint64_t key = 1469598103934665603ull;
    const auto mix = [&](std::uint64_t v) { key = (key ^ v) * 1099511628211ull; };
    mix(static_cast<std::uint64_t>(f.font));
    for (const Quad& one : q) {
      mix(static_cast<std::uint64_t>(one.shape));
      mix(static_cast<std::uint64_t>(std::llround((static_cast<double>(one.x0) - q[0].x0) * 16)));
      mix(static_cast<std::uint64_t>(std::llround((static_cast<double>(one.x1) - one.x0) * 16)));
    }
    auto it = lines_.find(key);
    if (it == lines_.end()) {
      if (lines_.size() >= kKept) lines_.clear();
      it = lines_.emplace(key, ReadLine(f, q, scales_[f.font])).first;
      ++read_;
    }
    const Line& line = it->second;
    for (const Segment& s : line.segments) {
      double scale = s.scale, origin = s.origin + q[0].x0;
      Steady(f.font, y, s, line, q, scale, origin);
      for (int i = s.first; i < s.first + s.count; ++i) {
        const std::size_t k = static_cast<std::size_t>(i);
        placed_[k] = {origin + line.even[k] * scale, scale};
      }
    }
    return placed_;
  }
  std::uint64_t Read() const { return read_; }  // lines worked out so far (tests, diagnostics)

 private:
  static constexpr std::size_t kKept = 4096;
  struct Pen {
    int font = -1, count = 0;
    bool clock = false;
    float y = 0;
    double scale = 0, origin = 0;
  };
  void Steady(int font, float y, const Segment& s, const Line& line, const std::vector<Quad>& q, double& scale, double& origin) {
    for (Pen& p : pens_) {
      if (p.font != font || p.count != s.count || p.clock != s.clock || p.y != y || std::abs(p.origin - origin) > 1.5) continue;
      double least = 1e18, most = -1e18;  // what the game's cuts took off, by that pen: within 0..1 when it explains them
      for (int i = s.first; i < s.first + s.count; ++i) {
        const std::size_t k = static_cast<std::size_t>(i);
        const double cut = p.origin + .5 + line.game[k] * p.scale - q[k].x0;
        least = std::min(least, cut);
        most = std::max(most, cut);
      }
      if (most - least > 1.06) {  // another scale
        p.scale = scale;
        p.origin = origin;
      } else if (least < -.03) {  // moved by no more than it takes: digit after digit this closes in on the true pen
        p.origin -= least;
      } else if (most > 1.03) {
        p.origin -= most - 1;
      }
      scale = p.scale;
      origin = p.origin;
      return;
    }
    pens_[next_] = {font, s.count, s.clock, y, scale, origin};
    next_ = (next_ + 1) % std::size(pens_);
  }
  std::unordered_map<std::uint64_t, Line> lines_;
  Scales scales_[kFontCount];
  Pen pens_[64];
  std::size_t next_ = 0;
  std::uint64_t read_ = 0;
  std::vector<Placed> placed_;
};

}  // namespace glyphs
