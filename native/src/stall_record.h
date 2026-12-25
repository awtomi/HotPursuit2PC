// Stall record (development, report 53): which wait held each thread during a frame of more than 33 ms. The places that can wait
// carry a Scope; one that lasted kMinHoldCycles or more leaves an entry in its thread's ring, shorter ones leave nothing. The
// stutter recorder asks for the entries of a slow frame and writes one line per thread. On in the autopilot test build and with
// HP2_STALL_LOG=1 (=0: off); when off a Scope is one test of a constant. No Windows calls here (tests/test_stall_record.cpp).
#pragma once
#include <intrin.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

namespace stall {

enum class Thread { Game, Gs, Window, Count };
inline constexpr std::array<const char*, static_cast<std::size_t>(Thread::Count)> kThreadNames = {"game", "gs", "window"};

enum class Site {
  // the game's thread
  GameQueueFull, GameBytesFull, GamePresentQueued, GameFlushGs, GameIdleSleep, GameDisc, GameCard, GameLogFile, GameRecorderFile, GameIniFile,
  // the GS thread
  GsLock, GsBatch, GsMapVertices, GsMapConstants, GsPalette, GsTextureCreate, GsHdCreate, GsTargetCreate, GsColorMap, GsDepthMap, GsPresentCopy,
  GsVideoMemory, GsRowPool, GsNoWork,
  // (the GS thread's step mark only, no timed wait of their own)
  GsCommands, GsTimer, GsCopySample, GsLowRes, GsCopy, GsUnmap, GsState, GsDraw, GsPicture, GsReadDepth, GsReadColor, GsReadCopy,
  GsIdleTargets, GsAlphaRange,
  // the window thread
  WinFrameSlot, WinLock, WinDraw, WinPresent, WinMessages, WinIdle,
  Count
};
inline constexpr std::array<const char*, static_cast<std::size_t>(Site::Count)> kSiteNames = {
    "GS queue full", "GS bytes full", "refresh still queued at the GS", "FlushGs", "sleep to the next refresh", "disc read", "memory card",
    "log file", "recorder file", "ini file",
    "graphics lock", "batch", "Map vertices", "Map constants", "palette update", "texture create", "HD texture create", "target create",
    "colour read-back Map", "depth read-back Map", "picture copy", "video memory query", "row workers", "no work",
    "GS commands", "timer queries", "copy for sampling", "low-res pass", "copy into mapped memory", "Unmap", "state calls", "Draw",
    "picture work", "depth read-back", "colour read-back", "read-back copy out", "idle targets", "alpha range change",
    "frame slot", "graphics lock", "draw", "Present", "messages", "idle wait"};
constexpr const char* NameOf(Site s) { return s < Site::Count ? kSiteNames[static_cast<std::size_t>(s)] : "none"; }

// About 1 ms at 3 to 4 GHz: far below what matters in a frame of 33 ms, far above the ordinary cost of any of these places.
inline constexpr std::uint64_t kMinHoldCycles = 3'000'000;
inline constexpr double kSlowFrameMs = 33.0;

struct Hold {
  Site site = Site::Count;
  std::uint64_t from = 0, to = 0;  // time-stamp cycles
  bool open = false;               // it had not ended yet when the frame did
};

// The last holds of one thread. One writer (the thread), one reader (the recorder, on the game's thread).
class Ring {
 public:
  static constexpr std::uint64_t kSize = 64;
  void Push(const Hold& h) {
    const std::uint64_t n = head_.load(std::memory_order_relaxed);
    Slot& s = slots_[n % kSize];
    s.site.store(static_cast<int>(h.site), std::memory_order_relaxed);
    s.from.store(h.from, std::memory_order_relaxed);
    s.to.store(h.to, std::memory_order_relaxed);
    head_.store(n + 1, std::memory_order_release);
  }
  // The wait the thread is in now (the innermost one); Site::Count: none. `from` 0 marks a change under way for the reader.
  void Open(Site site, std::uint64_t from) {
    openFrom_.store(0, std::memory_order_release);
    openSite_.store(static_cast<int>(site), std::memory_order_release);
    openFrom_.store(from, std::memory_order_release);
  }
  Hold Opened() const {
    const std::uint64_t from = openFrom_.load(std::memory_order_acquire);
    const Site site = static_cast<Site>(openSite_.load(std::memory_order_acquire));
    if (!from || site >= Site::Count || openFrom_.load(std::memory_order_acquire) != from) return {};
    return {site, from, 0, true};
  }
  // Entries that overlap [from, to], cut to it, longest first. `lost`: older ones may have been overwritten.
  std::vector<Hold> Overlapping(std::uint64_t from, std::uint64_t to, bool* lost = nullptr) const {
    std::vector<Hold> out;
    const std::uint64_t head = head_.load(std::memory_order_acquire);
    // (the slot after the newest may be being written now: one less than the ring holds)
    const std::uint64_t first = head > kSize - 1 ? head - (kSize - 1) : 0;
    std::uint64_t oldest = ~0ull;
    for (std::uint64_t i = first; i < head; ++i) {
      const Slot& s = slots_[i % kSize];
      Hold h{static_cast<Site>(s.site.load(std::memory_order_relaxed)), s.from.load(std::memory_order_relaxed), s.to.load(std::memory_order_relaxed)};
      oldest = std::min(oldest, h.to);
      h.from = std::max(h.from, from);
      h.to = std::min(h.to, to);
      if (h.to > h.from && h.site < Site::Count) out.push_back(h);
    }
    if (Hold now = Opened(); now.site < Site::Count && to > now.from && to - now.from >= kMinHoldCycles) {
      now.from = std::max(now.from, from);
      now.to = to;
      out.push_back(now);
    }
    if (lost) *lost = first > 0 && oldest > from;
    std::stable_sort(out.begin(), out.end(), [](const Hold& a, const Hold& b) { return a.to - a.from > b.to - b.from; });
    return out;
  }

