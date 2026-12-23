// What keeps the game's log useful after a failure (L5): the previous run's log is kept, the log has a size limit, and a
// crash writes one line with the exception and the call addresses. Header only, so tests need no game.
#pragma once
#include <windows.h>

#include <cstddef>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string_view>

namespace crashlog {

namespace fs = std::filesystem;

// "nfshp2.log" -> "nfshp2.prev.log".
inline fs::path PreviousLog(const fs::path& log) {
  fs::path p = log;
  p.replace_extension();
  p += L".prev";
  p += log.extension();
  return p;
}

// Before a run opens its log: the last run's becomes the previous one (replacing the one before). When it cannot be moved
// (another copy of the game has it open) nothing changes.
inline void KeepPreviousLog(const fs::path& log) { MoveFileExW(log.c_str(), PreviousLog(log).c_str(), MOVEFILE_REPLACE_EXISTING); }

// A normal session writes under 1 MB; a run that repeats a line for hours, or traces, would fill the disk.
constexpr std::size_t kLogLimit = 32u << 20;

// Past the limit only the lines that say how the run ended are still written.
struct LogLimit {
  std::size_t limit = kLogLimit, written = 0;
  bool Allow(std::string_view line) {
    if (written >= limit) return line.starts_with("Stopped") || line.starts_with("error:") || line.starts_with("crash:");
    written += line.size() + 1;
    return true;
  }
};

// The file name of the module that holds `address` and the offset in it (never its folder).
inline void Where(const void* address, char* out, std::size_t size) {
  HMODULE m = nullptr;
  wchar_t path[MAX_PATH] = {};
  if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, static_cast<LPCWSTR>(address), &m) ||
      !GetModuleFileNameW(m, path, MAX_PATH)) {
    std::snprintf(out, size, "%p", address);
    return;
  }
  const wchar_t* name = std::wcsrchr(path, L'\\');
  char utf8[MAX_PATH * 3] = {};
  WideCharToMultiByte(CP_UTF8, 0, name ? name + 1 : path, -1, utf8, static_cast<int>(sizeof utf8) - 1, nullptr, nullptr);
  std::snprintf(out, size, "%s+0x%llx", utf8, static_cast<unsigned long long>(static_cast<const char*>(address) - reinterpret_cast<const char*>(m)));
}

// "crash: exception C0000005 at nfshp2.exe+0x1234 (data address 0x0000000000000000); <game state>; called from a, b".
// No allocation: it runs inside the exception filter.
inline void CrashLine(const EXCEPTION_RECORD& e, const char* gameState, char* out, std::size_t size) {
  char at[MAX_PATH * 3 + 32];
  Where(e.ExceptionAddress, at, sizeof at);
  int n = std::snprintf(out, size, "crash: exception %08lX at %s", e.ExceptionCode, at);
  const auto room = [&] { return n >= 0 && static_cast<std::size_t>(n) < size; };
  if (room() && e.ExceptionCode == EXCEPTION_ACCESS_VIOLATION && e.NumberParameters >= 2)
    n += std::snprintf(out + n, size - n, " (data address 0x%016llx)", static_cast<unsigned long long>(e.ExceptionInformation[1]));
  if (room()) n += std::snprintf(out + n, size - n, "; %s", gameState);
  void* frames[12] = {};
  const USHORT count = CaptureStackBackTrace(0, 12, frames, nullptr);
  for (USHORT i = 0; i < count && room(); ++i) {
    Where(frames[i], at, sizeof at);
    n += std::snprintf(out + n, size - n, "%s%s", i ? ", " : "; stack ", at);
  }
}

}  // namespace crashlog
