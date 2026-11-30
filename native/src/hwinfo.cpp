#include "hwinfo.h"

#include <windows.h>

#include <cstdio>
#include <map>
#include <mutex>
#include <vector>

namespace hw {
namespace {

struct Registered {
  const wchar_t* name;
  HANDLE handle;  // duplicate of the thread's handle (never closed: threads live for the process)
  std::uint64_t lastTicks;  // user + kernel, 100 ns units
};
std::mutex g_mutex;
std::vector<Registered> g_threads;
std::uint64_t g_lastQpc = 0, g_lastProcess = 0;

std::uint64_t FileTimeTicks(const FILETIME& a, const FILETIME& b) {
  return ((static_cast<std::uint64_t>(a.dwHighDateTime) << 32) | a.dwLowDateTime) + ((static_cast<std::uint64_t>(b.dwHighDateTime) << 32) | b.dwLowDateTime);
}
std::uint64_t ThreadTicks(HANDLE h) {
  FILETIME c, e, k, u;
  return GetThreadTimes(h, &c, &e, &k, &u) ? FileTimeTicks(k, u) : 0;
}

}  // namespace

void NameThread(const wchar_t* name) {
  using SetDesc = HRESULT(WINAPI*)(HANDLE, PCWSTR);
  static const SetDesc set = reinterpret_cast<SetDesc>(reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "SetThreadDescription")));
  if (set) set(GetCurrentThread(), name);
  HANDLE h = nullptr;
  if (!DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &h, THREAD_QUERY_LIMITED_INFORMATION, FALSE, 0)) return;
  std::lock_guard<std::mutex> lock(g_mutex);
  g_threads.push_back({name, h, ThreadTicks(h)});
}

std::string ThreadCpuReport() {
  LARGE_INTEGER q, f;
  QueryPerformanceCounter(&q);
  QueryPerformanceFrequency(&f);
  FILETIME c, e, k, u;
  GetProcessTimes(GetCurrentProcess(), &c, &e, &k, &u);
  const std::uint64_t process = FileTimeTicks(k, u), now = static_cast<std::uint64_t>(q.QuadPart);
  std::lock_guard<std::mutex> lock(g_mutex);
  std::string out;
  if (g_lastQpc) {
    const double wall = static_cast<double>(now - g_lastQpc) / static_cast<double>(f.QuadPart) * 1.0e7;  // 100 ns units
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
