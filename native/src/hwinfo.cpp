#include "hwinfo.h"
#include "crash_log.h"

#include <windows.h>
#include <intrin.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cwchar>
#include <map>
#include <mutex>
#include <vector>

namespace hw {
namespace {

struct Registered {
  const wchar_t* name;
  HANDLE handle;  // duplicate of the thread's handle (never closed: threads live for the process)
  std::uint64_t lastTicks;  // the thread's CPU cycles so far
};
std::mutex g_mutex;
std::vector<Registered> g_threads;
std::uint64_t g_lastQpc = 0, g_lastProcess = 0;

std::uint64_t ThreadTicks(HANDLE h) {  // (cycles)
  ULONG64 cycles = 0;
  return QueryThreadCycleTime(h, &cycles) ? cycles : 0;
}

}  // namespace

unsigned LogicalCpus() {
  static const unsigned n = [] {
    DWORD_PTR process = 0, system = 0;
    unsigned count = 0;
    if (GetProcessAffinityMask(GetCurrentProcess(), &process, &system) && process) {
      for (DWORD_PTR m = process; m; m &= m - 1) ++count;
    }
    if (!count) {
      SYSTEM_INFO si;
      GetSystemInfo(&si);
      count = si.dwNumberOfProcessors;
    }
    return std::max(1u, count);
  }();
  return n;
}

unsigned PhysicalCores() {
  static const unsigned n = [] {
    if (const char* e = std::getenv("HP2_CORES_LOGICAL"); e && *e && *e != '0') return LogicalCpus();
    DWORD_PTR process = 0, system = 0;
    if (!GetProcessAffinityMask(GetCurrentProcess(), &process, &system)) process = 0;
    DWORD bytes = 0;
    GetLogicalProcessorInformationEx(RelationProcessorCore, nullptr, &bytes);
    std::vector<char> buffer(bytes);
    unsigned cores = 0;
    if (bytes && GetLogicalProcessorInformationEx(RelationProcessorCore, reinterpret_cast<SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX*>(buffer.data()), &bytes)) {
      for (DWORD at = 0; at < bytes;) {
        const auto* info = reinterpret_cast<const SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX*>(buffer.data() + at);
        // a core counts when any of its threads is in the process's affinity (group 0: the mask is per group)
        bool usable = !process;
        for (WORD g = 0; g < info->Processor.GroupCount && !usable; ++g)
          if (info->Processor.GroupMask[g].Group != 0 || (info->Processor.GroupMask[g].Mask & process)) usable = true;
        if (usable) ++cores;
        at += info->Size;
      }
    }
    return cores ? std::min(cores, LogicalCpus()) : LogicalCpus();
  }();
  return n;
}

std::uint64_t InstalledRam() {
  static const std::uint64_t bytes = [] {
    MEMORYSTATUSEX m = {};
    m.dwLength = sizeof m;
    return GlobalMemoryStatusEx(&m) ? static_cast<std::uint64_t>(m.ullTotalPhys) : 0ull;
  }();
  return bytes;
}

namespace {
using TimePeriodFn = UINT(WINAPI*)(UINT);  // timeBeginPeriod / timeEndPeriod (winmm.dll, loaded here: no import library needed)
TimePeriodFn WinmmFunction(const char* name) {
  static const HMODULE winmm = LoadLibraryW(L"winmm.dll");
  return winmm ? reinterpret_cast<TimePeriodFn>(reinterpret_cast<void*>(GetProcAddress(winmm, name))) : nullptr;
}
}  // namespace

ProcessHygiene::ProcessHygiene() {
  if (const char* e = std::getenv("HP2_NO_HYGIENE"); e && *e && *e != '0') return;
  m_applied = true;
  SetPriorityClass(GetCurrentProcess(), ABOVE_NORMAL_PRIORITY_CLASS);
  PROCESS_POWER_THROTTLING_STATE state = {};  // StateMask 0 with the bits in ControlMask: the process opts out of both throttles
  state.Version = PROCESS_POWER_THROTTLING_CURRENT_VERSION;
  state.ControlMask = PROCESS_POWER_THROTTLING_EXECUTION_SPEED | PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION;
  state.StateMask = 0;
  SetProcessInformation(GetCurrentProcess(), ProcessPowerThrottling, &state, sizeof state);
  if (const char* r = std::getenv("HP2_TIMER_RES"); r && *r == '0' && !r[1]) return;  // HP2_TIMER_RES=0: keep the default timer resolution
  if (const TimePeriodFn begin = WinmmFunction("timeBeginPeriod")) m_timer = begin(1) == 0;
}

ProcessHygiene::~ProcessHygiene() {
  if (m_timer)
    if (const TimePeriodFn end = WinmmFunction("timeEndPeriod")) end(1);
}

void NameThread(const wchar_t* name) {
  using SetDesc = HRESULT(WINAPI*)(HANDLE, PCWSTR);
  static const SetDesc set = reinterpret_cast<SetDesc>(reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "SetThreadDescription")));
  if (set) set(GetCurrentThread(), name);
  crashlog::PrepareThread(name);  // (the names are string literals)
  HANDLE h = nullptr;
  if (!DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &h, THREAD_QUERY_LIMITED_INFORMATION, FALSE, 0)) return;
  std::lock_guard<std::mutex> lock(g_mutex);
  g_threads.push_back({name, h, ThreadTicks(h)});
}