 private:
  struct Slot {
    std::atomic<int> site{0};
    std::atomic<std::uint64_t> from{0}, to{0};
  };
  Slot slots_[kSize];
  std::atomic<std::uint64_t> head_{0};
  std::atomic<int> openSite_{static_cast<int>(Site::Count)};
  std::atomic<std::uint64_t> openFrom_{0};
};

// Cycles of [from, to] that lie in at least one hold (a Map inside a batch counts once).
inline std::uint64_t Covered(std::vector<Hold> holds) {
  std::sort(holds.begin(), holds.end(), [](const Hold& a, const Hold& b) { return a.from < b.from; });
  std::uint64_t sum = 0, end = 0;
  for (const Hold& h : holds) {
    const std::uint64_t from = std::max(h.from, end);
    if (h.to > from) sum += h.to - from;
    end = std::max(end, h.to);
  }
  return sum;
}

// One thread's part of the record: "gs: on CPU 12.0 ms, named waits 480.2 ms: batch 480.2, Map vertices 480.1". A thread neither on
// the CPU nor in a named wait was stopped somewhere without a Scope, or was not given the CPU.
inline std::string Describe(Thread t, const std::vector<Hold>& holds, double msPerCycle, double cpuMs, bool lost, std::size_t most = 4) {
  char text[160];
  std::snprintf(text, sizeof text, "%s: on CPU %.1f ms, named waits %.1f ms", kThreadNames[static_cast<std::size_t>(t)], cpuMs,
                static_cast<double>(Covered(holds)) * msPerCycle);
  std::string out = text;
  for (std::size_t i = 0; i < holds.size() && i < most; ++i) {
    std::snprintf(text, sizeof text, "%s%s %.1f%s", i ? ", " : ": ", kSiteNames[static_cast<std::size_t>(holds[i].site)],
                  static_cast<double>(holds[i].to - holds[i].from) * msPerCycle, holds[i].open ? " (goes on)" : "");
    out += text;
  }
  if (holds.size() > most) out += ", ...";
  if (lost) out += " (older waits lost)";
  return out;
}

inline bool Wanted(const char* env, bool testBuild) { return env && *env ? env[0] != '0' : testBuild; }
#ifdef HP2_AUTOPILOT
inline const bool g_on = Wanted(std::getenv("HP2_STALL_LOG"), true);
#else
inline const bool g_on = Wanted(std::getenv("HP2_STALL_LOG"), false);
#endif

inline Ring g_rings[static_cast<std::size_t>(Thread::Count)];
inline Ring& RingOf(Thread t) { return g_rings[static_cast<std::size_t>(t)]; }

// The GS thread's step mark: what it is doing now, stored without a clock read. The count of moves above the site tells a thread
// that stands still from one that keeps coming back to the same step. One writer (the GS thread); the watcher (stall_watch.h)
// reads it. A Scope of a GS site marks its own step and puts the outer one back.
inline std::atomic<std::uint64_t> g_mark{static_cast<std::uint64_t>(Site::Count)};
constexpr Site MarkSite(std::uint64_t mark) { return static_cast<Site>(mark & 0xFF); }
constexpr std::uint64_t MarkMoves(std::uint64_t mark) { return mark >> 8; }
inline void SetStep(Site s) {
  const std::uint64_t moves = MarkMoves(g_mark.load(std::memory_order_relaxed)) + 1;
  g_mark.store(moves << 8 | static_cast<std::uint64_t>(s), std::memory_order_relaxed);
}
inline Site CurrentStep() { return MarkSite(g_mark.load(std::memory_order_relaxed)); }
inline void Step(Site s) {
  if (g_on) SetStep(s);
}
// A step for the length of a block; the outer mark comes back at its end.
class StepGuard {
 public:
  explicit StepGuard(Site s) : outer_(CurrentStep()) { Step(s); }
  ~StepGuard() { Step(outer_); }
  StepGuard(const StepGuard&) = delete;
  StepGuard& operator=(const StepGuard&) = delete;

