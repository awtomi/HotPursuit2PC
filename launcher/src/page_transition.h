// The launcher's page-to-page transitions (ADR 0037 / 0039 addendum): pure logic, no drawing and no clock (the caller passes the time in
// milliseconds). A style turns "time since the page changed" into where the old and the new page are, how opaque, and (for the game
// style) how far each row of the page lags. Unit-tested in launcher/tests/test_page_transition.cpp.
//   Game  the game's own menus: the old page leaves to the right, the new one enters from the right, clipped at the panel edge (no
//         fade); the rows are staggered (the top one lands first, lower ones lag by up to ~175 px at the 960 px reference width).
//   Slide the whole page moves 28 px with an ease-out and a short fade; forward comes from the right, back from the left.
//   Fade  a crossfade with the new page rising 10 px.
//   Wipe  a slanted wipe reveals the new page from the left.
//   Off   instant (also forced by "Reduce animations and effects").
#pragma once
#include <algorithm>
#include <cmath>
#include <cstring>

namespace pagetrans {

enum class Style { Game = 0, Slide = 1, Fade = 2, Wipe = 3, Off = 4 };
inline constexpr int kStyleCount = 5;
inline constexpr Style kDefaultStyle = Style::Slide;

inline const char* Id(Style s) {
  switch (s) {
    case Style::Game: return "game";
    case Style::Slide: return "slide";
    case Style::Fade: return "fade";
    case Style::Wipe: return "wipe";
    case Style::Off: return "off";
  }
  return "slide";
}
// The ini value; anything unknown (or missing) is the default.
inline Style Parse(const char* text) {
  if (text)
    for (int i = 0; i < kStyleCount; ++i)
      if (std::strcmp(text, Id(static_cast<Style>(i))) == 0) return static_cast<Style>(i);
  return kDefaultStyle;
}
inline Style FromInt(int v) { return v >= 0 && v < kStyleCount ? static_cast<Style>(v) : kDefaultStyle; }
// What is really used: Reduce animations and effects (or a mode that draws settled pictures) forces Off.
inline Style Effective(Style chosen, bool reduceMotion, bool disabled) { return reduceMotion || disabled ? Style::Off : chosen; }

inline float Clamp01(double v) { return static_cast<float>(std::clamp(v, 0.0, 1.0)); }
inline float EaseOutCubic(double t) {
  const float u = 1.0f - Clamp01(t);
  return 1.0f - u * u * u;
}
inline float EaseOutQuint(double t) {
  const float u = 1.0f - Clamp01(t);
  return 1.0f - u * u * u * u * u;
}
inline float EaseInQuad(double t) {
  const float u = Clamp01(t);
  return u * u;
}

// ---- timing (milliseconds) ----
inline constexpr double kGameExitMs = 150.0, kGameEnterMs = 210.0, kSlideMs = 160.0, kFadeMs = 140.0, kWipeMs = 200.0;
inline constexpr float kSlideDistance = 28.0f, kFadeRise = 10.0f;  // logical px (the 1280 x 720 design space)
inline constexpr float kWipeSlant = 64.0f;                         // the wipe edge's lean over the page's height
inline constexpr int kGameRowCount = 4;                            // rows beyond the last table entry lag like the last one
inline constexpr float kGameLag960[kGameRowCount] = {0.0f, 35.0f, 105.0f, 175.0f};  // lag in px at 960 px width, by row
inline constexpr double kGameMsPerLagPx = 0.4;                     // a lagging row starts this much later per px of lag (175 px: 70 ms)
inline constexpr float kRefWidth = 960.0f;

// The game style's lag of row `row` in logical px (`widthPx`: the logical width of the area the page lives in, so the lag follows the scale).
inline float GameLagPx(int row, float widthPx) {
  const int i = std::clamp(row, 0, kGameRowCount - 1);
  return kGameLag960[i] * (widthPx / kRefWidth);
}
// The time a row starts later than the top one (independent of the scale: the lag is in time, the px are its look at 960 px).
inline double GameDelayMs(int row) { return static_cast<double>(kGameLag960[std::clamp(row, 0, kGameRowCount - 1)]) * kGameMsPerLagPx; }

inline double TotalMs(Style s) {
  switch (s) {
    case Style::Game: return kGameExitMs + kGameEnterMs + kGameLag960[kGameRowCount - 1] * kGameMsPerLagPx;
    case Style::Slide: return kSlideMs;
    case Style::Fade: return kFadeMs;
    case Style::Wipe: return kWipeMs;
    case Style::Off: return 0.0;
  }
  return 0.0;
}

// How one page is drawn at a moment: shifted by (dx, dy) logical px, with `alpha` (0..1); not drawn at all when !draw.
struct Layer {
  float dx = 0, dy = 0, alpha = 1;
  bool draw = true;
};
struct Frame {
  Layer oldL, newL;
  float wipe = -1;  // Wipe only: how far the slanted edge got (0..1); < 0 for every other style
};

// The frame at `tMs` since the transition began. `forward`: the new page is later in the navigation order. `row`: the band of the page
// (Game: 0 is the top one). `widthPx`: the logical width of the clipped area (the Game page travels this far).
inline Frame Eval(Style s, bool forward, double tMs, int row = 0, float widthPx = 972.0f) {
  Frame f;
  const double t = std::max(0.0, tMs);
  switch (s) {
    case Style::Game: {
      const double delay = GameDelayMs(row);
      const double exitEnd = kGameExitMs + delay;
      f.newL.alpha = f.oldL.alpha = 1.0f;  // clipped at the edge, never faded
      if (t < exitEnd) {  // the old page leaves to the right (accelerating); the new one waits off the edge
        f.oldL.dx = widthPx * EaseInQuad((t - delay) / kGameExitMs);
        f.newL.draw = false;
      } else {  // the new page enters from the right: a fast start that settles
        f.oldL.draw = false;
        f.newL.dx = widthPx * (1.0f - EaseOutQuint((t - exitEnd) / kGameEnterMs));
        if (t >= exitEnd + kGameEnterMs) f.newL.dx = 0;
      }
      break;
    }
    case Style::Slide: {
      const float e = EaseOutCubic(t / kSlideMs), dir = forward ? 1.0f : -1.0f;
      f.oldL.dx = -dir * kSlideDistance * e;
      f.oldL.alpha = 1.0f - e;
      f.newL.dx = dir * kSlideDistance * (1.0f - e);
      f.newL.alpha = e;
      break;
    }
    case Style::Fade: {
      const float e = EaseOutCubic(t / kFadeMs);
      f.oldL.alpha = 1.0f - e;
      f.newL.dy = kFadeRise * (1.0f - e);
      f.newL.alpha = e;
      break;
    }
    case Style::Wipe: f.wipe = EaseOutCubic(t / kWipeMs); break;
    case Style::Off: f.oldL.draw = false; break;
  }
  return f;
}

// The wipe edge's x at height y (0 at the top, h at the bottom) for the progress `frac`: it starts hidden left of the page and ends
// right of it, leaning so the bottom lags the top by kWipeSlant.
inline float WipeEdgeX(float frac, float w, float h, float y) { return frac * (w + kWipeSlant) - kWipeSlant * (h > 0 ? y / h : 0.0f); }

// The running transition: when it began, with what style and direction. Starting again (a new navigation) replaces it at once.
class Engine {
 public:
  void Start(Style s, bool forward, double nowMs) {
    style_ = s;
    forward_ = forward;
    t0_ = nowMs;
    active_ = s != Style::Off;
  }
  void Cancel() { active_ = false; }
  bool Active(double nowMs) const { return active_ && nowMs - t0_ < TotalMs(style_); }
  double Elapsed(double nowMs) const { return nowMs - t0_; }
  Style style() const { return style_; }
  bool forward() const { return forward_; }

 private:
  Style style_ = Style::Off;
  bool forward_ = true;
  double t0_ = 0;
  bool active_ = false;
};

}  // namespace pagetrans
