// Health checks of hp2-texup's upscaler runs (docs/research/texture-batching-benchmark.md): realesrgan-ncnn-vulkan can lose the
// Vulkan device (`vkQueueSubmit failed -4`, VK_ERROR_DEVICE_LOST) in the middle of a run and still EXIT 0 while it writes every
// output file, as garbage. Pure logic here (no process, no GPU): failure text detection, a bounded output monitor, the retry ladder
// and the check of an expected output file. texup_main.cpp wires them to the tool process.
#pragma once
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>
#include <string_view>

namespace texhealth {

// Lower-case substrings of the tool's stderr/stdout that mean the GPU work failed (checked case-insensitively).
inline constexpr std::string_view kFailurePatterns[] = {
    "vkqueuesubmit failed", "vkwaitforfences failed", "vkallocatememory failed", "device lost", "out of memory", "failed -",
};

inline bool ToolOutputLooksFailed(std::string_view text) {
  std::string low(text);
  for (char& c : low) c = static_cast<char>(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c);
  for (const std::string_view p : kFailurePatterns)
    if (low.find(p) != std::string::npos) return true;
  return false;
}

// Bounded capture of a tool's output: the last kTailBytes and a count of failing lines; memory never grows with the output.
class OutputMonitor {
 public:
  static constexpr std::size_t kTailBytes = 16 * 1024;
  static constexpr std::size_t kMaxLine = 1024;  // a longer line is judged by its first kMaxLine bytes
  // Feeds a chunk (any split of the stream); returns the number of failing lines that this chunk completed or contained.
  int Feed(std::string_view chunk) {
    tail_.append(chunk);
    if (tail_.size() > kTailBytes) tail_.erase(0, tail_.size() - kTailBytes);
    int found = 0;
    for (const char c : chunk) {
      if (c == '\n' || c == '\r') {
        found += EndLine();
      } else if (line_.size() < kMaxLine) {
        line_.push_back(c);
      }
    }
    // a failing text without a line end yet (the tool can be killed before it): judged now, counted once
    if (!line_.empty() && !lineCounted_ && ToolOutputLooksFailed(line_)) {
      lineCounted_ = true;
      ++failures_;
      ++found;
    }
    return found;
  }
  int Failures() const { return failures_; }
  const std::string& Tail() const { return tail_; }
  void Reset() { *this = OutputMonitor(); }

 private:
  int EndLine() {
    int n = 0;
    if (!line_.empty() && !lineCounted_ && ToolOutputLooksFailed(line_)) ++failures_, n = 1;
    line_.clear();
    lineCounted_ = false;
    return n;
  }
  std::string tail_, line_;
  bool lineCounted_ = false;
  int failures_ = 0;
};

// The retry ladder for the textures of a failed run (rung 1..kMaxRungs): rung 1 the whole remainder again with -j 1:1:1, rung 2
// half of it per tool process, rung 3 one texture per process with a pause between two GPU re-initialisations.
inline constexpr int kMaxRungs = 3;
struct RetryRung {
  bool valid = false;
  int jLoad = 1, jProc = 1, jSave = 1;
  std::size_t chunk = 0;  // textures per tool process
  unsigned sleepMs = 0;   // pause before every process of this rung (rung 3: between GPU re-inits)
};
inline RetryRung PlanRetry(int rung, std::size_t remaining) {
  RetryRung r;
  if (rung < 1 || rung > kMaxRungs || remaining == 0) return r;
  r.valid = true;
  r.chunk = rung == 1 ? remaining : rung == 2 ? (remaining + 1) / 2 : 1;
  r.sleepMs = rung == 3 ? 500 : 0;
  return r;
}

// Does the file hold a plausible output for an input of w x h at `factor` (4 for the tool)? Header check only (PNG IHDR).
enum class OutputCheck { Ok, Missing, Empty, Unreadable, WrongSize };
inline OutputCheck CheckOutputFile(const std::filesystem::path& file, std::uint32_t w, std::uint32_t h, std::uint32_t factor) {
  std::error_code ec;
  if (!std::filesystem::exists(file, ec)) return OutputCheck::Missing;
  const auto size = std::filesystem::file_size(file, ec);
  if (ec) return OutputCheck::Unreadable;
  if (size == 0) return OutputCheck::Empty;
  unsigned char hdr[24] = {};
  std::FILE* f = _wfopen(file.c_str(), L"rb");
  if (!f) return OutputCheck::Unreadable;
  const bool ok = std::fread(hdr, 1, sizeof hdr, f) == sizeof hdr && std::memcmp(hdr, "\x89PNG\r\n\x1a\n", 8) == 0 && std::memcmp(hdr + 12, "IHDR", 4) == 0;
  std::fclose(f);
  if (!ok) return OutputCheck::Unreadable;
  const auto be = [&](int at) { return static_cast<std::uint32_t>(hdr[at]) << 24 | static_cast<std::uint32_t>(hdr[at + 1]) << 16 | static_cast<std::uint32_t>(hdr[at + 2]) << 8 | hdr[at + 3]; };
  return be(16) == w * factor && be(20) == h * factor ? OutputCheck::Ok : OutputCheck::WrongSize;
}

}  // namespace texhealth
