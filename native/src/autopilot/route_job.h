// TEST-ONLY autopilot (ADR 0049): the road line built off the game's thread. Building it takes about 55 ms (road.h: every word of
// guest RAM is looked at), which was one long refresh in a timed step (report 103). Here the RAM is copied at the race's first
// refresh and a worker builds the line from the copy; it is handed over a fixed number of refreshes later, whatever the worker's
// speed, so that a run does the same on every PC. Tested by tests/test_autopilot.cpp.
#pragma once

#include <chrono>
#include <cstdint>
#include <cstring>
#include <future>
#include <string>
#include <vector>

#include <xmmintrin.h>

#include "road.h"

namespace autopilot {

struct BuiltLine {
  Line line;
  std::string report;
  bool ok = false;
  double ms = 0;  // the build's own time
  unsigned csr = 0;  // the float mode it was built in (MXCSR control bits)
};
inline BuiltLine BuildTimed(const Ram& ram) {
  BuiltLine b;
  const auto from = std::chrono::steady_clock::now();
  b.csr = _mm_getcsr() & ~0x3Fu;  // (without the sticky exception flags)
  b.ok = BuildLine(ram, b.line, b.report);
  b.ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - from).count();
  return b;
}
inline bool SameLine(const Line& a, const Line& b) {
  return a.closed == b.closed && a.p.size() == b.p.size() && (a.p.empty() || std::memcmp(a.p.data(), b.p.data(), a.p.size() * sizeof(Vec)) == 0);
}

// One build for one run: Start, then Take from the refresh Due says.
class LineJob {
 public:
  static constexpr std::uint64_t kReadyAfter = 30;  // refreshes (0.5 s; the build takes a few)
  // Makes the copy's memory ready beforehand, so that Start only copies.
  void Reserve(std::size_t bytes) { copy_.resize(bytes); }
  void Start(const Ram& ram, std::uint64_t vblank) {
    const auto from = std::chrono::steady_clock::now();
    copy_.assign(ram.data, ram.data + ram.size);
    copyMs_ = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - from).count();
    from_ = vblank;
    // The worker builds in the caller's float mode: the game's thread rounds toward zero with FTZ / DAZ (SetGuestFpMode), a new
    // thread does not, and the line differed in its last bits (report 103, check 3). Put back after: the thread may be a pool's.
    result_ = std::async(std::launch::async, [this, csr = _mm_getcsr()] {
      const unsigned own = _mm_getcsr();
      _mm_setcsr(csr);
      BuiltLine b = BuildTimed(Ram{copy_.data(), copy_.size()});
      _mm_setcsr(own);
      return b;
    });
    started_ = true;
  }
  bool Started() const { return started_; }
  bool Waiting() const { return result_.valid(); }  // started and not yet taken
  bool Due(std::uint64_t vblank) const { return Waiting() && vblank >= from_ + kReadyAfter; }
  BuiltLine Take() { return result_.get(); }  // (waits for the worker if it is not done)
  std::uint64_t From() const { return from_; }
  double CopyMs() const { return copyMs_; }

 private:
  std::vector<std::uint8_t> copy_;  // (declared before result_: the worker reads it until result_ is gone)
  std::future<BuiltLine> result_;
  std::uint64_t from_ = 0;
  double copyMs_ = 0;
  bool started_ = false;
};

}  // namespace autopilot
