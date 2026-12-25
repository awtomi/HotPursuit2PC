// Time of each phase of a save (development, report 53): the card server adds what each step took, the runtime writes one line once
// the game has left the card alone for a while. Pure (tests/test_stall_record.cpp).
#pragma once
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>

namespace savephase {

enum class Phase { Backup, Open, Write, DiskCommit, Previous, Replace, Remove, Count };
inline constexpr std::array<const char*, static_cast<std::size_t>(Phase::Count)> kNames = {
    "backup of the card", "open", "write", "flush to disk", "previous copy", "put in place", "delete"};

class Save {
 public:
  void Add(Phase p, double ms) {
    Part& x = parts_[static_cast<std::size_t>(p)];
    x.ms += ms;
    x.longest = std::max(x.longest, ms);
    ++x.n;
    any_ = true;
  }
  // One whole call of the card server, which the game's thread waits for.
  void Call(double ms, std::uint64_t refresh) {
    if (!any_) return;  // (only reads so far: not a save)
    if (!calls_) first_ = refresh;
    ++calls_;
    total_ += ms;
    longest_ = std::max(longest_, ms);
    last_ = refresh;
  }
  bool Done(std::uint64_t refresh, std::uint64_t quiet = 60) const { return calls_ && refresh >= last_ + quiet; }
  std::string Take() {
    char text[160];
    std::snprintf(text, sizeof text, "save times: %d calls in refreshes %llu to %llu, %.1f ms in all, longest call %.1f ms", calls_,
                  static_cast<unsigned long long>(first_), static_cast<unsigned long long>(last_), total_, longest_);
    std::string out = text;
    for (std::size_t i = 0; i < parts_.size(); ++i) {
      if (!parts_[i].n) continue;
      std::snprintf(text, sizeof text, "; %s %.1f (%d, longest %.1f)", kNames[i], parts_[i].ms, parts_[i].n, parts_[i].longest);
      out += text;
    }
    *this = Save();
    return out;
  }

 private:
  struct Part {
    double ms = 0, longest = 0;
    int n = 0;
  };
  std::array<Part, static_cast<std::size_t>(Phase::Count)> parts_{};
  bool any_ = false;
  int calls_ = 0;
  double total_ = 0, longest_ = 0;
  std::uint64_t first_ = 0, last_ = 0;
};

}  // namespace savephase
