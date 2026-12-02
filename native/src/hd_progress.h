// hp2-texup's machine-readable progress lines for a front end's ETA (header only, no dependencies; used by hp2-texup and tests,
// meant for the launcher later):
//   hp2-texup: plan fast_tex=N fast_px=P tool_tex=N tool_px=P scale=S
//   hp2-texup: work fast_done=N fast_px_done=P tool_done=N tool_px_done=P safe_mode=0|1
// fast = textures made on the CPU (glyph, few-colour, flat, tiny, Lanczos), tool = textures sent to Real-ESRGAN, px = input pixels.
// "plan" is printed once, when the split is known; "work" lines are cumulative and throttled (Throttle).
#pragma once

#include <charconv>
#include <cstdint>
#include <string>
#include <string_view>

namespace hdprogress {

struct Plan {
  std::uint64_t fastTex = 0, fastPx = 0, toolTex = 0, toolPx = 0;
  std::uint32_t scale = 0;
  bool operator==(const Plan&) const = default;
};

struct Work {
  std::uint64_t fastDone = 0, fastPxDone = 0, toolDone = 0, toolPxDone = 0;
  bool safeMode = false;
  bool operator==(const Work&) const = default;
};

inline constexpr std::string_view kPlanPrefix = "hp2-texup: plan ";
inline constexpr std::string_view kWorkPrefix = "hp2-texup: work ";

inline std::string FormatPlan(const Plan& p) {
  return std::string(kPlanPrefix) + "fast_tex=" + std::to_string(p.fastTex) + " fast_px=" + std::to_string(p.fastPx) + " tool_tex=" + std::to_string(p.toolTex) +
         " tool_px=" + std::to_string(p.toolPx) + " scale=" + std::to_string(p.scale);
}

inline std::string FormatWork(const Work& w) {
  return std::string(kWorkPrefix) + "fast_done=" + std::to_string(w.fastDone) + " fast_px_done=" + std::to_string(w.fastPxDone) + " tool_done=" + std::to_string(w.toolDone) +
         " tool_px_done=" + std::to_string(w.toolPxDone) + " safe_mode=" + (w.safeMode ? "1" : "0");
}

namespace detail {
// Reads "key=value" tokens after `prefix`, in order; every key must be exactly the expected one, every value a plain unsigned number.
template <std::size_t N>
inline bool ReadFields(std::string_view line, std::string_view prefix, const char* const (&keys)[N], std::uint64_t (&values)[N]) {
  if (line.substr(0, prefix.size()) != prefix) return false;
  line.remove_prefix(prefix.size());
  for (std::size_t i = 0; i < N; ++i) {
    const std::string_view key = keys[i];
    if (line.substr(0, key.size()) != key || line.size() <= key.size() || line[key.size()] != '=') return false;
    line.remove_prefix(key.size() + 1);
    const std::size_t end = line.find(' ');
    const std::string_view num = line.substr(0, end);
    if (num.empty()) return false;
    std::uint64_t v = 0;
    const auto r = std::from_chars(num.data(), num.data() + num.size(), v);
    if (r.ec != std::errc() || r.ptr != num.data() + num.size()) return false;
    values[i] = v;
    if (end == std::string_view::npos) return i + 1 == N;
    line.remove_prefix(end + 1);
  }
  while (!line.empty() && (line.front() == ' ' || line.front() == '\r' || line.front() == '\n')) line.remove_prefix(1);
  return line.empty();
}
}  // namespace detail

inline bool ParsePlan(std::string_view line, Plan& out) {
  static constexpr const char* keys[] = {"fast_tex", "fast_px", "tool_tex", "tool_px", "scale"};
  std::uint64_t v[5] = {};
  while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) line.remove_suffix(1);
  if (!detail::ReadFields(line, kPlanPrefix, keys, v) || v[4] > 0xFFFFFFFFull) return false;
  out = {v[0], v[1], v[2], v[3], static_cast<std::uint32_t>(v[4])};
  return true;
}

inline bool ParseWork(std::string_view line, Work& out) {
  static constexpr const char* keys[] = {"fast_done", "fast_px_done", "tool_done", "tool_px_done", "safe_mode"};
  std::uint64_t v[5] = {};
  while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) line.remove_suffix(1);
  if (!detail::ReadFields(line, kWorkPrefix, keys, v) || v[4] > 1) return false;
  out = {v[0], v[1], v[2], v[3], v[4] != 0};
  return true;
}

// At most one "work" line per `minIntervalMs`, only when something changed; `force` (completion) always prints a changed line.
// Not thread-safe: call under a lock.
struct Throttle {
  std::uint64_t minIntervalMs = 250;
  std::uint64_t lastMs = 0;
  bool any = false;
  Work last;
  bool ShouldPrint(std::uint64_t nowMs, const Work& w, bool force) {
    if (any && w == last) return false;
    if (!force && any && nowMs - lastMs < minIntervalMs) return false;
    any = true;
    lastMs = nowMs;
    last = w;
    return true;
  }
};

}  // namespace hdprogress
