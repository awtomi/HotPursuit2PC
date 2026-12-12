// The startup controls card (ADR 0037 C): pure timing / animation state, no drawing and no Windows headers (unit-tested).
// The card eases in over 280 ms (opacity 0 -> 1, sliding 24 design px up), stays 7 s, eases out over 220 ms. Reduce motion (the launcher's
// Performance Mode, [overlay] reduce_motion) makes both transitions instant. `Trigger` decides when the game shows it on its own.
#pragma once
#include <algorithm>

namespace startupcard {

inline constexpr double kInMs = 280.0, kShownMs = 7000.0, kOutMs = 220.0;
inline constexpr float kSlide = 24.0f;  // design px (1280x720 space) the card travels

inline float Clamp01(double v) { return static_cast<float>(std::clamp(v, 0.0, 1.0)); }
inline float EaseOutCubic(double t) {
  const float u = 1.0f - Clamp01(t);
  return 1.0f - u * u * u;
}
inline float EaseInCubic(double t) {
  const float u = Clamp01(t);
  return u * u * u;
}

enum class Phase { Hidden, In, Shown, Out };

class Card {
 public:
  Phase phase() const { return phase_; }
  bool Visible() const { return phase_ != Phase::Hidden; }

  // (Re)starts the card at `nowMs`; showing it again while it is up restarts the animation from the start.
  void Show(double nowMs, bool reduceMotion) {
    instant_ = reduceMotion;
    t0_ = nowMs;
    fromOpacity_ = 0;
    fromOffset_ = kSlide;
    if (instant_) {
      phase_ = Phase::Shown;
      shownAt_ = nowMs;
    } else {
      phase_ = Phase::In;
    }
  }
  // Starts the exit from where the card is now (instant with reduce motion). No effect when hidden or already leaving.
  void Dismiss(double nowMs) {
    if (phase_ == Phase::Hidden || phase_ == Phase::Out) return;
    if (instant_) {
      phase_ = Phase::Hidden;
      return;
    }
    fromOpacity_ = Opacity(nowMs);
    fromOffset_ = OffsetY(nowMs);
    t0_ = nowMs;
    phase_ = Phase::Out;
  }
  // The card disappears at once (a movie starts): no animation.
  void Cancel() { phase_ = Phase::Hidden; }
  // Advances the phases; true while the card must be drawn (animating or shown).
  bool Tick(double nowMs) {
    if (phase_ == Phase::In && nowMs - t0_ >= kInMs) {
      phase_ = Phase::Shown;
      shownAt_ = t0_ + kInMs;
    }
    if (phase_ == Phase::Shown && nowMs - shownAt_ >= kShownMs) Dismiss(shownAt_ + kShownMs);  // (the exit starts when the time ran out)
    if (phase_ == Phase::Out && nowMs - t0_ >= kOutMs) phase_ = Phase::Hidden;
    return phase_ != Phase::Hidden;
  }
  float Opacity(double nowMs) const {
    switch (phase_) {
      case Phase::Hidden: return 0.0f;
      case Phase::In: return EaseOutCubic((nowMs - t0_) / kInMs);
      case Phase::Shown: return 1.0f;
      case Phase::Out: return fromOpacity_ * (1.0f - EaseInCubic((nowMs - t0_) / kOutMs));
    }
    return 0.0f;
  }
  // Design px below the resting place (24 at the start of the entrance, 0 resting).
  float OffsetY(double nowMs) const {
    switch (phase_) {
      case Phase::Hidden: return kSlide;
      case Phase::In: return kSlide * (1.0f - EaseOutCubic((nowMs - t0_) / kInMs));
      case Phase::Shown: return 0.0f;
      case Phase::Out: return fromOffset_ + (kSlide - fromOffset_) * EaseInCubic((nowMs - t0_) / kOutMs);
    }
    return kSlide;
  }

 private:
  Phase phase_ = Phase::Hidden;
  bool instant_ = false;
  double t0_ = 0, shownAt_ = 0;
  float fromOpacity_ = 0, fromOffset_ = kSlide;
};

// When the game shows the card by itself: once per start, on the first presented non-movie frames after the boot movies (>= 30 frames, and
// a movie has come and gone; a start without any movie waits kNoMovieFrames), never with F1 open, only when the setting is on.
class Trigger {
 public:
  static constexpr int kFrames = 30, kNoMovieFrames = 600;
  // Once per presented game frame (gameFrame = the picture changed). Returns true exactly once: start the card now.
  bool Update(bool enabled, bool movie, bool menuOpen, bool gameFrame) {
    if (movie) {
      movieSeen_ = true;
      frames_ = 0;
      return false;
    }
    if (done_ || !enabled || menuOpen) return false;
    if (gameFrame) ++frames_;
    if (frames_ >= kFrames && (movieSeen_ || frames_ >= kNoMovieFrames)) {
      done_ = true;
      return true;
    }
    return false;
  }
  // The card was shown by hand ("Show controls card"): the automatic one is no longer due.
  void MarkDone() { done_ = true; }
  // A movie started while the card was up: it is due again after the movie.
  void Reopen() { done_ = false; frames_ = 0; }
  bool done() const { return done_; }

 private:
  bool done_ = false, movieSeen_ = false;
  int frames_ = 0;
};

// The card's rectangle in client pixels from the safe area (x, y, w, h: the 4:3 picture's rectangle or the whole client) and the design
// scale (1280x720 space; the card is 420 design px wide, 24 px margins, bottom-right). Pure so every resolution / aspect is tested.
struct Placement {
  float scale = 1;
  int x = 0, y = 0, w = 0, h = 0;
};
inline constexpr float kCardW = 420.0f, kMargin = 24.0f;
inline Placement Place(float safeX, float safeY, float safeW, float safeH, float cardHDesign) {
  Placement p;
  p.scale = std::min(safeH / 720.0f, safeW * 0.5f / kCardW);
  if (p.scale < 0.25f) p.scale = 0.25f;
  p.w = static_cast<int>(kCardW * p.scale + 0.5f);
  p.h = static_cast<int>(cardHDesign * p.scale + 0.5f);
  p.x = static_cast<int>(safeX + safeW - kMargin * p.scale + 0.5f) - p.w;
  p.y = static_cast<int>(safeY + safeH - kMargin * p.scale + 0.5f) - p.h;
  return p;
}

}  // namespace startupcard
