// TEST-ONLY recording and replay (ADR 0050). Compiled only with HP2_AUTOPILOT, never into a release. The pure part is here
// (the file format, its checksum, the state values and their comparison, the virtual clock); replay.cpp joins it to the runtime.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <string_view>
#include <vector>

#include "road.h"  // Ram (a const view), the player's addresses

namespace replay {

// ---- the virtual clock -------------------------------------------------------------------------------------------------
// While a run is recorded or replayed, the game's time is made from the guest's own progress, never from the PC: it grows
// with the translated code's loop cycles (and a little with every timer read) and jumps to the next refresh when the guest
// has nothing to do. A refresh is due when the time reaches its boundary. The runtime still waits for the real time of each
// refresh, so the game runs at its normal speed; only what the guest can see is free of the PC's speed.
inline constexpr std::uint64_t kRefreshCycles = 4920115;  // EE cycles (294.912 MHz) per 1001/60000 s
inline constexpr std::uint32_t kReadCycles = 64;          // added by each timer or Count read: a loop that waits on one moves on

struct Clock {
  std::uint64_t time = 0;
  void Consume(std::uint32_t cycles) { time += cycles; }
  static std::uint64_t Boundary(std::uint64_t refreshes) { return (refreshes + 1) * kRefreshCycles; }  // when refresh n+1 is due
  bool Due(std::uint64_t refreshes) const { return time >= Boundary(refreshes); }
  void Idle(std::uint64_t refreshes) { time = std::max(time, Boundary(refreshes)); }
  std::uint32_t Count() const { return static_cast<std::uint32_t>(time); }
  std::uint32_t Timer() const { return static_cast<std::uint32_t>(time * 9765 / 294912000 * 16) & 0xFFFF; }  // as the host-time one
};

// ---- the recording -------------------------------------------------------------------------------------------------------
struct Pad {
  std::uint16_t buttons = 0;  // 1 = pressed, PS2 bit order
  std::uint8_t axes[4] = {0x7F, 0x7F, 0x7F, 0x7F};
  std::uint8_t pressure[16] = {};
  bool operator==(const Pad& o) const {
    return buttons == o.buttons && std::memcmp(axes, o.axes, sizeof axes) == 0 && std::memcmp(pressure, o.pressure, sizeof pressure) == 0;
  }
};

using Values = std::vector<std::pair<std::string, std::uint64_t>>;

struct Recording {
  std::map<std::string, std::string> set;  // build, fps, lockstep, check, and what else is worth knowing
  std::map<std::uint64_t, Pad> pads;       // refresh -> the pad from this refresh on (only changes)
  std::map<std::uint64_t, Values> checks;  // refresh -> state values
  std::multimap<std::uint64_t, std::string> marks;  // refresh -> autopilot event ("L text", "S shot", "D addr bytes file")
  std::uint64_t end = 0;                   // the last refresh recorded
  int format = 2;                          // as read: 1 = the old format, whose checksum does not cover the end number
};

inline constexpr const char* kMagic = "HP2REC 2";
// Still read: the only format older builds write, and old-against-new comparisons record with the old build. A changed end
// number cannot make such a replay pass: below the last check the file is refused, above the last refresh the run ends early.
inline constexpr const char* kOldMagic = "HP2REC 1";

inline std::uint64_t Fnv(const void* data, std::size_t size, std::uint64_t h = 0xCBF29CE484222325ull) {
  const auto* p = static_cast<const std::uint8_t*>(data);
  for (std::size_t i = 0; i < size; ++i) h = (h ^ p[i]) * 0x100000001B3ull;
  return h;
}

inline std::string Hex(std::uint64_t v) {
  char t[20];
  std::snprintf(t, sizeof t, "%llX", static_cast<unsigned long long>(v));
  return t;
}

// The file: the magic, "set" lines, then "p" (pad), "c" (check) and "m" (mark) lines, then "end <refresh> <checksum>", the
// checksum (FNV-1a 64) being of every byte before the space that precedes it, the end number included (format 1: only of the
// bytes before the "end" line). Serialize always writes format 2.
inline std::string Serialize(const Recording& r) {
  std::string out = std::string(kMagic) + "\n";
  for (const auto& [k, v] : r.set) out += "set " + k + " " + v + "\n";
  const auto hex2 = [&](unsigned v) {
    static const char* d = "0123456789ABCDEF";
    out += d[(v >> 4) & 15];
    out += d[v & 15];
  };
  for (const auto& [at, p] : r.pads) {
    out += "p " + std::to_string(at) + " " + Hex(p.buttons) + " ";
    for (const std::uint8_t a : p.axes) hex2(a);
    out += " ";
    for (const std::uint8_t a : p.pressure) hex2(a);
    out += "\n";
  }
  for (const auto& [at, values] : r.checks) {
    out += "c " + std::to_string(at);
    for (const auto& [name, v] : values) out += " " + name + "=" + Hex(v);
    out += "\n";
  }
  for (const auto& [at, text] : r.marks) out += "m " + std::to_string(at) + " " + text + "\n";
  out += "end " + std::to_string(r.end);
  const std::uint64_t sum = Fnv(out.data(), out.size());
  out += " " + Hex(sum) + "\n";
  return out;
}

namespace detail {
inline std::string_view Word(std::string_view& line) {
  const std::size_t space = line.find(' ');
  const std::string_view word = line.substr(0, space);
  line.remove_prefix(space == std::string_view::npos ? line.size() : space + 1);
  return word;
}
inline bool Number(std::string_view text, int base, std::uint64_t& out) {
  if (text.empty() || text.size() > 20) return false;
  const std::string s(text);
  char* end = nullptr;
  out = std::strtoull(s.c_str(), &end, base);
  return end == s.c_str() + s.size();
}
inline bool Bytes(std::string_view text, std::uint8_t* out, std::size_t n) {
  if (text.size() != n * 2) return false;
  for (std::size_t i = 0; i < n; ++i) {
    std::uint64_t v = 0;
    if (!Number(text.substr(i * 2, 2), 16, v)) return false;
    out[i] = static_cast<std::uint8_t>(v);
  }
  return true;
}
}  // namespace detail

// false with `error` set: not a recording, cut off, changed since it was written, or a line that cannot be read.
inline bool Parse(std::string_view text, Recording& r, std::string& error) {
  r = Recording{};
  const std::size_t endAt = text.rfind("\nend ");
  if (text.empty()) return error = "the recording is empty", false;
  if (text.starts_with(std::string(kOldMagic) + "\n")) r.format = 1;
  else if (!text.starts_with(std::string(kMagic) + "\n")) return error = "not a recording of this version", false;
  if (endAt == std::string_view::npos || !text.ends_with("\n")) return error = "the recording is cut off (no end line)", false;
  {
    std::string_view last = text.substr(endAt + 1);
    last.remove_suffix(1);
    detail::Word(last);
    std::uint64_t at = 0, sum = 0;
    if (!detail::Number(detail::Word(last), 10, at) || !detail::Number(last, 16, sum)) return error = "bad end line", false;
    const std::size_t covered = r.format == 1 ? endAt + 1 : text.rfind(' ');
    if (sum != Fnv(text.data(), covered)) return error = "the checksum does not match: the recording was changed or damaged", false;
    r.end = at;
  }
  std::string_view body = text.substr(0, endAt + 1);
  body.remove_prefix(body.find('\n') + 1);
  for (int number = 2; !body.empty(); ++number) {
    const std::size_t nl = body.find('\n');
    std::string_view line = body.substr(0, nl);
    body.remove_prefix(nl + 1);
    const std::string_view kind = detail::Word(line);
    bool ok = true;
    std::uint64_t at = 0;
    if (kind == "set") {
      const std::string key(detail::Word(line));
      r.set[key] = std::string(line);
    } else if (kind == "p") {
      Pad p;
      std::uint64_t buttons = 0;
      ok = detail::Number(detail::Word(line), 10, at) && detail::Number(detail::Word(line), 16, buttons) && buttons <= 0xFFFF &&
           detail::Bytes(detail::Word(line), p.axes, 4) && detail::Bytes(line, p.pressure, 16);
      p.buttons = static_cast<std::uint16_t>(buttons);
      if (ok) r.pads[at] = p;
    } else if (kind == "c") {
      ok = detail::Number(detail::Word(line), 10, at);
      Values values;
      while (ok && !line.empty()) {
        const std::string_view word = detail::Word(line);
        const std::size_t eq = word.find('=');
        std::uint64_t v = 0;
        ok = eq != std::string_view::npos && detail::Number(word.substr(eq + 1), 16, v);
        if (ok) values.emplace_back(std::string(word.substr(0, eq)), v);
      }
      // a check that holds no state would count as compared without comparing the game
      if (ok && std::none_of(values.begin(), values.end(), [](const auto& v) { return v.first != "ram"; }))
        return error = "line " + std::to_string(number) + " is a check without state values", false;
      if (ok) r.checks[at] = std::move(values);
    } else if (kind == "m") {
      ok = detail::Number(detail::Word(line), 10, at);
      if (ok) r.marks.emplace(at, std::string(line));
    } else {
      ok = false;
    }
    if (!ok) return error = "line " + std::to_string(number) + " cannot be read", false;
  }
  if (!r.checks.empty() && r.checks.rbegin()->first > r.end)
    return error = "the end (" + std::to_string(r.end) + ") is before the last check (" + std::to_string(r.checks.rbegin()->first) + ")", false;
  return true;
}

// ---- the state that is compared ----------------------------------------------------------------------------------------
// Addresses of the NTSC-U executable (SLUS-20362); gp = 0x003358F0.
inline constexpr std::uint32_t kLoopCounter = 0x00330C90;  // main-loop passes of the race simulation
inline constexpr std::uint32_t kSimTicks = 0x00330C78;     // simulated time, 1/4000 s
inline constexpr std::uint32_t kRaceTime = 0x00330C7C;     // the same as a float, seconds
inline constexpr std::uint32_t kRealTicks = 0x00330C58;    // loop time, 1/4000 s
inline constexpr std::uint32_t kRngMain = 0x00332068;      // seed of the game's main random generator (0x0025A3D0)
inline constexpr std::uint32_t kRng2 = 0x0032FC04, kRng3 = 0x00330E74;  // two further seeds it is called with
inline constexpr std::uint32_t kWorld = 0x00330288;        // the world; its car pointers at +44 (12)

inline Values State(const autopilot::Ram& ram, std::string_view screen) {
  Values v;
  const auto word = [&](const char* name, std::uint32_t a) { v.emplace_back(name, ram.Read<std::uint32_t>(a)); };
  word("loop", kLoopCounter);
  word("simTicks", kSimTicks);
  word("raceTime", kRaceTime);
  word("realTicks", kRealTicks);
  word("rng", kRngMain);
  word("rng2", kRng2);
  word("rng3", kRng3);
  std::uint64_t player = Fnv(nullptr, 0);
  for (const std::uint32_t a : {autopilot::kPosition, autopilot::kVelocity, autopilot::kSide})
    for (std::uint32_t i = 0; i < 12; i += 4) {
      const auto x = ram.Read<std::uint32_t>(a + i);
      player = Fnv(&x, sizeof x, player);
    }
  v.emplace_back("player", player);
  const std::uint32_t world = ram.Read<std::uint32_t>(kWorld);
  for (std::uint32_t i = 0; i < 12; ++i) {  // every car of the world: position
    const std::uint32_t car = world ? ram.Read<std::uint32_t>(world + 44 + 4 * i) : 0;
    std::uint64_t h = 0;
    if (car >= 0x100000 && (car & 0x1FFFFFFFu) + 112 <= ram.size) {
      h = Fnv(nullptr, 0);
      for (std::uint32_t o = 96; o < 108; o += 4) {
        const auto x = ram.Read<std::uint32_t>(car + o);
        h = Fnv(&x, sizeof x, h);
      }
    }
    v.emplace_back("car" + std::to_string(i), h);
  }
  v.emplace_back("screen", Fnv(screen.data(), screen.size()));
  return v;
}

// All of the RAM, 8 bytes at a time (a diagnostic, HP2_RAMHASH=1).
inline std::uint64_t HashRam(const std::uint8_t* ram, std::size_t size) {
  std::uint64_t h = 0xCBF29CE484222325ull;
  for (std::size_t i = 0; i + 8 <= size; i += 8) {
    std::uint64_t x;
    std::memcpy(&x, ram + i, 8);
    h = (h ^ x) * 0x100000001B3ull;
    h ^= h >> 29;
  }
  return h;
}

// "" when equal; else every value that differs, by name.
inline std::string Difference(const Values& recorded, const Values& now) {
  std::string out;
  const auto add = [&](const std::string& s) { out += (out.empty() ? "" : "; ") + s; };
  std::map<std::string, std::uint64_t> have(now.begin(), now.end());
  for (const auto& [name, v] : recorded) {
    const auto it = have.find(name);
    if (it == have.end()) add(name + " recorded " + Hex(v) + ", now missing");
    else if (it->second != v) add(name + " recorded " + Hex(v) + ", now " + Hex(it->second));
  }
  return out;
}

// ---- the verdict ---------------------------------------------------------------------------------------------------------
// The game's exit code for a replay. 0 only for a replay that passed; none of the others is used by the game elsewhere.
inline constexpr int kExitOk = 0;
inline constexpr int kExitMismatch = 20;         // the state (or, when required, the RAM) differs from the recorded one
inline constexpr int kExitRefused = 21;          // the file or the run's settings were not accepted
inline constexpr int kExitEndedEarly = 22;       // the run stopped before all checks ran
inline constexpr int kExitNothingCompared = 23;  // no check was compared
inline constexpr int kExitRecordFailed = 24;     // a recording was asked for and was not written whole

// What must be equal (HP2_REPLAY_REQUIRE): everything the recording holds (default), or the game state alone ("state": a
// difference of the RAM hash is reported but passes). False: an unknown word.
enum class Require { All, State };
inline bool ParseRequire(std::string_view text, Require& out) {
  if (text.empty() || text == "all") return out = Require::All, true;
  if (text == "state") return out = Require::State, true;
  return false;
}

// Why the requirement cannot be met by what was recorded, "" when it can. "All" without a RAM hash in every check would
// compare the state alone, which misses real differences: never a pass.
inline constexpr const char* kNoRam = "the recording has no RAM hash (record with HP2_RAMHASH=1, or require the state alone)";
inline std::string RamRefusal(const Recording& r, Require require) {
  if (require == Require::State) return "";
  for (const auto& [at, values] : r.checks)
    if (std::none_of(values.begin(), values.end(), [](const auto& v) { return v.first == "ram"; })) return kNoRam;
  return "";
}

struct Tally {
  std::uint64_t total = 0, end = 0;                      // of the recording: its checks, its last refresh
  std::uint64_t compared = 0, last = 0;                  // of this run: checks compared, the refresh reached
  std::uint64_t stateDiffs = 0, firstState = 0;          // checks whose state differed, and the first one's refresh
  std::uint64_t ramDiffs = 0, firstRam = 0, ramChecks = 0;  // the same for the RAM hash; checks that held one
};

struct Differences {
  std::string state, ram;  // "" when equal
};

// One check at refresh `at`: what differs, the game state and the RAM hash apart.
inline Differences Compare(Tally& t, std::uint64_t at, const Values& recorded, const Values& now) {
  Values state, ram;
  for (const auto& v : recorded) (v.first == "ram" ? ram : state).push_back(v);
  const Differences d{Difference(state, now), Difference(ram, now)};
  ++t.compared;
  if (!ram.empty()) ++t.ramChecks;
  if (!d.state.empty() && !t.stateDiffs++) t.firstState = at;
  if (!d.ram.empty() && !t.ramDiffs++) t.firstRam = at;
  return d;
}

struct Verdict {
  int exit = kExitOk;
  std::string line;  // begins "OK: " exactly when exit is 0
};

// `refused`: why the recording or the run was not accepted, "" when it was.
inline Verdict Decide(const Tally& t, Require require, std::string_view refused) {
  const auto n = [](std::uint64_t v) { return std::to_string(v); };
  if (!refused.empty()) return {kExitRefused, "FAILED (refused): " + std::string(refused)};
  const std::string ram = t.ramDiffs ? "RAM differs from refresh " + n(t.firstRam) + " (" + n(t.ramDiffs) + " checks)"
                          : t.ramChecks ? "RAM equal"
                                        : "RAM not compared";
  const std::string checks = n(t.compared) + " of " + n(t.total) + " checks";
  if (t.stateDiffs)
    return {kExitMismatch, "FAILED (mismatch): game state differs from refresh " + n(t.firstState) + " (" + n(t.stateDiffs) +
                               " checks; " + checks + " run); " + ram};
  if (t.ramDiffs && require == Require::All)
    return {kExitMismatch, "FAILED (mismatch): game state equal, " + ram + "; " + checks + " run"};
  if (!t.compared)
    return {kExitNothingCompared, "FAILED (nothing was compared): the recording has " + n(t.total) + " checks, the run reached none (refresh " +
                                      n(t.last) + " of " + n(t.end) + ")"};
  if (t.compared != t.total || t.last < t.end)
    return {kExitEndedEarly, "FAILED (ended early): stopped at refresh " + n(t.last) + " of " + n(t.end) + " after " + checks +
                                 "; game state equal in those; " + ram};
  if (require == Require::All && t.ramChecks != t.compared) return {kExitRefused, std::string("FAILED (refused): ") + kNoRam};
  return {kExitOk, "OK: game state equal in " + checks + " to the end (refresh " + n(t.last) + "); " + ram +
                       (t.ramDiffs ? ", accepted: only the state is required" : "")};
}

}  // namespace replay