 private:
  Site outer_;
};

// The thread that owns a site: scopes sit in code only that thread runs.
constexpr Thread ThreadOf(Site s) { return s < Site::GsLock ? Thread::Game : s < Site::WinFrameSlot ? Thread::Gs : Thread::Window; }

// A time-stamp value the caller has read already (a Scope then reads no clock of its own).
struct At {
  std::uint64_t tsc;
};

class Scope {
 public:
  // `mine`: false in code other threads run too, when this is not the thread the site belongs to.
  explicit Scope(Site site, bool mine = true) : site_(site), from_(g_on && mine ? __rdtsc() : 0) { Begin(); }
  Scope(Site site, At from) : site_(site), from_(g_on ? from.tsc : 0) { Begin(); }
  ~Scope() { Stop(); }
  void Stop() {
    if (from_) Stop(At{__rdtsc()});
  }
  void Stop(At at) {
    if (!from_) return;
    Ring& ring = RingOf(ThreadOf(site_));
    ring.Open(outer_.site, outer_.from);
    if (ThreadOf(site_) == Thread::Gs) SetStep(outerStep_);
    if (at.tsc - from_ >= kMinHoldCycles) ring.Push({site_, from_, at.tsc});
    from_ = 0;
  }
  Scope(const Scope&) = delete;
  Scope& operator=(const Scope&) = delete;

