// The launcher's animation timing (no drawing, no Windows): exponential smoothing that does not depend on the frame rate, the
// "is it still moving" test, the hover gate that decides when a mouse move needs a new frame, and the interval of the UI timer
// (fast only while something moves; slow, or very slow when the window is hidden, when it has settled). Unit-tested in
// launcher/tests/test_anim.cpp.
#pragma once
#include <algorithm>
#include <cmath>

namespace anim {

// One step of exponential smoothing: cur moves towards target by 1 - exp(-speed * dt) of the distance (speed in 1/s, dt in s).
// The same speed gives the same motion at 60 or at 15 frames per second.
inline float Smooth(float cur, float target, float speed, float dt) {
  const float k = 1.0f - std::exp(-std::max(0.0f, speed) * std::max(0.0f, dt));
  return cur + (target - cur) * k;
}
// Smoothing that lands exactly on the target once it is within `eps` (so the timer can stop).
inline float SmoothSnap(float cur, float target, float speed, float dt, float eps = 0.5f) {
  const float next = Smooth(cur, target, speed, dt);
  return std::fabs(target - next) <= eps ? target : next;
}
inline bool Settled(float cur, float target, float eps = 0.01f) { return std::fabs(target - cur) <= eps; }
// The time step to use for a frame: clamped, so a stall (a drag of the window, a breakpoint) does not jump the motion.
inline float Dt(double now, double last) { return static_cast<float>(std::clamp(now - last, 0.001, 0.1)); }

// A mouse move needs a new frame only when what it points at changed (a widget, a list item, a scroll drag position).
struct HoverGate {
  int widget = -2, item = -2;
  bool Changed(int w, int i = -1) {
    const bool c = w != widget || i != item;
    widget = w;
    item = i;
    return c;
  }
  void Reset() { widget = item = -2; }
};

// The interval of the UI timer in milliseconds.
//   hidden / minimised: 250 (nothing to draw; keeps the job and update checks alive)
//   something moves (a hover effect, scrolling, an open list, a job, a toast): 8 (the system rounds to its tick)
//   the slideshow's slow drift: 33
//   settled, a controller connected and the window focused: 16 (button presses answer at once; nothing is drawn)
//   settled otherwise: 100
inline unsigned TimerMs(bool visible, bool focused, bool motion, bool slideshow, bool padConnected) {
  if (!visible) return 250;
  if (motion) return 8;
  if (slideshow) return 33;
  return focused && padConnected ? 16u : 100u;
}

}  // namespace anim
