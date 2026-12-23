// What audio.cpp decides about its output device: when to try to open it again, when an open one counts as dead, what to mix
// while there is none, and the development switch that takes it away. Pure (the time is passed in), so tests need no device.
#pragma once
#include <cstdint>
#include <cstdlib>
#include <string>

namespace audiorec {

constexpr std::uint64_t kRetryMs = 2000;  // at least this long between two attempts to open an output
constexpr std::uint64_t kCheckMs = 2000;  // between two looks at which device is the default
constexpr std::uint64_t kStallMs = 1500;  // a full queue that does not move for this long belongs to a dead device
constexpr std::uint32_t kMostSilent = 188;  // buffers (about 1 s) mixed at once after the thread was held up; older ones are dropped

class Output {
 public:
  bool Open() const { return open_; }
  // An attempt to open was made at `nowMs`.
  void Attempted(bool ok, std::uint64_t nowMs) {
    open_ = ok;
    tried_ = true;
    last_ = nowMs;
  }
  void Closed() { open_ = false; }
  bool TryNow(std::uint64_t nowMs) const { return !open_ && (!tried_ || nowMs - last_ >= kRetryMs); }

 private:
  bool open_ = false, tried_ = false;
  std::uint64_t last_ = 0;
};

// Backstop for a device that stops without reporting it.
class Stall {
 public:
  void Reset(std::uint64_t nowMs) { since_ = nowMs; }
  // `full`: nothing more can be queued; `done`: buffers the device has finished so far.
  bool Dead(bool full, std::uint64_t done, std::uint64_t nowMs) {
    if (!full || done != done_) {
      done_ = done;
      since_ = nowMs;
      return false;
    }
    return nowMs - since_ >= kStallMs;
  }

 private:
  std::uint64_t done_ = 0, since_ = 0;
};

// Without an output the mixer still runs at the real rate and its result is dropped, so that voices and streams end when they
// would have and no old sound is waiting when a device is back.
class SilentClock {
 public:
  void Start(std::uint64_t nowUs) {
    base_ = nowUs;
    done_ = 0;
  }
  std::uint32_t Due(std::uint64_t nowUs, std::uint32_t rate, std::uint32_t frames) {
    const std::uint64_t all = (nowUs - base_) * rate / (1000000ull * frames);
    std::uint64_t due = all - done_;
    done_ = all;
    return static_cast<std::uint32_t>(due > kMostSilent ? kMostSilent : due);
  }

 private:
  std::uint64_t base_ = 0, done_ = 0;
};

// The player chose another default device than the one the output was opened on ("" = unknown, never a change).
inline bool DefaultMoved(const std::wstring& openedOn, const std::wstring& now) { return !openedOn.empty() && !now.empty() && openedOn != now; }

// Development: HP2_AUDIO_LOSE_AT=<s>[:<t>] takes the output away <s> seconds after the sound starts, and no output can be opened
// for the next <t> seconds. "0:<t>" starts without a device.
struct Simulated {
  double at = -1, seconds = 0;
  bool lost = false;
  static Simulated Parse(const char* text) {
    Simulated s;
    if (!text || !*text) return s;
    char* end = nullptr;
    const double at = std::strtod(text, &end);
    if (end == text || at < 0) return s;
    s.at = at;
    if (*end == ':') s.seconds = std::strtod(end + 1, nullptr);
    return s;
  }
  bool Refuses(double t) const { return at >= 0 && t >= at && t < at + seconds; }  // an attempt to open at `t` fails
  bool LosesNow(double t) {  // true once, when the time has come
    if (lost || at < 0 || t < at) return false;
    lost = true;
    return true;
  }
};

}  // namespace audiorec
