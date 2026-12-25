// Stall record (development, report 53): which wait held each thread during a frame of more than 33 ms. The places that can wait
// carry a Scope; one that lasted kMinHoldCycles or more leaves an entry in its thread's ring, shorter ones leave nothing. The
// stutter recorder asks for the entries of a slow frame and writes one line per thread. On in the autopilot test build and with
// HP2_STALL_LOG=1 (=0: off); when off a Scope is one test of a constant. No Windows calls here (tests/test_stall_record.cpp).
#pragma once
#include <intrin.h>

#include <algorithm>
#include <array>
#include <atomic>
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
  GsVideoMemory, GsRowPool,
  // the window thread
  WinFrameSlot, WinLock, WinDraw, WinPresent, WinMessages,
  Count
};
inline constexpr std::array<const char*, static_cast<std::size_t>(Site::Count)> kSiteNames = {
    "GS queue full", "GS bytes full", "refresh still queued at the GS", "FlushGs", "sleep to the next refresh", "disc read", "memory card",
    "log file", "recorder file", "ini file",
    "graphics lock", "batch", "Map vertices", "Map constants", "palette update", "texture create", "HD texture create", "target create",
    "colour read-back Map", "depth read-back Map", "picture copy", "video memory query", "row workers",
    "frame slot", "graphics lock", "draw", "Present", "messages"};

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

// The thread that owns a site: scopes sit in code only that thread runs.
constexpr Thread ThreadOf(Site s) { return s < Site::GsLock ? Thread::Game : s < Site::WinFrameSlot ? Thread::Gs : Thread::Window; }

class Scope {
 public:
  // `mine`: false in code other threads run too, when this is not the thread the site belongs to.
  explicit Scope(Site site, bool mine = true) : site_(site), from_(g_on && mine ? __rdtsc() : 0) {
    if (!from_) return;
    outer_ = RingOf(ThreadOf(site_)).Opened();  // (scopes end in the reverse order of their start)
    RingOf(ThreadOf(site_)).Open(site_, from_);
  }
  ~Scope() { Stop(); }
  void Stop() {
    if (!from_) return;
    const std::uint64_t to = __rdtsc();
    Ring& ring = RingOf(ThreadOf(site_));
    ring.Open(outer_.site, outer_.from);
    if (to - from_ >= kMinHoldCycles) ring.Push({site_, from_, to});
    from_ = 0;
  }
  Scope(const Scope&) = delete;
  Scope& operator=(const Scope&) = delete;

 private:
  Site site_;
  std::uint64_t from_;
  Hold outer_;
};

}  // namespace stall