 private:
  void Begin() {
    if (!from_) return;
    outer_ = RingOf(ThreadOf(site_)).Opened();  // (scopes end in the reverse order of their start)
    RingOf(ThreadOf(site_)).Open(site_, from_);
    if (ThreadOf(site_) == Thread::Gs) {
      outerStep_ = CurrentStep();
      SetStep(site_);
    }
  }
  Site site_;
  std::uint64_t from_;
  Hold outer_;
  Site outerStep_ = Site::Count;
};

// Outside events a stall may belong to (report 53r: the audio output device and the displays). Noted by the audio and window
// threads only with the record on; the watcher lists those near a hold. Kinds and times only, never a device's name.
// (A default device change is found by a look every 2 s: its time is when it was noticed.)
enum class Event { None, AudioLost, AudioDefaultChanged, AudioOpenAgain, DisplayChange, DisplayHandled, DeviceChange, DeviceHandled, Count };
inline constexpr std::array<const char*, static_cast<std::size_t>(Event::Count)> kEventNames = {
    "none", "audio output lost", "audio default device change noticed", "audio output open again", "display change", "display change handled",
    "device change", "device change handled"};
inline constexpr std::int64_t kNearEventMs = 3000;
inline std::int64_t NowMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
class Events {
 public:
  void Note(Event e, std::int64_t ms) {  // (any thread: one store per event)
    const std::uint32_t n = next_.fetch_add(1, std::memory_order_relaxed);
    slots_[n % kSize].store(static_cast<std::uint64_t>(ms) << 4 | static_cast<std::uint64_t>(e), std::memory_order_relaxed);
  }
  // " | near: ..." for every event less than kNearEventMs before or after the hold [from, to], oldest first; empty: none. All are
  // listed: the cause (output lost, a change) is often followed by its own "open again" or "handled".
  std::string Near(std::int64_t from, std::int64_t to) const {
    struct Found {
      std::int64_t ms;
      Event event;
    };
    std::vector<Found> found;
    const std::uint32_t next = next_.load(std::memory_order_relaxed);
    for (std::uint32_t i = 0; i < kSize; ++i) {
      const std::uint64_t v = slots_[(next + i) % kSize].load(std::memory_order_relaxed);
      const Event e = static_cast<Event>(v & 15);
      const auto ms = static_cast<std::int64_t>(v >> 4);
      const std::int64_t gap = ms < from ? from - ms : ms > to ? ms - to : 0;
      if (e != Event::None && e < Event::Count && gap < kNearEventMs) found.push_back({ms, e});
    }
    std::stable_sort(found.begin(), found.end(), [](const Found& a, const Found& b) { return a.ms < b.ms; });
    std::string out;
    for (const Found& f : found) {
      char text[128];
      const char* name = kEventNames[static_cast<std::size_t>(f.event)];
      if (f.ms < from) std::snprintf(text, sizeof text, "%s %lld ms before it began", name, static_cast<long long>(from - f.ms));
      else if (f.ms > to) std::snprintf(text, sizeof text, "%s %lld ms after it ended", name, static_cast<long long>(f.ms - to));
      else std::snprintf(text, sizeof text, "%s during it", name);
      out += out.empty() ? " | near: " : "; ";
      out += text;
    }
    return out;
  }

 private:
  static constexpr std::uint32_t kSize = 64;
  std::atomic<std::uint64_t> slots_[kSize]{};
  std::atomic<std::uint32_t> next_{0};
};
inline Events g_events;
// Lets at most kMost through in a second and counts the rest: a burst of device messages must not fill the event slots and the
// log. One thread only.
class Burst {
 public:
  static constexpr int kMost = 4;
  static constexpr std::int64_t kSpanMs = 1000;
  bool Allow(std::int64_t ms) {
    if (!count_ || ms - from_ >= kSpanMs) {
      from_ = ms;
      count_ = 0;
    }
    if (count_ >= kMost) {
      ++skipped_;
      return false;
    }
    ++count_;
    return true;
  }
  unsigned TakeSkipped() {
    const unsigned n = skipped_;
    skipped_ = 0;
    return n;
  }

 private:
  std::int64_t from_ = 0;
  int count_ = 0;
  unsigned skipped_ = 0;
};
inline void NoteEvent(Event e) {
  if (g_on) g_events.Note(e, NowMs());
}
// " (at 12:33:22.123)": the clock the SLOWFRAME and GSHOLD lines use (local time).
inline std::string ClockText(unsigned hour, unsigned minute, unsigned second, unsigned ms) {
  char text[24];
  std::snprintf(text, sizeof text, " (at %02u:%02u:%02u.%03u)", hour, minute, second, ms);
  return text;
}

}  // namespace stall
