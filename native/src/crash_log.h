// What keeps the game's log useful after a failure (L5): the previous run's log is kept, the log has a size limit, and a
// crash writes one line with the exception and the call addresses. Header only, so tests need no game.
#pragma once
#include <windows.h>

#include <atomic>
#include <csignal>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <cstdint>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <string>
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
  std::size_t limit = kLogLimit;       // set once, before other threads log
  std::atomic<std::size_t> written{0};  // the audio threads log too
  bool Allow(std::string_view line) {
    if (written.load(std::memory_order_relaxed) >= limit) return line.starts_with("Stopped") || line.starts_with("error:") || line.starts_with("crash:");
    written.fetch_add(line.size() + 1, std::memory_order_relaxed);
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

// "; stack a, b" after the first `n` characters of `out`: module names and offsets only.
inline void AppendStack(char* out, std::size_t size, int n) {
  char at[MAX_PATH * 3 + 32];
  void* frames[12] = {};
  const USHORT count = CaptureStackBackTrace(0, 12, frames, nullptr);
  for (USHORT i = 0; i < count && n >= 0 && static_cast<std::size_t>(n) < size; ++i) {
    Where(frames[i], at, sizeof at);
    n += std::snprintf(out + n, size - n, "%s%s", i ? ", " : "; stack ", at);
  }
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
  AppendStack(out, size, n);
}

// ---- every way a run ends badly ----
// One "crash:" line for an unhandled exception (stack overflow included), std::terminate, abort, a pure virtual call and an
// invalid parameter in a runtime call; the process then ends as it would have. Only the first failure is written, so a failure
// inside the report cannot recurse. Nothing is allocated.
struct Reporter {
  void (*write)(const char* line) = nullptr;         // writes and flushes
  void (*state)(char* out, std::size_t size) = nullptr;  // where the game is
  void (*invalidEnd)() = nullptr;                    // how an invalid parameter ends (tests replace it)
  DWORD gameThread = 0;
  std::atomic<bool> done{false};
};
inline Reporter g_reporter;
inline thread_local const wchar_t* t_threadName = L"";
constexpr ULONG kStackForReport = 64u << 10;  // kept free below a stack overflow, for the line

inline void Report(const EXCEPTION_RECORD* e, const char* what) {
  Reporter& r = g_reporter;
  if (!r.write || r.done.exchange(true)) return;
  static char state[512], line[4096];
  char name[32] = {};
  for (std::size_t i = 0; i + 1 < sizeof name && t_threadName[i]; ++i) name[i] = static_cast<char>(t_threadName[i]);  // (our own ASCII names)
  const DWORD id = GetCurrentThreadId();
  const int n = std::snprintf(state, sizeof state, "thread %lu%s%s%s%s; ", id, name[0] ? " '" : "", name, name[0] ? "'" : "",
                              id == r.gameThread ? "" : " (not the game thread)");
  if (r.state && n > 0 && static_cast<std::size_t>(n) < sizeof state) r.state(state + n, sizeof state - static_cast<std::size_t>(n));
  if (e) {
    CrashLine(*e, state, line, sizeof line);
  } else {
    AppendStack(line, sizeof line, std::snprintf(line, sizeof line, "crash: %s; %s", what, state));
  }
  r.write(line);
}

inline LONG WINAPI Filter(EXCEPTION_POINTERS* info) {
  Report(info->ExceptionRecord, "exception");
  return EXCEPTION_CONTINUE_SEARCH;
}
inline void OnAbort(int) { Report(nullptr, "abort"); }  // (abort goes on to end the process)
[[noreturn]] inline void OnTerminate() {
  Report(nullptr, "std::terminate");
  std::abort();
}
inline void __cdecl OnPureCall() {
  Report(nullptr, "pure virtual call");
  std::abort();
}
inline void __cdecl OnInvalidParameter(const wchar_t*, const wchar_t*, const wchar_t*, unsigned int, uintptr_t) {
  Report(nullptr, "invalid parameter in a runtime call");
  if (g_reporter.invalidEnd) g_reporter.invalidEnd();
  _invoke_watson(nullptr, nullptr, nullptr, 0, 0);  // what the runtime does without a handler
}

// Once per fiber: room for the report after a stack overflow.
inline void PrepareStack() {
  ULONG bytes = kStackForReport;
  SetThreadStackGuarantee(&bytes);
}
// Once per thread (`name` must stay valid): the same, the name for the line, and std::terminate (MSVC keeps that per thread).
inline void PrepareThread(const wchar_t* name) {
  t_threadName = name;
  PrepareStack();
  std::set_terminate(&OnTerminate);
}
// On the game thread, once the log is open.
inline void Install(void (*write)(const char*), void (*state)(char*, std::size_t)) {
  g_reporter.write = write;
  g_reporter.state = state;
  g_reporter.gameThread = GetCurrentThreadId();
  PrepareThread(L"game");
  SetUnhandledExceptionFilter(&Filter);
  std::signal(SIGABRT, &OnAbort);
  _set_purecall_handler(&OnPureCall);
  _set_invalid_parameter_handler(&OnInvalidParameter);
}

// Where the game was when it stopped (K9): the guest address, its return address register, and the return addresses still
// on its stack. A word counts when the instruction two before it is a call (jal / jalr); `word(a)` reads guest memory.
// The text is for the "Stopped:" line. Old values can survive on a stack, so these are leads, not a proven call chain.
template <class ReadWord>
std::string GuestPlace(ReadWord word, std::uint32_t pc, std::uint32_t ra, std::uint32_t sp, std::uint32_t ramSize) {
  constexpr std::uint32_t kTextStart = 0x00100000, kStackWords = 256;
  constexpr int kMost = 8;
  char b[64];
  std::snprintf(b, sizeof b, "at %08X (return address %08X", pc, ra);
  std::string out = b;
  int found = 0;
  for (std::uint32_t i = 0; i < kStackWords && found < kMost; ++i) {
    const std::uint32_t at = (sp & 0x1FFFFFFCu) + i * 4;
    if (at + 4 > ramSize) break;
    const std::uint32_t v = word(at);
    if ((v & 3) || v < kTextStart || v >= ramSize) continue;
    const std::uint32_t call = word(v - 8);
    if ((call >> 26) != 3 && ((call >> 26) != 0 || (call & 0x3F) != 9)) continue;
    std::snprintf(b, sizeof b, "%s %08X", found++ ? "" : ", on the stack", v);
    out += b;
  }
  return out + ")";
}

}  // namespace crashlog