std::uint64_t ThreadCycles(const wchar_t* name) {
  std::lock_guard<std::mutex> lock(g_mutex);
  for (const Registered& t : g_threads)
    if (std::wcscmp(t.name, name) == 0) return ThreadTicks(t.handle);
  return 0;
}

std::string ThreadCpuReport() {
  // CPU cycles (QueryThreadCycleTime) over the time-stamp counter's cycles of the same interval: GetThreadTimes counts in clock
  // ticks (15.6 ms, or 1 ms once the timer resolution is raised), which undercounts threads that sleep between frames.
  ULONG64 processCycles = 0;
  QueryProcessCycleTime(GetCurrentProcess(), &processCycles);
  const std::uint64_t process = processCycles, now = __rdtsc();
  std::lock_guard<std::mutex> lock(g_mutex);
  std::string out;
  if (g_lastQpc) {
    const double wall = static_cast<double>(now - g_lastQpc);  // time-stamp cycles
    std::map<std::string, std::pair<double, int>> sums;  // name -> (ticks, threads)
    std::vector<std::string> order;                      // in registration order
    for (Registered& t : g_threads) {
      const std::uint64_t ticks = ThreadTicks(t.handle);
      char name[64];
      snprintf(name, sizeof name, "%ls", t.name);
      if (!sums.count(name)) order.push_back(name);
      auto& s = sums[name];
      s.first += static_cast<double>(ticks - t.lastTicks);
      ++s.second;
      t.lastTicks = ticks;
    }
    char text[96];
    for (const std::string& n : order) {
      const auto& s = sums[n];
      if (s.second > 1) snprintf(text, sizeof text, "%s%s x%d %.0f%%", out.empty() ? "" : ", ", n.c_str(), s.second, s.first * 100.0 / wall);
      else snprintf(text, sizeof text, "%s%s %.0f%%", out.empty() ? "" : ", ", n.c_str(), s.first * 100.0 / wall);
      out += text;
    }
    snprintf(text, sizeof text, "%sprocess %.0f%% (%zu threads named)", out.empty() ? "" : ", ", static_cast<double>(process - g_lastProcess) * 100.0 / wall,
             g_threads.size());
    out += text;
  } else {
    for (Registered& t : g_threads) t.lastTicks = ThreadTicks(t.handle);
  }
  g_lastQpc = now;
  g_lastProcess = process;
  return out;
}

}  // namespace hw
