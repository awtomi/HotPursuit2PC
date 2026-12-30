// nfshp2 - the native runtime (ADR 0012). No emulator code: this
// program links none of the reference core. It loads the game's executable
// from the user's ROM folder into its own memory, loads the code package the
// translator built for its own state layout (hp2code.dll), and runs the game
// program as native x64 code. What the PlayStation 2 provided around the
// program is provided here, as host code:
//   - the kernel services the game calls (threads, semaphores, interrupt
//     handlers, vertical blank) - EE threads are Windows fibers;
//   - the hardware registers it touches (timers, interrupt and DMA
//     controllers, graphics status) - as far as implemented, logged otherwise;
//   - the system libraries' RPC calls to the I/O processor (ADR 0011) - host
//     services at the library's entry functions.
// Development build: it reports how far the game gets and why it stops.
#include <cmath>
#include <windows.h>
#include <intrin.h>

#include <dbghelp.h>
#pragma comment(lib, "dbghelp.lib")
#ifdef HP2_AUTOPILOT
#define PSAPI_VERSION 2  // GetProcessMemoryInfo from kernel32: no new library
#include <psapi.h>
#include <stop_token>
#include <utility>

#include "stall_watch.h"
#endif
#include <atomic>
#include <filesystem>
#include <thread>

#include <algorithm>
#include <cstdlib>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <deque>
#include <map>
#include <unordered_map>
#include <memory>
#include <mutex>
#include <algorithm>

#include "virtual_disc.h"
#include "app_identity.h"
#include "audio.h"
#ifdef HP2_AUTOPILOT
#include "autopilot/autopilot.h"  // test-only (ADR 0049); not in a release
#include "autopilot/session.h"    // test-only recording and replay (ADR 0050)
#include "autopilot/voice_clock.h"
#endif
#include "streamer_speech.h"
#include "escape_key.h"
#include "race_log.h"
#include "screen_state.h"
#include "gs.h"
#include "gs_gpu.h"
#include "menu_repeat.h"
#include "overlay.h"
#include "adapter_pick.h"
#include "disc_message.h"
#include "first_run.h"
#include "auto_scale.h"
#include "game_paths.h"
#include "hp2_version.h"
#include "hw_budget.h"
#include "i18n.h"
#include "instance_lock.h"
#include "hwinfo.h"
#include "memcard.h"
#include "autosave_default.h"
#include "crash_log.h"
#include "log_path.h"
#include "mouse_nav.h"
#include "perf.h"
#include "perf_guard.h"
#include "rtc_clock.h"
#include "prim_fast.h"
#include "present.h"
#include "stall_record.h"
#include "tex_cache.h"
#include "texture_pack.h"
#include "units.h"
#include "userdata.h"
#include <set>
#include <string>
#include <vector>
#include <format>
#include <iterator>

#include "hp2/code_package.h"
#include "hp2/cpu_level.h"
#include "hp2/elf.h"
#include "hp2/game_patches.h"
#include "camera_orbit.h"
#include "hp2/patch_guard.h"
#include "hp2/io.h"
#include "hp2/native_state.h"
#include "hp2/r5900.h"
#include "controls.h"
#include "pacing.h"
#include "rumble_ini.h"
#include "pad_device.h"
#include "pad_ports.h"  // what the second port is given
#include "input_gate.h"
#include "key_steer.h"
#include "close_ask.h"

using namespace hp2;

namespace {

constexpr std::uint32_t kReturn = 0xFFFFFFF0u;  // return address of threads and handlers: back to the runtime
constexpr int kSliceQuota = 100000;  // guest cycles before the translated code returns to the scheduler (refresh interrupts have
                                     // their own check every 64 entries; 20000 cost two fiber switches far too often in races)

using EeCode = void (*)(std::uint8_t* state, std::uint8_t* ram, std::uint8_t* spr, const void* runtime);

FILE* g_log = nullptr;
thread_local bool t_gameThread = false;  // set where the game's thread is named
bool g_verbose = false;
crashlog::LogLimit g_logLimit;
// The folders a log line may name. A log gets sent to strangers: they are written as tags, any other path as <path>.
std::vector<logpath::Root<char>> g_logRoots;
void Log(const char* format, ...) {
  char raw[1024];
  va_list args;
  va_start(args, format);
  vsnprintf(raw, sizeof raw, format, args);
  va_end(args);
  const std::string text = logpath::Private(std::string(raw), g_logRoots);
  printf("%s\n", text.c_str());
  if (g_log && g_logLimit.Allow(text)) {
    const stall::Scope hold(stall::Site::GameLogFile, t_gameThread);  // (the audio threads log too)
    fprintf(g_log, "%s\n", text.c_str());
    fflush(g_log);
  }
}
void StartAudio() {
  audio::SetLog([](const char* line) { Log("%s", line); });
  Log("Audio: %s", audio::Init() ? "XAudio2 ready" : audio::LastError());
}
std::set<std::string> g_once;
void LogOnce(const std::string& key, const char* format, ...) {
  if (!g_once.insert(key).second) return;
  char text[1024];
  va_list args;
  va_start(args, format);
  vsnprintf(text, sizeof text, format, args);
  va_end(args);
  Log("%s", text);
}

// ---- memory ----------------------------------------------------------------
std::uint8_t* g_ram = nullptr;
std::uint8_t* g_spr = nullptr;
std::uint32_t Phys(std::uint32_t a) { return a & 0x1FFFFFFF; }
bool InRam(std::uint32_t a, std::uint32_t size = 4) { return Phys(a) + size <= kNativeRamSize; }
template <class T>
T Rd(std::uint32_t a) {
  T v{};
  if (InRam(a, sizeof(T))) memcpy(&v, g_ram + Phys(a), sizeof(T));
  return v;
}
template <class T>
void Wr(std::uint32_t a, T v) {
  if (InRam(a, sizeof(T))) memcpy(g_ram + Phys(a), &v, sizeof(T));
}
std::string GuestString(std::uint32_t a, std::size_t max = 200) {
  std::string s;
  for (; s.size() < max && InRam(a, 1) && g_ram[Phys(a)]; ++a) s += static_cast<char>(g_ram[Phys(a)]);
  return s;
}

// ---- code package ------------------------------------------------------------
const Hp2CodeTable* g_table = nullptr;
void* FindCode(std::uint32_t pc) {
  // a direct-mapped cache in front of the two binary searches (about 2.4 million lookups per second in a race)
  struct Slot { std::uint32_t pc; void* code; };
  static Slot cache[1 << 14] = {};
  Slot& slot = cache[(pc >> 2) & ((1 << 14) - 1)];
  if (slot.code && slot.pc == pc) return slot.code;
  auto find = [&](const Hp2CodeEntry* list, std::uint32_t n) -> void* {
    const auto* end = list + n;
    const auto* it = std::lower_bound(list, end, pc, [](const Hp2CodeEntry& e, std::uint32_t a) { return e.address < a; });
    return it != end && it->address == pc ? it->code : nullptr;
  };
  void* c = find(g_table->functions, g_table->function_count);
  if (!c) c = find(g_table->entries, g_table->entry_count);
  if (c) slot = {pc, c};
  return c;
}

// ---- development: sampling profiler of the game's thread (HP2_SAMPLE=<script s>: from then until the end) ------------
// Every millisecond a helper thread stops the game's thread for an instant and notes where it is. At the end the places are
// named: runtime functions by the build's symbols (dev preset), translated game code by the guest function it belongs to.
std::atomic<bool> g_sampleOn{false}, g_sampleQuit{false};
std::thread g_sampler;
struct SampleKey {
  std::uint64_t rip, caller, caller2;  // caller: the first return address into this executable on the stack (system calls: who made them); caller2: the next one
  std::string group;                   // "game" (the game's thread) or a group of the GS's threads (gs::ProfiledThreads)
  bool operator==(const SampleKey& o) const { return rip == o.rip && caller == o.caller && caller2 == o.caller2 && group == o.group; }
};
struct SampleKeyHash {
  std::size_t operator()(const SampleKey& k) const { return std::hash<std::uint64_t>()(k.rip * 31 + k.caller * 17 + k.caller2) ^ std::hash<std::string>()(k.group); }
};
std::unordered_map<SampleKey, std::uint32_t, SampleKeyHash> g_samples;
void StartSampler() {
  HANDLE self = nullptr;
  DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &self,
                  THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, 0);
  g_sampler = std::thread([self] {
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(GetModuleHandleW(nullptr));
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(reinterpret_cast<const std::uint8_t*>(dos) + dos->e_lfanew);
    std::uint64_t exeLo = reinterpret_cast<std::uint64_t>(dos), exeHi = exeLo + nt->OptionalHeader.SizeOfImage;
    const IMAGE_SECTION_HEADER* sec = IMAGE_FIRST_SECTION(nt);
    for (unsigned i = 0; i < nt->FileHeader.NumberOfSections; ++i)  // code only (stack values pointing at data are not callers)
      if (memcmp(sec[i].Name, ".text", 5) == 0) {
        exeHi = exeLo + sec[i].VirtualAddress + sec[i].Misc.VirtualSize;
        exeLo += sec[i].VirtualAddress;
      }
    std::vector<std::pair<std::string, void*>> threads;
    for (unsigned tick = 0; !g_sampleQuit; ++tick) {
      Sleep(1);
      if (!g_sampleOn) continue;
      if (tick % 256 == 0) {  // the GS's threads (they start late)
        threads = gs::ProfiledThreads();
        threads.insert(threads.begin(), {"game", self});
      }
      for (const auto& [group, handle] : threads) {
        HANDLE h = static_cast<HANDLE>(handle);
        if (SuspendThread(h) == static_cast<DWORD>(-1)) continue;
        CONTEXT c = {};
        c.ContextFlags = CONTEXT_CONTROL | CONTEXT_INTEGER;
        const bool ok = GetThreadContext(h, &c) != 0;
        std::uint64_t caller = 0, caller2 = 0;
        if (ok && (c.Rip < exeLo || c.Rip >= exeHi)) {  // real unwind (unwind tables) while the thread is stopped: the first two frames inside the exe
          CONTEXT u = c;
          for (int depth = 0; depth < 48 && !caller2 && u.Rip; ++depth) {
            DWORD64 base = 0;
            const RUNTIME_FUNCTION* rf = RtlLookupFunctionEntry(u.Rip, &base, nullptr);
            if (!rf) {  // leaf without tables: the return address is at [rsp]
              u.Rip = *reinterpret_cast<const std::uint64_t*>(u.Rsp);
              u.Rsp += 8;
            } else {
              void* handlerData = nullptr;
              DWORD64 frame = 0;
              RtlVirtualUnwind(UNW_FLAG_NHANDLER, base, u.Rip, const_cast<RUNTIME_FUNCTION*>(rf), &u, &handlerData, &frame, nullptr);
            }
            if (u.Rip >= exeLo && u.Rip < exeHi) {
              if (!caller) caller = u.Rip;
              else caller2 = u.Rip;
            }
          }
        }
        std::uint64_t stack[1024] = {};  // (driver frames are deep: 768 bytes only held stale values of earlier calls)
        if (ok) {  // (a shallow stack ends sooner: ReadProcessMemory fails instead of faulting; then a shorter read)
          SIZE_T got = 0;
          for (SIZE_T len : {sizeof stack, SIZE_T{2048}, SIZE_T{512}, SIZE_T{64}})
            if (ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(c.Rsp), stack, len, &got)) break;
        }
        ResumeThread(h);  // (before touching the heap: the thread may hold its lock)
        if (!ok) continue;
        if (!caller && (c.Rip < exeLo || c.Rip >= exeHi))  // (unwind found nothing: scan the stack as before)
          for (std::uint64_t v : stack)
            if (v >= exeLo && v < exeHi) {
              if (!caller) caller = v;
              else { caller2 = v; break; }
            }
        ++g_samples[{c.Rip, caller, caller2, group}];
      }
    }
    CloseHandle(self);
  });
}
void ReportSamples() {
  if (!g_sampler.joinable()) return;
  g_sampleQuit = true;
  g_sampler.join();
  SymSetOptions(SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS | SYMOPT_LOAD_LINES);
  SymInitialize(GetCurrentProcess(), nullptr, TRUE);
  std::vector<std::pair<std::uintptr_t, std::uint32_t>> starts;  // host code of each translated game function -> guest address
  for (std::uint32_t i = 0; i < g_table->function_count; ++i)
    starts.emplace_back(reinterpret_cast<std::uintptr_t>(g_table->functions[i].code), g_table->functions[i].address);
  std::sort(starts.begin(), starts.end());
  HMODULE codeModule = nullptr;
  GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                     reinterpret_cast<LPCWSTR>(g_table->functions[0].code), &codeModule);
  auto nameOf = [&](std::uint64_t rip) -> std::string {
    HMODULE m = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, reinterpret_cast<LPCWSTR>(rip), &m);
    char name[256];
    if (m && m == codeModule) {
      auto it = std::upper_bound(starts.begin(), starts.end(), std::make_pair(static_cast<std::uintptr_t>(rip), ~0u));
      snprintf(name, sizeof name, "game %08X", it == starts.begin() ? 0u : std::prev(it)->second);
      return name;
    }
    alignas(SYMBOL_INFO) char buffer[sizeof(SYMBOL_INFO) + 200] = {};
    auto* sym = reinterpret_cast<SYMBOL_INFO*>(buffer);
    sym->SizeOfStruct = sizeof(SYMBOL_INFO);
    sym->MaxNameLen = 199;
    DWORD64 disp = 0;
    wchar_t file[MAX_PATH] = L"?";
    if (m) GetModuleFileNameW(m, file, MAX_PATH);
    const std::wstring modName = std::filesystem::path(file).filename().wstring();
    const bool ours = m != nullptr && m == GetModuleHandleW(nullptr);
    const bool symOk = SymFromAddr(GetCurrentProcess(), rip, &disp, sym) != 0;
    if (ours) {
      if (symOk) return sym->Name;
    } else if (symOk) {
      snprintf(name, sizeof name, "%ls!%s+0x%llx", modName.c_str(), sym->Name, static_cast<unsigned long long>(disp));
      return name;
    } else {
      snprintf(name, sizeof name, "%ls+0x%llx", modName.c_str(), static_cast<unsigned long long>(rip - reinterpret_cast<std::uint64_t>(m)));
      return name;
    }
    snprintf(name, sizeof name, "[%ls]", modName.c_str());
    return name;
  };
  auto callerOf = [&](std::uint64_t ret) -> std::string {  // a return address: function (file:line of the call)
    std::string s = nameOf(ret);
    IMAGEHLP_LINE64 line = {};
    line.SizeOfStruct = sizeof line;
    DWORD ld = 0;
    if (SymGetLineFromAddr64(GetCurrentProcess(), ret - 1, &ld, &line)) {
      char buf[64];
      snprintf(buf, sizeof buf, " (%s:%lu)", std::filesystem::path(line.FileName).filename().string().c_str(), static_cast<unsigned long>(line.LineNumber));
      s += buf;
    }
    return s;
  };
  std::map<std::string, std::map<std::string, std::uint64_t>> byGroup;  // group -> name -> samples
  std::map<std::string, std::uint64_t> totals;
  for (const auto& [key, n] : g_samples) {
    totals[key.group] += n;
    std::string label = nameOf(key.rip);
    if (key.caller) label += " <- " + callerOf(key.caller);
    if (key.caller2) label += " <- " + callerOf(key.caller2);
    byGroup[key.group][label] += n;
  }
  for (const auto& [group, names] : byGroup) {
    std::vector<std::pair<std::uint64_t, std::string>> top;
    for (const auto& [k, v] : names) top.emplace_back(v, k);
    std::sort(top.rbegin(), top.rend());
    const std::uint64_t total = totals[group];
    Log("profile: %s threads: %llu samples (1 ms apart, all threads of the group together)", group.c_str(), static_cast<unsigned long long>(total));
    for (std::size_t i = 0; i < top.size() && i < 30; ++i)
      Log("profile: %s %5.1f%%  %s", group.c_str(), 100.0 * static_cast<double>(top[i].first) / static_cast<double>(total ? total : 1), top[i].second.c_str());
  }
  SymCleanup(GetCurrentProcess());
}

// ---- kernel objects ------------------------------------------------------------
enum ThreadStatus { kRun = 1, kReady = 2, kWait = 4, kSuspend = 8, kDormant = 0x10 };
struct Thread {
  int id = 0;
  bool used = false;
  NativeState s;
  int status = kDormant;
  int priority = 0;
  std::uint32_t entry = 0, stack = 0, stack_size = 0, gp = 0;
  int wakeups = 0;
  int wait_sema = -1;
  bool sleeping = false;
  void* fiber = nullptr;
};
struct Sema {
  bool used = false;
  int count = 0, max = 0;
  std::deque<int> waiters;
};
struct Handler {
  int id;
  std::uint32_t cause, function, arg;
};
std::vector<Thread*> g_threads;  // index = id
std::vector<Sema> g_semas(1);
std::vector<Handler> g_intc, g_dmac;
int g_nextHandler = 1;
Thread* g_current = nullptr;   // thread whose fiber is running (also while a handler interrupts it: null then)
bool g_inHandler = false;
void* g_mainFiber = nullptr;
bool g_resched = false;
std::uint32_t g_status = 0x70030C13;  // COP0 Status; bit 16 = EIE
std::uint32_t g_intcMask = 0, g_intcStat = 0, g_dmacStat = 0;
std::uint32_t g_vsyncFlag1 = 0, g_vsyncFlag2 = 0;
std::uint32_t g_heapStart = 0, g_heapEnd = 0;
std::deque<std::pair<std::uint32_t, std::uint32_t>> g_pendingDmac;  // channel, unused
std::map<std::uint32_t, std::uint32_t> g_hw;                       // hardware registers as last written
void PadPoll();
void SendScreenName(std::uint32_t channel);  // (defined with the pad code below)
void PadActDma(std::uint32_t src);
std::uint64_t g_vblanks = 0, g_steps = 0, g_syscalls = 0, g_rpcCalls = 0;
#ifdef HP2_AUTOPILOT
// Test-only (ADR 0050): while a run is recorded or replayed, everything the guest can see of time comes from its own progress.
bool g_lockstep = false;
replay::Clock g_vclock;
std::unique_ptr<replay::Voices> g_vvoices;  // the sound effect voices in game time
#else
constexpr bool g_lockstep = false;
#endif
std::unordered_map<std::uint32_t, std::uint64_t> g_funcCount;  // function -> entries (traced packages)
std::vector<std::uint32_t> g_funcOrder;                        // functions in order of their first entry
LARGE_INTEGER g_qpf, g_nextVblank;
// Drift-free refresh grid (real time, turbo 1): the refresh n is due at g_tickStart + n * 1001/60000 s (pacing::NextDeadline).
std::uint64_t g_tickStart = 0, g_tickN = 0, g_ticksLostTotal = 0;
bool g_tickGridOn = false;
std::uint64_t g_ivN = 0, g_ivSlow = 0, g_ivFast = 0;  // real time between refreshes (ms): count, over 20 ms, under 12 ms, sum, sum of squares, longest
double g_ivSum = 0, g_ivSq = 0, g_ivMax = 0;
// A cheap clock in QPC units for the hot paths (refresh due checks, the game's timer and Count reads): the CPU's cycle
// counter, anchored to QueryPerformanceCounter once per refresh (a QPC read per check cost ~7 % of the game's thread).
double g_qpcPerTsc = 0.0;
std::uint64_t g_anchorTsc = 0;
LONGLONG g_anchorQpc = 0;
LONGLONG NowQpc() {
  if (g_qpcPerTsc <= 0.0) {
    LARGE_INTEGER n;
    QueryPerformanceCounter(&n);
    return n.QuadPart;
  }
  return g_anchorQpc + static_cast<LONGLONG>(static_cast<double>(__rdtsc() - g_anchorTsc) * g_qpcPerTsc);
}
void AnchorClock() {  // once per refresh: exact again, and the cycle rate refined
  LARGE_INTEGER n;
  QueryPerformanceCounter(&n);
  const std::uint64_t t = __rdtsc();
  if (g_anchorTsc && t > g_anchorTsc && n.QuadPart > g_anchorQpc) {
    const double r = static_cast<double>(n.QuadPart - g_anchorQpc) / static_cast<double>(t - g_anchorTsc);
    g_qpcPerTsc = g_qpcPerTsc > 0.0 ? g_qpcPerTsc * 0.9 + r * 0.1 : r;
  }
  g_anchorQpc = n.QuadPart;
  g_anchorTsc = t;
}
// The refresh is due: NowQpc() >= g_nextVblank, as a comparison of cycle counters (the deadline is worked out again only
// when the refresh time or the anchor changes: once per refresh), so the check made after every 64 code entries costs a
// __rdtsc and no floating-point conversion.
bool VblankDue() {
#ifdef HP2_AUTOPILOT
  if (g_lockstep) return g_vclock.Due(g_vblanks);
#endif
  if (g_qpcPerTsc <= 0.0) return NowQpc() >= g_nextVblank.QuadPart;
  static LONGLONG stampNext = -1;
  static std::uint64_t stampAnchor = 0, deadline = 0;
  if (stampNext != g_nextVblank.QuadPart || stampAnchor != g_anchorTsc) {
    stampNext = g_nextVblank.QuadPart;
    stampAnchor = g_anchorTsc;
    const double cycles = static_cast<double>(g_nextVblank.QuadPart - g_anchorQpc) / g_qpcPerTsc;
    deadline = cycles <= 0.0 ? 0 : g_anchorTsc + static_cast<std::uint64_t>(std::ceil(cycles));
  }
  return __rdtsc() >= deadline;
}
std::uint64_t g_idleTicks = 0;  // time with every game thread waiting (perf line: what is left of each refresh)
// ---- idle polling loops (perf round 3, L1) and the same-thread fast path (L8) -------------------------------------------
// g_events counts what can change what the game's code sees besides its own memory writes: hardware writes, timer and Count
// reads, ei/di/mtc0, kernel calls and hooks, interrupt handlers and the refresh. A loop pass without one that leaves the
// registers as the previous pass did is polling memory only an event can change (idle::SpinDetector): with no other game
// thread ready, the game's thread then sleeps until the next refresh is due (it spun a whole core before: menus included).
// HP2_IDLE_SLEEP=0 spins as before; HP2_FAST_STEP=0 sends every loop pass and time slice through the scheduler as before.
std::uint64_t g_events = 0;
idle::SpinDetector g_spin;
constexpr int kSpinPasses = 2;      // identical quiet passes in a row before the loop counts as idle
bool g_spinIdle = false;            // the current thread's last pass completed an idle loop (Step -> scheduler)
std::uint64_t g_spinEvents = 0;     // g_events when it did
const void* g_spinThread = nullptr; // (the Thread)
std::uint64_t g_spinSleeps = 0, g_spinSleepTicks = 0, g_fastSteps = 0, g_slowSteps = 0;  // perf line counters
const bool g_idleSleepOn = [] { const char* e = std::getenv("HP2_IDLE_SLEEP"); return !(e && e[0] == '0'); }();
const bool g_fastStepOn = [] { const char* e = std::getenv("HP2_FAST_STEP"); return !(e && e[0] == '0'); }();
// HP2_IDLE_MARGIN_US overrides the margin; otherwise it adapts to the wake-up lateness seen (pacing::AdaptiveMarginUs, 64 samples).
const std::int64_t g_idleMarginOverrideUs = [] { const char* e = std::getenv("HP2_IDLE_MARGIN_US"); return e ? std::max<std::int64_t>(0, atoll(e)) : -1; }();
// Sleeps until `margin` before the QPC deadline (a high-resolution waitable timer: Sleep(1) is up to 15.6 ms without
// timeBeginPeriod), then spins (_mm_pause) to the deadline. Without such a timer (Windows before 10 1803) it returns at once:
// the caller spins as before.
void WaitUntilQpc(LONGLONG deadline) {
  const stall::Scope hold(stall::Site::GameIdleSleep);
  static HANDLE timer = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
  if (!timer) return;
  static float lateRing[64] = {};
  static int lateN = 0, latePos = 0, lateSince = 0;
  static std::int64_t adaptiveUs = 300;
  const std::int64_t marginUs = g_idleMarginOverrideUs >= 0 ? g_idleMarginOverrideUs : adaptiveUs;
  LARGE_INTEGER a;
  QueryPerformanceCounter(&a);
  const std::int64_t us = idle::WaitMicros(deadline - a.QuadPart, g_qpf.QuadPart, marginUs);
  if (us > 0) {
    LARGE_INTEGER due;
    due.QuadPart = -us * 10;  // (relative, 100 ns units)
    if (SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE)) WaitForSingleObject(timer, 100);
    LARGE_INTEGER w;
    QueryPerformanceCounter(&w);
    const double lateUs = static_cast<double>(w.QuadPart - (a.QuadPart + us * g_qpf.QuadPart / 1000000)) * 1e6 / static_cast<double>(g_qpf.QuadPart);
    lateRing[latePos] = static_cast<float>(std::max(lateUs, 0.0));
    latePos = (latePos + 1) % 64;
    if (lateN < 64) ++lateN;
    if (++lateSince >= 8) {
      lateSince = 0;
      adaptiveUs = pacing::AdaptiveMarginUs(lateRing, lateN);
    }
  }
  LARGE_INTEGER b;
  QueryPerformanceCounter(&b);
  while (b.QuadPart < deadline) {  // the last margin: spin to the deadline
    _mm_pause();
    QueryPerformanceCounter(&b);
  }
  if (us <= 0) return;
  g_idleTicks += static_cast<std::uint64_t>(b.QuadPart - a.QuadPart);
  ++g_spinSleeps;
  g_spinSleepTicks += static_cast<std::uint64_t>(b.QuadPart - a.QuadPart);
}
std::uint64_t g_codeTicks = 0, g_vu1Ticks = 0;  // time in translated EE code (everything it starts included), in VU1 microprograms
                                                // (CPU cycles, __rdtsc: a QueryPerformanceCounter per entry cost ~2 ms per refresh)

// ---- stutter recorder: stutter.log next to the game (always on; a line per second and one per long stall) -----------------
// Each refresh the game either finished a frame (a flip) or not. A stall is 3 or more refreshes without one (50 ms and up
// at 60 fps: what a frame-time graph shows as a spike). The lines say where the game's thread spent the time (its code,
// VU1 microprograms, waiting for the GS thread) and what the GS thread did (set-up, texture decodes, transfers), so a
// spike seen in an overlay can be matched to its cause afterwards.
FILE* g_stutter = nullptr;
// ---- frame-time phases (instrumentation only): Boot / Menu / PreRace / RaceStart / MidRace (pacing::Classify) ------------------
// The pad poll stores the pad context (ctl::PadContext) here; StutterTick derives the phase from it. Per phase the frame and Present
// times are kept in memory (capped) and summarised as a stutter.log line on each phase change and at exit. HP2_FRAMETIMES=1 also
// writes every frame to <data root>\frametimes.csv (HP2_FRAMETIMES=<path> keeps the old meaning: that file).
std::atomic<int> g_phaseCtx{ctl::kMovie};  // (no pad poll yet: matches no phase rule, so Boot)
struct PhaseStats {
  std::vector<float> frame, present;
  std::uint64_t ticksLost = 0, stateCreates = 0;
};
PhaseStats g_phaseStats[5];
int g_phase = -1;
FILE* g_frameCsv = nullptr;
constexpr std::size_t kPhaseSampleCap = 200000;
const char* const kPhaseNames[5] = {"Boot", "Menu", "PreRace", "RaceStart", "MidRace"};
void PhaseLine(int idx) {
  if (!g_stutter || idx < 0) return;
  PhaseStats& ps = g_phaseStats[idx];
  const std::size_t n = ps.frame.size();
  const pacing::Pct f = pacing::Percentiles(ps.frame), p = pacing::Percentiles(ps.present);
  fprintf(g_stutter, "%8.2fs PHASE %s n=%zu frame_ms p50 %.2f p95 %.2f p99 %.2f max %.2f | present_ms p50 %.2f p95 %.2f p99 %.2f max %.2f | ticksLost %llu stateCreates %llu\n",
          static_cast<double>(g_vblanks) * 1001.0 / 60000.0, kPhaseNames[idx], n, f.p50, f.p95, f.p99, f.max, p.p50, p.p95, p.p99, p.max,
          static_cast<unsigned long long>(ps.ticksLost), static_cast<unsigned long long>(ps.stateCreates));
  fflush(g_stutter);
}
#ifdef HP2_AUTOPILOT
// Test builds (report 53): one thread that looks at the GS thread's step mark every 10 ms (stall_watch.h) and queues a line per
// stall; the game's thread writes the lines. It asks only about this process and its own threads.
class GsWatcher {
 public:
  void Start() {
    if (stall::g_on && !thread_.joinable()) thread_ = std::jthread([this](std::stop_token quit) { Run(quit); });
  }
  void Stop() {
    if (!thread_.joinable()) return;
    thread_.request_stop();
    thread_.join();
  }
  std::vector<std::string> Take() {
    const std::lock_guard<std::mutex> lock(mutex_);
    return std::exchange(lines_, {});
  }

 private:
  void Run(std::stop_token quit) {
    static const wchar_t* const kNames[stall::kThreadCount] = {L"game", L"gs", L"window"};
    stall::Watch watch;
    LARGE_INTEGER qpf = {}, qpc0 = {};
    QueryPerformanceFrequency(&qpf);
    QueryPerformanceCounter(&qpc0);
    const std::uint64_t tsc0 = __rdtsc();
    int lines = 0;
    struct Waiting {  // a line waits kNearEventMs after its hold, for an outside event that only shows afterwards
      std::int64_t fromMs, toMs;
      std::string text;
    };
    std::vector<Waiting> waiting;
    const auto release = [&](bool all) {
      while (!waiting.empty() && (all || stall::NowMs() - waiting.front().toMs >= stall::kNearEventMs)) {
        const Waiting& w = waiting.front();
        std::string line = w.text + stall::g_events.Near(w.fromMs, w.toMs);
        {
          const std::lock_guard<std::mutex> lock(mutex_);
          lines_.push_back(std::move(line));
        }
        waiting.erase(waiting.begin());
      }
    };
    while (!quit.stop_requested() && lines < 500) {
      Sleep(static_cast<DWORD>(stall::kWatchPeriodMs));
      release(false);
      stall::Sample s;
      s.mark = stall::g_mark.load(std::memory_order_relaxed);
      if (!stall::MarkMoves(s.mark)) continue;  // (no GS thread has begun)
      LARGE_INTEGER qpc = {};
      QueryPerformanceCounter(&qpc);
      s.ms = static_cast<double>(qpc.QuadPart - qpc0.QuadPart) * 1000.0 / static_cast<double>(qpf.QuadPart);
      for (std::size_t i = 0; i < stall::kThreadCount; ++i) s.cpu[i] = hw::ThreadCycles(kNames[i]);
      PROCESS_MEMORY_COUNTERS memory = {};
      if (GetProcessMemoryInfo(GetCurrentProcess(), &memory, sizeof memory)) s.faults = memory.PageFaultCount;
      s.game = stall::RingOf(stall::Thread::Game).Opened().site;
      s.window = stall::RingOf(stall::Thread::Window).Opened().site;
      stall::Held held;
      const std::uint64_t tsc = __rdtsc();
      if (!watch.Wake(s, &held) || tsc <= tsc0) continue;
      ++lines;
      SYSTEMTIME st;
      GetLocalTime(&st);
      char clock[32];
      snprintf(clock, sizeof clock, " (ended %02u:%02u:%02u.%03u)", st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);
      const std::int64_t endMs = stall::NowMs();
      waiting.push_back({endMs - static_cast<std::int64_t>(held.ms), endMs, stall::Describe(held, s.ms / static_cast<double>(tsc - tsc0)) + clock});
    }
    release(true);
  }
  std::mutex mutex_;
  std::vector<std::string> lines_;
  std::jthread thread_;  // (last: stopped and joined before what it uses goes)
};
GsWatcher g_gsWatcher;
#endif
void WriteWatcherLines() {
#ifdef HP2_AUTOPILOT
  if (!g_stutter) return;
  for (const std::string& line : g_gsWatcher.Take())
    fprintf(g_stutter, "%8.2fs %s\n", static_cast<double>(g_vblanks) * 1001.0 / 60000.0, line.c_str());
#endif
}
void FrameStatsFinish() {  // at exit
#ifdef HP2_AUTOPILOT
  g_gsWatcher.Stop();
#endif
  WriteWatcherLines();
  PhaseLine(g_phase);
  if (g_frameCsv) {
    fclose(g_frameCsv);
    g_frameCsv = nullptr;
  }
  if (g_stutter) fflush(g_stutter);
}
void ResolutionGuard(dynres::Second sec);
// A frame of more than stall::kSlowFrameMs: which wait held each thread between the two flips (stall_record.h). Called at every flip,
// for the threads' CPU time since the last one. The clock time is there to compare pauses of different runs with each other.
void StallRecordTick(std::uint64_t fromTsc, std::uint64_t toTsc, double frameMs) {
  constexpr std::size_t kThreads = static_cast<std::size_t>(stall::Thread::Count);
  static std::uint64_t cpuBefore[kThreads] = {}, readsBefore = 0, readCyclesBefore = 0, depthsBefore = 0, depthCyclesBefore = 0;
  static int lines = 0;
  static const wchar_t* const kNames[kThreads] = {L"game", L"gs", L"window"};
  std::uint64_t cpu[kThreads];
  for (std::size_t i = 0; i < kThreads; ++i) cpu[i] = hw::ThreadCycles(kNames[i]);
  const std::uint64_t reads = perf::Get(perf::g.colorMaps), readCycles = perf::Get(perf::g.colorMapCycles),
                      depths = perf::Get(perf::g.depthBlocks), depthCycles = perf::Get(perf::g.depthBlock);
  if (fromTsc && toTsc > fromTsc && frameMs > stall::kSlowFrameMs && lines < 2000) {
    ++lines;
    const double msPerCycle = frameMs / static_cast<double>(toTsc - fromTsc);
    SYSTEMTIME st;
    GetLocalTime(&st);
    fprintf(g_stutter, "%8.2fs SLOWFRAME %.1f ms at %02u:%02u:%02u.%03u, read-backs waited for: colour %llu (%.1f ms), depth %llu (%.1f ms)",
            static_cast<double>(g_vblanks) * 1001.0 / 60000.0, frameMs, st.wHour, st.wMinute, st.wSecond, st.wMilliseconds,
            static_cast<unsigned long long>(reads - readsBefore), static_cast<double>(readCycles - readCyclesBefore) * msPerCycle,
            static_cast<unsigned long long>(depths - depthsBefore), static_cast<double>(depthCycles - depthCyclesBefore) * msPerCycle);
    for (std::size_t i = 0; i < kThreads; ++i) {
      bool lost = false;
      const std::vector<stall::Hold> holds = stall::g_rings[i].Overlapping(fromTsc, toTsc, &lost);
      fprintf(g_stutter, " | %s",
              stall::Describe(static_cast<stall::Thread>(i), holds, msPerCycle, static_cast<double>(cpu[i] - cpuBefore[i]) * msPerCycle, lost).c_str());
    }
    fprintf(g_stutter, "\n");
  }
  std::copy(cpu, cpu + kThreads, cpuBefore);
  readsBefore = reads;
  readCyclesBefore = readCycles;
  depthsBefore = depths;
  depthCyclesBefore = depthCycles;
}
void StutterTick() {
  if (!g_stutter) return;
  struct Snap {
    std::uint64_t qpc, tsc, code, vu1, wait, draw, tex, xfer, decodes, flips;
    std::uint64_t busy, lockWait, presLock, swapP, uploads, packUp, clutCalls, clutSkips, xferBytes, fbCycles, fbCount, depthBlk, starve, disc, gpuUs, gpuN, passUs, passN;
  };
  static Snap ring[16] = {};
  static std::uint64_t lastFlipVblank = 0, secondStart = 0, drops = 0, maxGap = 0;
  static Snap second = {};
  const gs::Stats& st = gs::GetStats();
  LARGE_INTEGER q;
  QueryPerformanceCounter(&q);
  const Snap now = {static_cast<std::uint64_t>(q.QuadPart), __rdtsc(), g_codeTicks, g_vu1Ticks, gs::GameWaitCycles(), st.drawTicks,
                    st.textureTicks, st.transferTicks, st.textureDecodes, st.flips,
                    perf::Get(perf::g.gsBusy), perf::Get(perf::g.lockWait), perf::Get(perf::g.presenterLock), perf::Get(perf::g.swapPresent),
                    perf::Get(perf::g.gpuUploads), perf::Get(perf::g.packUploads), perf::Get(perf::g.clutCalls), perf::Get(perf::g.clutSkips),
                    st.transferBytes, perf::Get(perf::g.flushFallback), perf::Get(perf::g.flushFallbacks), perf::Get(perf::g.depthBlock),
                    perf::Get(perf::g.audioStarve), perf::Get(perf::g.discBlocked), perf::Get(perf::g.gpuMicros), perf::Get(perf::g.gpuFrames),
                    perf::Get(perf::g.presentGpuMicros), perf::Get(perf::g.presentGpuFrames)};
  ring[g_vblanks % 16] = now;
  static LARGE_INTEGER qpf = {};
  if (!qpf.QuadPart) QueryPerformanceFrequency(&qpf);
  const auto report = [&](const Snap& a, const Snap& b, double per) {  // ms per refresh between two snapshots
    const double secs = static_cast<double>(b.qpc - a.qpc) / static_cast<double>(qpf.QuadPart);
    const double msPerCycle = b.tsc > a.tsc ? secs * 1000.0 / static_cast<double>(b.tsc - a.tsc) : 0.0;
    const double msPerTick = 1000.0 / static_cast<double>(qpf.QuadPart);
    char text[768];
    // (snprintf honours the C locale unless the program sets one: decimals stay '.')
    const auto cyc = [&](std::uint64_t d) { return static_cast<double>(d) * msPerCycle / per; };  // ms per refresh
    const auto cnt = [&](std::uint64_t d) { return static_cast<double>(d) / per; };
    const double wall = static_cast<double>(b.tsc - a.tsc);
    snprintf(text, sizeof text,
             "game code %.1f, VU1 %.1f, waiting for GS %.1f | GS set-up %.1f, textures %.1f (%llu decodes), transfers %.1f ms"
             " | GS busy %.0f%%, lock wait %.2f, presenter lock %.2f (swap %.2f), GPU frame %.2f ms, present pass %.2f ms; uploads %.1f (pack %.1f), palettes %.1f (%.1f skipped),"
             " transfer %.0f KB; flush fallback %.2f ms (%.2f), depth block %.2f ms, audio starved %llu, disc %.2f ms",
             cyc(b.code - a.code), cyc(b.vu1 - a.vu1), cyc(b.wait - a.wait), static_cast<double>(b.draw - a.draw) * msPerTick / per,
             static_cast<double>(b.tex - a.tex) * msPerTick / per, static_cast<unsigned long long>(b.decodes - a.decodes),
             static_cast<double>(b.xfer - a.xfer) * msPerTick / per, wall > 0 ? 100.0 * static_cast<double>(b.busy - a.busy) / wall : 0.0,
             cyc(b.lockWait - a.lockWait), cyc(b.presLock - a.presLock), cyc(b.swapP - a.swapP),
             b.gpuN > a.gpuN ? static_cast<double>(b.gpuUs - a.gpuUs) / 1000.0 / static_cast<double>(b.gpuN - a.gpuN) : 0.0,
             b.passN > a.passN ? static_cast<double>(b.passUs - a.passUs) / 1000.0 / static_cast<double>(b.passN - a.passN) : 0.0,
             cnt(b.uploads - a.uploads), cnt(b.packUp - a.packUp), cnt(b.clutCalls - a.clutCalls), cnt(b.clutSkips - a.clutSkips),
             cnt(b.xferBytes - a.xferBytes) / 1024.0, cyc(b.fbCycles - a.fbCycles), cnt(b.fbCount - a.fbCount), cyc(b.depthBlk - a.depthBlk),
             static_cast<unsigned long long>(b.starve - a.starve), cyc(b.disc - a.disc));
    std::string result(text);
    if (const std::uint64_t checks = perf::Get(perf::g.verifyChecks)) {  // HP2_VERIFY_CACHES=1 (totals so far)
      snprintf(text, sizeof text, " | cache checks %llu, mismatches %llu, texture cache hits %llu, misses %llu, block rows %llu",
               static_cast<unsigned long long>(checks), static_cast<unsigned long long>(perf::Get(perf::g.verifyMismatches)),
               static_cast<unsigned long long>(perf::Get(perf::g.texCacheHits)), static_cast<unsigned long long>(perf::Get(perf::g.texCacheMisses)),
               static_cast<unsigned long long>(perf::Get(perf::g.blockRows)));
      result += text;
    }
    if (const std::uint64_t reads = perf::Get(perf::g.colorReadbacks)) {  // colour read-backs of GPU targets (totals so far)
      snprintf(text, sizeof text, " | colour readbacks %llu, %.1f ms",
               static_cast<unsigned long long>(reads), static_cast<double>(perf::Get(perf::g.colorReadNs)) / 1e6);
      result += text;
    }
    if (const std::uint64_t busted = perf::Get(perf::g.bustedNs)) {  // HP2_BUSTED_LOG diagnostics only
      snprintf(text, sizeof text, " | busted diag %.1f ms", static_cast<double>(busted) / 1e6);
      result += text;
    }
    if (const std::uint64_t stores = perf::Get(perf::g.colorStores) +perf::Get(perf::g.colorStoreSkips)) {  // StoreTargetColor (totals so far)
      snprintf(text, sizeof text, " | colour stores %llu (%.1f ms), skipped %llu", static_cast<unsigned long long>(perf::Get(perf::g.colorStores)),
               static_cast<double>(perf::Get(perf::g.colorStoreNs)) / 1e6, static_cast<unsigned long long>(stores - perf::Get(perf::g.colorStores)));
      result += text;
    }
    return result;
  };
  if (!secondStart) {
    secondStart = g_vblanks;
    second = now;
    lastFlipVblank = g_vblanks;
    fprintf(g_stutter, "nfshp2 " HP2_VERSION " stutter log: one line per second (times per refresh), STALL = >=25 ms real without a new frame; LONGSTALL = >=250 ms; GS set-up timed per %s\n",
            primfast::g_on ? "vertex packet (register decode included)" : "vertex");
    hw::ThreadCpuReport();  // (the baseline of the per-thread CPU time)
  }
  const Snap& prev = ring[(g_vblanks + 15) % 16];
  if (now.flips != prev.flips) {
    {  // per finished frame: phase, frame / Present times, optional CSV row (HP2_FRAMETIMES)
      static bool menuSeen = false, raceStarted = false, csvInit = false;
      static std::uint64_t raceStartVbl = 0, lastQpc = 0, lastTsc = 0, lastSwap = 0, lastStates = 0, firstQpc = 0, ringTail = 0;
      static double driftBase = 0.0;
      const int ctx = g_phaseCtx.load(std::memory_order_relaxed);
      if (ctx == ctl::kFrontendMenu || ctx == ctl::kCarSelect) {
        menuSeen = true;
        raceStarted = false;
      } else if (ctx == ctl::kRace && !raceStarted) {
        raceStarted = true;
        raceStartVbl = g_vblanks;
      }
      const bool inRace = raceStarted || (ctx == ctl::kPreRace && menuSeen);
      const double secsInRace = raceStarted ? static_cast<double>(g_vblanks - raceStartVbl) * 1001.0 / 60000.0 : -1.0;
      const int phase = static_cast<int>(pacing::Classify(menuSeen, inRace, secsInRace));
      if (!firstQpc) firstQpc = now.qpc;
      const double wallS = static_cast<double>(now.qpc - firstQpc) / static_cast<double>(qpf.QuadPart);
      const double gameS = static_cast<double>(g_vblanks) * 1001.0 / 60000.0;
      if (phase != g_phase) {
        PhaseLine(g_phase);
        if (phase == static_cast<int>(pacing::Phase::RaceStart)) driftBase = wallS - gameS;
        g_phase = phase;
        perf::phase.store(phase, std::memory_order_relaxed);
      }
      if (!csvInit) {
        csvInit = true;
        if (const char* e = std::getenv("HP2_FRAMETIMES"); e && *e) {
          const std::filesystem::path path = std::strcmp(e, "1") == 0 ? userdata::Root() / L"frametimes.csv" : std::filesystem::path(e);
          g_frameCsv = _wfopen(path.c_str(), L"w");
          if (g_frameCsv) {
            setvbuf(g_frameCsv, nullptr, _IOFBF, 1 << 16);
            fprintf(g_frameCsv, "vblank,wall_s,game_s,drift_ms,phase,frame_ms,present_ms,ticks_lost,state_creates,hd_upload_ms,swap_ms,swaps\n");
          }
        }
      }
      const std::uint64_t states = perf::Get(perf::g.stateCreates), swap = perf::Get(perf::g.swapPresent);
      if (lastQpc) {
        const double secsQ = static_cast<double>(now.qpc - lastQpc) / static_cast<double>(qpf.QuadPart);
        const double frameMs = secsQ * 1000.0;
        double presentMs = 0.0;  // Present time of the calls since the previous frame
        const std::uint64_t head = perf::presentRing.head.load(std::memory_order_acquire);
        if (head - ringTail > 256) ringTail = head - 256;
        for (; ringTail < head; ++ringTail)
          presentMs += static_cast<double>(perf::presentRing.qpc[ringTail & 255].load(std::memory_order_relaxed)) * 1000.0 / static_cast<double>(qpf.QuadPart);
        const std::uint64_t stateD = states - lastStates;
        const std::uint64_t gapV = g_vblanks - lastFlipVblank;
        static std::uint64_t lastLostTotal = 0;
        const std::uint64_t lost = g_ticksLostTotal - lastLostTotal;  // ticks skipped by pacing::NextDeadline resyncs since the previous frame
        lastLostTotal = g_ticksLostTotal;
        (void)gapV;
        const double swapMs = now.tsc > lastTsc ? static_cast<double>(swap - lastSwap) * secsQ * 1000.0 / static_cast<double>(now.tsc - lastTsc) : 0.0;
        if (stall::g_on) StallRecordTick(lastTsc, now.tsc, frameMs);
        PhaseStats& ps = g_phaseStats[phase];
        if (ps.frame.size() < kPhaseSampleCap) {
          ps.frame.push_back(static_cast<float>(frameMs));
          ps.present.push_back(static_cast<float>(presentMs));
        }
        static std::uint64_t lastHdNs = 0;
        const std::uint64_t hdNs = perf::Get(perf::g.hdUploadNs);
        const double hdUploadMs = static_cast<double>(hdNs - lastHdNs) / 1e6;
        lastHdNs = hdNs;
        ps.ticksLost += lost;
        ps.stateCreates += stateD;
        if (g_frameCsv)
          fprintf(g_frameCsv, "%llu,%.4f,%.4f,%.3f,%s,%.3f,%.3f,%llu,%llu,%.3f,%.3f,%llu\n", static_cast<unsigned long long>(g_vblanks), wallS, gameS,
                  (wallS - gameS - driftBase) * 1000.0, kPhaseNames[phase], frameMs, presentMs, static_cast<unsigned long long>(lost),
                  static_cast<unsigned long long>(stateD), hdUploadMs, swapMs,
                  static_cast<unsigned long long>(perf::swaps.head.load(std::memory_order_relaxed)));  // swaps: cumulative real Present calls
      }
      lastQpc = now.qpc;
      lastTsc = now.tsc;
      lastSwap = swap;
      lastStates = states;
    }
    const std::uint64_t gap = g_vblanks - lastFlipVblank;
    if (gap >= 2) ++drops;
    maxGap = std::max(maxGap, gap);
    {
      constexpr double kStallMs = 25.0, kLongStallMs = 250.0;  // real time without a new frame (game-time vblanks run ahead in boot/loads)
      static std::uint64_t lastFlipQpc = 0;
      const bool inRing = gap < 16;  // the ring only keeps the last 16 snapshots
      const std::uint64_t fromQpc = inRing ? ring[(g_vblanks - gap) % 16].qpc : lastFlipQpc;
      const double realMs = fromQpc && now.qpc > fromQpc ? static_cast<double>(now.qpc - fromQpc) * 1000.0 / static_cast<double>(qpf.QuadPart) : 0.0;
      if (gap >= 3 && realMs >= kStallMs) {
        const std::uint64_t span = std::min<std::uint64_t>(gap, 15);  // oldest ring entry when the gap exceeds the ring
        fprintf(g_stutter, "%8.2fs %s %llu refreshes (%.0f ms) for one frame, per refresh: %s\n", static_cast<double>(g_vblanks) * 1001.0 / 60000.0,
                realMs >= kLongStallMs ? "LONGSTALL" : "STALL", static_cast<unsigned long long>(gap), realMs,
                report(ring[(g_vblanks - span) % 16], now, static_cast<double>(span)).c_str());
      }
      lastFlipQpc = now.qpc;
    }
    lastFlipVblank = g_vblanks;
  }
  if (g_vblanks - secondStart >= 60) {
    stall::Scope recorderHold(stall::Site::GameRecorderFile);
    fprintf(g_stutter, "%8.2fs frames %llu, dropped %llu, longest %llu refreshes | %s\n", static_cast<double>(g_vblanks) * 1001.0 / 60000.0,
            static_cast<unsigned long long>(now.flips - second.flips), static_cast<unsigned long long>(drops),
            static_cast<unsigned long long>(maxGap), report(second, now, static_cast<double>(g_vblanks - secondStart)).c_str());
    {  // L12: the dynamic resolution guard's second
      const double per = static_cast<double>(g_vblanks - secondStart);
      const double wall = static_cast<double>(now.tsc - second.tsc);
      const double msPerCycle = wall > 0 ? static_cast<double>(now.qpc - second.qpc) * 1000.0 / static_cast<double>(qpf.QuadPart) / wall : 0.0;
      dynres::Second sec;
      sec.frames = static_cast<double>(now.flips - second.flips) * 60.0 / per;
      sec.gsBusy = wall > 0 ? 100.0 * static_cast<double>(now.busy - second.busy) / wall : 0.0;
      sec.gpuFrameMs = now.gpuN > second.gpuN ? static_cast<double>(now.gpuUs - second.gpuUs) / 1000.0 / static_cast<double>(now.gpuN - second.gpuN) : 0.0;
      sec.swapMs = static_cast<double>(now.swapP - second.swapP) * msPerCycle / per;
      ResolutionGuard(sec);
    }
    fprintf(g_stutter, "%8s CPU per thread (%% of one core): %s\n", "", hw::ThreadCpuReport().c_str());
    if (const std::string vram = gpu::VideoMemoryText(); !vram.empty()) fprintf(g_stutter, "%8s %s\n", "", vram.c_str());
    WriteWatcherLines();
    if (stall::g_on) {  // colour read-backs the GS thread waited for in this second (the totals above also count the copy out)
      static std::uint64_t maps = 0, cycles = 0;
      const std::uint64_t mapsNow = perf::Get(perf::g.colorMaps), cyclesNow = perf::Get(perf::g.colorMapCycles);
      if (mapsNow != maps && now.tsc > second.tsc) {
        const double msPerCycle = static_cast<double>(now.qpc - second.qpc) * 1000.0 / static_cast<double>(qpf.QuadPart) / static_cast<double>(now.tsc - second.tsc);
        fprintf(g_stutter, "%8s colour read-backs waited for: %llu, %.2f ms, longest %.2f ms\n", "", static_cast<unsigned long long>(mapsNow - maps),
                static_cast<double>(cyclesNow - cycles) * msPerCycle,
                static_cast<double>(perf::g.colorMapLongest.exchange(0, std::memory_order_relaxed)) * msPerCycle);
      }
      maps = mapsNow;
      cycles = cyclesNow;
    }
    fflush(g_stutter);
    recorderHold.Stop();
    secondStart = g_vblanks;
    second = now;
    drops = maxGap = 0;
  }
}
bool g_dynresNewRace = false;  // a race started: ResolutionGuard forgets the last one's relapses
// Tests (HP2_TURBO=n or max): refreshes n times faster than real time, or as soon as every game thread waits. The game's
// logic follows the refresh count, so a scripted run (HP2_PRESS, --until) gives the same result in less time. Silent.
double g_turbo = 1.0;
void StartPendingMenuMusic();  // streamer: starts the menu music whose command 01 arrived while audio was off (turbo)
bool g_turboMax = false;
std::uint64_t g_untilVblank = 0;  // --until <game seconds>: stop at this refresh
// L12 (perf round 3): once per second from the stutter recorder; dynres::Guard decides, the GS thread steps down at its next frame.
// Only in real time, with the GPU renderer above 1x, the setting on (auto_resolution, HP2_DYNRES) and the settings menu closed.
void ResolutionGuard(dynres::Second sec) {
  static dynres::Guard guard = [] {
    dynres::Guard g;
    const char* e = std::getenv("HP2_DYNRES_FAST");  // 0: only the 8-of-10-seconds window (the severe-stall rule off)
    g.fast = !(e && std::atoi(e) == 0);
    return g;
  }();
  const int scale = gs::DrawScale();
  {  // the launcher reads these ([status] in hp2native.ini): the scale a race really drew at, replacements dropped for the budget; written when they change
    static int lastScale = -1;
    static long long lastEvicted = -1;
    const long long evicted = static_cast<long long>(gpu::HdEvicted());
    const stall::Scope hold(stall::Site::GameIniFile);
    static const std::wstring ini = ui::IniPath();
    if (scale > 0 && scale != lastScale) {
      WritePrivateProfileStringW(L"status", L"draw_scale", std::to_wstring(scale).c_str(), ini.c_str());
      lastScale = scale;
    }
    if (evicted != lastEvicted && scale > 0) {
      WritePrivateProfileStringW(L"status", L"hd_evicted", std::to_wstring(evicted).c_str(), ini.c_str());
      lastEvicted = evicted;
    }
  }
  if (std::exchange(g_dynresNewRace, false)) guard.NewRace();
  sec.targetFps = gs::FrameRate60() ? 60.0 : 30.0;
  {  // tests: HP2_DYNRES_FORCE_SLOW=<from>-<to> (game seconds) reports those seconds as slow and render-bound (step down), then the real ones follow
    static const char* force = std::getenv("HP2_DYNRES_FORCE_SLOW");
    double from = 0, to = 0;
    const double now = static_cast<double>(g_vblanks) * 1001.0 / 60000.0;
    if (force && std::sscanf(force, "%lf-%lf", &from, &to) == 2 && now >= from && now < to) {
      sec.frames = sec.targetFps * 0.5;
      sec.gsBusy = 99.0;
    }
  }
  sec.eligible = gs::AutoResolution() && scale >= 1 && g_turbo == 1.0 && !g_turboMax && !gs::OverlayVisible();
  sec.canStepDown = scale > 1;
  if (!guard.Tick(sec)) {
    if (guard.TickUp(sec)) {
      gs::RequestResolutionStepUp();
      Log("Auto resolution: %d s at >= 98%% of %.0f fps with the renderer below %.0f%%: %dx -> next higher scale (up to the chosen one)", guard.UpHold(),
          sec.targetFps, dynres::Guard::kUpBusy, scale);
      if (g_stutter) fprintf(g_stutter, "%8.2fs auto resolution: step up from %dx\n", static_cast<double>(g_vblanks) * 1001.0 / 60000.0, scale);
    }
    return;
  }
  gs::RequestResolutionStepDown();
  static int fastSeen = 0;
  const bool fastStep = guard.FastSteps() != fastSeen;
  fastSeen = guard.FastSteps();
  if (fastStep)
    Log("Auto resolution: %d of the last %d seconds below %.0f fps with the renderer saturated (severe stalls): %dx -> next lower scale",
        dynres::Guard::kFastBad, dynres::Guard::kFastWindow, sec.targetFps * 0.75, scale);
  else
    Log("Auto resolution: %d of the last %d seconds below %.0f fps with the renderer saturated: %dx -> next lower scale", dynres::Guard::kBad,
        dynres::Guard::kWindow, sec.targetFps * 0.9, scale);
  if (g_stutter)
    fprintf(g_stutter, "%8.2fs auto resolution: step down from %dx%s\n", static_cast<double>(g_vblanks) * 1001.0 / 60000.0, scale,
            fastStep ? " (severe stalls)" : "");
}
std::uint64_t g_turboUntil = 0;   // HP2_TURBO_UNTIL=<game seconds>: back to real time there (menus animate on real-time timers)
std::uint32_t g_lastEntry = 0, g_sinceCheck = 0;
bool g_stop = false;
std::string g_stopReason;
bool g_menuMusic = false;        // the menus' music has started (stream 0 on voice 2E): the title has been passed
// Tests: with HP2_FAST_BOOT every scripted time (HP2_PRESS, HP2_DUMP_AT, HP2_SHOT_AT, --until) counts from the main menu.
const bool g_fastBoot = std::getenv("HP2_FAST_BOOT") != nullptr;
std::uint64_t g_timeBase = 0;    // refresh of the main menu's arrival (fast boot), else 0
bool ScriptTime(std::uint64_t& t) {  // refreshes since the script's origin; false while a fast boot is still on its way
  if (g_fastBoot && !g_timeBase) return false;
  t = g_vblanks - g_timeBase;
  return true;
}
bool g_calibrateScreen = false;  // the graphics settings were opened from the game's calibration screen (confirm it on close)

std::uint64_t& G(NativeState& s, int r) { return s.gpr[r][0]; }
std::uint32_t A(NativeState& s, int n) { return static_cast<std::uint32_t>(s.gpr[4 + n][0]); }  // a0..a3, t0..t3
void Ret(NativeState& s, std::int32_t v) { s.gpr[2][0] = static_cast<std::uint64_t>(static_cast<std::int64_t>(v)); }

void Stop(const char* format, ...) {
  char text[1024];
  va_list args;
  va_start(args, format);
  vsnprintf(text, sizeof text, format, args);
  va_end(args);
  if (!g_stop) g_stopReason = text;
  g_stop = true;
}

// R4: a lost D3D11 device (driver stopped or reset) leaves a frozen picture, and the runtime cannot rebuild it: the run ends with
// the reason in the log, and a message once the window is gone. HP2_DEVICE_LOST_AT=<game s> acts as if it happened (tests).
bool g_deviceLostStop = false;
void CheckDeviceLost() {
  static const double fakeAt = [] { const char* e = std::getenv("HP2_DEVICE_LOST_AT"); return e ? atof(e) : 0.0; }();
  const bool fake = fakeAt > 0 && static_cast<double>(g_vblanks) * 1001.0 / 60000.0 >= fakeAt;
  if (g_deviceLostStop || !(present::DeviceLost() || fake)) return;
  g_deviceLostStop = true;
  const std::string vram = gpu::VideoMemoryText();
  Log("gpu: the graphics device was lost%s at refresh %llu, draw scale %dx. %s", fake ? " (simulated, HP2_DEVICE_LOST_AT)" : "",
      static_cast<unsigned long long>(g_vblanks), gs::DrawScale(), vram.c_str());
  Stop("the graphics device was lost (the driver stopped or was reset)");
}

// ---- DMA ---------------------------------------------------------------------------------
// Transfers complete at once. The data is walked, so that what the game waits for happens: for VIF1 the
// command stream is parsed (interrupt bit -> INTC VIF1 interrupt). Graphics and VU1 programs come later.
void RaiseGsInterrupt();  // INTC cause 0 (GS), used by GS SIGNAL/FINISH
std::uint32_t g_intcPending = 0;  // INTC causes raised, waiting for the scheduler to deliver them
std::uint32_t g_vifCycle = 0x0101;  // CL | WL << 8 (STCYCL)
std::uint64_t g_vifCodes = 0, g_vifInterrupts = 0, g_vifStarts = 0;
std::uint64_t g_vifUnpacks = 0, g_vifUnmaskedWithMask = 0;  // K2: UNPACKs that did not ask for the mask while STMASK was set
std::uint32_t g_vifMark = 0;
std::uint8_t g_vu1Micro[0x4000], g_vu1Data[0x4000], g_vu0Micro[0x1000], g_vu0Data[0x1000];  // vector unit memories

// The CPU sees the vector units' memories at 11000000 (VU0 code), 11004000 (VU0 data), 11008000 (VU1 code), 1100C000 (VU1 data).
std::uint8_t* VuMemory(std::uint32_t a) {
  if (a < 0x11000000 || a >= 0x11010000) return nullptr;
  if (a >= 0x1100C000) return g_vu1Data + (a - 0x1100C000);
  if (a >= 0x11008000) return g_vu1Micro + (a - 0x11008000);
  if (a >= 0x11005000 || (a >= 0x11001000 && a < 0x11004000)) return nullptr;
  return a >= 0x11004000 ? g_vu0Data + (a - 0x11004000) : g_vu0Micro + (a - 0x11000000);
}

// ---- GIF / GS register stream (the renderer comes later; for now the packets are decoded and counted) ----
std::uint64_t g_gsReg[0x80] = {};        // last value written to each GS register
std::uint64_t g_gsRegCount[0x80] = {};   // writes per register
std::uint64_t g_gifTags = 0, g_gifImageBytes = 0, g_gsVertices = 0, g_gsKicks = 0, g_gsPrims = 0;
struct GifStream {  // streaming decoder: packets may continue across calls
  std::uint32_t nloop = 0, nreg = 0, flg = 0, index = 0;
  std::uint64_t regs = 0;
  bool eop = true;
  std::uint64_t imageLeft = 0;
} g_gif[3];  // path 1 (VU1 XGKICK), path 2 (VIF1 DIRECT), path 3 (DMA channel 2)

void GsRegWrite(std::uint32_t reg, std::uint64_t value) {
  reg &= 0x7F;
  gs::RegWrite(reg, value);
  g_gsReg[reg] = value;
  ++g_gsRegCount[reg];
  if (reg == 0x00) ++g_gsPrims;                                     // PRIM
  if (reg == 0x04 || reg == 0x05) { ++g_gsVertices; ++g_gsKicks; }  // XYZF2, XYZ2 (drawing kicks)
  if (reg == 0x0C || reg == 0x0D) ++g_gsVertices;                   // XYZF3, XYZ3 (no kick)
}

void GifFeed(int path, const std::uint8_t* d, std::size_t bytes) {
  GifStream& g = g_gif[path];
  for (std::size_t pos = 0; pos + 16 <= bytes; pos += 16) {
    std::uint64_t lo, hi;
    memcpy(&lo, d + pos, 8);
    memcpy(&hi, d + pos + 8, 8);
    if (g.imageLeft) {  // image data: all the quadwords of this call's piece go to the GS in one chunk (one per quadword cost a queue entry each)
      const std::size_t n = static_cast<std::size_t>(std::min<std::uint64_t>(g.imageLeft, (bytes - pos) / 16));
      g.imageLeft -= n;
      g_gifImageBytes += n * 16;
      gs::ImageData(d + pos, n * 16);
      pos += (n - 1) * 16;
      continue;
    }
    if (g.nloop == 0) {  // a new tag
      g.nloop = lo & 0x7FFF;
      g.eop = ((lo >> 15) & 1) != 0;
      g.flg = (lo >> 58) & 3;
      g.nreg = (lo >> 60) & 15;
      if (g.nreg == 0) g.nreg = 16;
      g.regs = hi;
      g.index = 0;
      ++g_gifTags;
      static int shown[3] = {};
      if ((g.flg >= 2 && g.nloop > 2000) || shown[path] < 6) {  // diagnostic: the first tags of each path and every big transfer
        static int big = 0;
        if (shown[path] < 6 || big++ < 12) Log("gif: path %d tag nloop=%u eop=%d flg=%u nreg=%u regs=%016llX", path + 1, g.nloop, g.eop, g.flg, g.nreg, static_cast<unsigned long long>(g.regs));
        ++shown[path];
      }
      if (((lo >> 46) & 1) && g.flg == 0) GsRegWrite(0x00, (lo >> 47) & 0x7FF);  // PRE: the tag's PRIM
      if (g.nloop != 0 && g.flg >= 2) { g.imageLeft = g.nloop; g.nloop = 0; }
      continue;
    }
    const std::uint32_t reg = (g.regs >> (g.index * 4)) & 15;
    if (g.flg == 0) {  // PACKED
      std::uint32_t w[4];
      memcpy(w, d + pos, 16);
      const std::uint64_t xy = (w[0] & 0xFFFFull) | ((w[1] & 0xFFFFull) << 16);
      switch (reg) {
        case 0: GsRegWrite(0x00, lo & 0x7FF); break;
        case 1: {  // PACKED RGBA: the colour only, Q stays (a plain RGBAQ write would set Q = 0 -> 1: the race minimap vanished)
          const std::uint32_t rgba = (w[0] & 0xFFu) | ((w[1] & 0xFFu) << 8) | ((w[2] & 0xFFu) << 16) | ((w[3] & 0xFFu) << 24);
          gs::RgbaPacked(rgba);
          g_gsReg[0x01] = (g_gsReg[0x01] & ~0xFFFFFFFFull) | rgba;
          ++g_gsRegCount[0x01];
          break;
        }
        case 2: GsRegWrite(0x02, lo); gs::StQ(w[0], w[1], w[2]); break;
        case 3: GsRegWrite(0x03, (w[0] & 0x3FFFull) | ((w[1] & 0x3FFFull) << 16)); break;
        case 4: GsRegWrite((w[3] & 0x8000) ? 0x0C : 0x04, xy | (((w[2] >> 4) & 0xFFFFFFull) << 32) | (((w[3] >> 4) & 0xFFull) << 56)); break;
        case 5: GsRegWrite((w[3] & 0x8000) ? 0x0D : 0x05, xy | (static_cast<std::uint64_t>(w[2]) << 32)); break;
        case 6: GsRegWrite(0x06, lo); break;
        case 7: GsRegWrite(0x07, lo); break;
        case 8: GsRegWrite(0x08, lo); break;
        case 9: GsRegWrite(0x09, lo); break;
        case 10: GsRegWrite(0x0A, (static_cast<std::uint64_t>(w[3] >> 4) & 0xFF) << 56); break;
        case 12: GsRegWrite(0x0C, xy | (((w[2] >> 4) & 0xFFFFFFull) << 32) | (((w[3] >> 4) & 0xFFull) << 56)); break;
        case 13: GsRegWrite(0x0D, xy | (static_cast<std::uint64_t>(w[2]) << 32)); break;
        case 14: GsRegWrite(static_cast<std::uint32_t>(hi & 0x7F), lo); break;  // A+D
        default: break;
      }
      if (++g.index == g.nreg) { g.index = 0; --g.nloop; }
    } else {  // REGLIST: two 64-bit values per quadword
      GsRegWrite(reg, lo);
      if (++g.index == g.nreg) { g.index = 0; --g.nloop; }
      if (g.nloop) {
        GsRegWrite((g.regs >> (g.index * 4)) & 15, hi);
        if (++g.index == g.nreg) { g.index = 0; --g.nloop; }
      }
    }
  }
}

// ---- VU1 ---------------------------------------------------------------------------------
NativeState g_vu1;
std::uint32_t g_vifBase = 0, g_vifOfst = 0, g_vifTops = 0, g_vifTop = 0, g_vifItops = 0, g_vifItop = 0, g_vifMode = 0, g_vifDbf = 0;
std::uint32_t g_vifMask = 0, g_vifRow[4] = {}, g_vifCol[4] = {};
std::vector<int> g_vuImageState;  // 0 unknown, 1 microcode memory equals the image, -1 it does not
std::uint64_t g_vuRuns = 0, g_vuCalls = 0, g_vuMissing = 0, g_xgkicks = 0;

std::uint32_t VuPortRead(std::uint8_t*, std::uint32_t address) {
  return address == native_code_layout().addr_top ? g_vifTop : address == native_code_layout().addr_itop ? g_vifItop : 0;
}
// A whole path-1 packet is walked here and handed to the GS thread raw when it holds no IMAGE data and nothing aimed at
// the transfer (0x50-0x53) or event (0x60-0x62) registers, which the game's thread must see itself. false: use GifFeed.
bool VuGifDirect(std::uint32_t a) {
  static std::uint8_t buf[0x4000 + 16];
  std::uint32_t qw = 0, nloop = 0, nreg = 0, index = 0;
  std::uint64_t regs = 0;
  bool eop = false, packed = true;
  std::uint64_t verts = 0, kicks = 0, prims = 0, tags = 0;
  const auto special = [](std::uint32_t r) { return (r >= 0x50 && r <= 0x53) || (r >= 0x60 && r <= 0x62); };
  for (;;) {
    if (qw >= 1024) return false;  // runaway packet
    std::uint64_t lo, hi;
    std::memcpy(&lo, g_vu1Data + a, 8);
    std::memcpy(&hi, g_vu1Data + a + 8, 8);
    a = (a + 16) & 0x3FFF;
    ++qw;
    if (nloop == 0) {
      nloop = static_cast<std::uint32_t>(lo & 0x7FFF);
      eop = ((lo >> 15) & 1) != 0;
      const std::uint32_t flg = static_cast<std::uint32_t>((lo >> 58) & 3);
      if (flg >= 2 && nloop != 0) return false;
      packed = flg == 0;
      nreg = static_cast<std::uint32_t>((lo >> 60) & 15);
      if (nreg == 0) nreg = 16;
      regs = hi;
      index = 0;
      ++tags;
      if (((lo >> 46) & 1) && packed) ++prims;
      if (nloop == 0 && eop) break;
      continue;
    }
    const std::uint32_t reg = static_cast<std::uint32_t>((regs >> (index * 4)) & 15);
    if (packed) {
      if (reg == 14 && special(static_cast<std::uint32_t>(hi & 0x7F))) return false;
      if (reg == 0) ++prims;
      if (reg == 4 || reg == 5) { ++verts; ++kicks; }
      if (reg == 12 || reg == 13) ++verts;
      if (++index == nreg) { index = 0; --nloop; }
    } else {
      if (special(reg)) return false;
      if (++index == nreg) { index = 0; --nloop; }
      if (nloop) {
        if (special(static_cast<std::uint32_t>((regs >> (index * 4)) & 15))) return false;
        if (++index == nreg) { index = 0; --nloop; }
      }
    }
    if (nloop == 0 && eop) break;
  }
  const std::uint32_t start = (a - qw * 16) & 0x3FFF;
  const std::uint8_t* src = g_vu1Data + start;
  if (start + qw * 16 > 0x4000) {  // wraps at 16 KB: gather
    std::memcpy(buf, g_vu1Data + start, 0x4000 - start);
    std::memcpy(buf + (0x4000 - start), g_vu1Data, qw * 16 - (0x4000 - start));
    src = buf;
  }
  gs::GifPacket(src, qw);
  g_gifTags += tags;
  g_gsVertices += verts;
  g_gsKicks += kicks;
  g_gsPrims += prims;
  g_gif[0].nloop = 0;
  g_gif[0].eop = true;
  g_gif[0].imageLeft = 0;
  return true;
}
void VuPortWrite(std::uint8_t*, std::uint32_t address, std::uint32_t value) {
  if (address != native_code_layout().addr_xgkick) return;
  ++g_xgkicks;
  std::uint32_t a = (value & 0x3FF) * 16;  // (the register holds a quadword index) a packet in VU1 data memory, ends at its tag's EOP (wraps at 16 KB)
  static const bool direct = [] { const char* e = std::getenv("HP2_GIF_DIRECT"); return !(e && e[0] == '0'); }();
  if (direct && VuGifDirect(a)) return;
  for (int guard = 0; guard < 4096; ++guard) {
    GifFeed(0, g_vu1Data + a, 16);
    a = (a + 16) & 0x3FFF;
    if (g_gif[0].nloop == 0 && g_gif[0].imageLeft == 0 && g_gif[0].eop) break;
  }
}
struct VuRuntimeTable {
  std::uint32_t (*read)(std::uint8_t*, std::uint32_t);
  void (*write)(std::uint8_t*, std::uint32_t, std::uint32_t);
};
const VuRuntimeTable g_vuRuntime{&VuPortRead, &VuPortWrite};
using VuCodeFn = void (*)(std::uint8_t*, std::uint8_t*, const void*);

VuCodeFn VuCodeAt(std::uint32_t pc) {
  if (!g_table) return nullptr;
  if (g_vuImageState.size() != g_table->vu_image_count) g_vuImageState.assign(g_table->vu_image_count, 0);
  for (std::uint32_t i = 0; i < g_table->vu_image_count; ++i) {
    const Hp2VuImageTable& im = g_table->vu_images[i];
    if (pc < im.address || pc >= im.address + im.word_count * 4) continue;
    if (g_vuImageState[i] == 0) g_vuImageState[i] = memcmp(g_vu1Micro + im.address, im.words, im.word_count * 4) == 0 ? 1 : -1;
    if (g_vuImageState[i] != 1) continue;
    if (std::binary_search(im.block_starts, im.block_starts + im.block_count, pc)) return reinterpret_cast<VuCodeFn>(im.code);
    const Hp2CodeEntry* end = im.entries + im.entry_count;
    const Hp2CodeEntry* it = std::lower_bound(im.entries, end, pc, [](const Hp2CodeEntry& e, std::uint32_t a) { return e.address < a; });
    return it != end && it->address == pc ? reinterpret_cast<VuCodeFn>(it->code) : nullptr;
  }
  return nullptr;
}

void RunVu1(std::uint32_t pc) {
  ++g_vuRuns;
  struct Timer {  // (the GS work its XGKICKs start is included)
    std::uint64_t t0 = __rdtsc();
    ~Timer() { g_vu1Ticks += __rdtsc() - t0; }
  } timer;
  g_vu1.pc = pc & 0x3FFF;
  g_vu1.has_exception = 0;
  for (int guard = 0; guard < 200000; ++guard) {
    g_vu1.cycle_quota = 1 << 20;
    VuCodeFn code = VuCodeAt(g_vu1.pc);
    if (!code) {
      ++g_vuMissing;
      static int shown = 0;
      if (shown++ < 10) Log("vu1: no translated microcode at %04X (microprogram not among the executable's images)", g_vu1.pc);
      break;
    }
    code(reinterpret_cast<std::uint8_t*>(&g_vu1), g_vu1Data, &g_vuRuntime);
    ++g_vuCalls;
    if (g_vu1.has_exception & ~kNativeQuotaDone) break;  // E-bit / D-bit / T-bit: the program ended
    g_vu1.has_exception = 0;
  }
  g_vu1.has_exception = 0;
}

void VifUnpack(std::uint32_t cmd, std::uint32_t num, std::uint32_t imm, const std::vector<std::uint8_t>& d, std::size_t& pos) {
  const std::uint32_t cl = g_vifCycle & 0xFF, wl = (g_vifCycle >> 8) & 0xFF, vn = (cmd >> 2) & 3, vl = cmd & 3;
  const bool usn = (imm & 0x4000) != 0;
  ++g_vifUnpacks;
  g_vifUnmaskedWithMask += !(cmd & 0x10) && g_vifMask != 0;  // (the mask applies to them all the same, below)
  std::uint32_t dest = imm & 0x3FF;
  if (imm & 0x8000) dest += g_vifTops;
  const std::uint32_t total = num ? num : 256;
  const std::uint32_t bits = (vn == 3 && vl == 3) ? 16 : (32u >> vl) * (vn + 1);
  const std::size_t in = pos;
  // fast path, the common case: V4-32 vectors, no mask, no addition mode, every cycle written (CL == WL): plain copies
  if (vn == 3 && vl == 0 && g_vifMode == 0 && (cl == wl || wl == 0) && in + static_cast<std::size_t>(total) * 16 <= d.size()) {
    bool masked = false;
    for (std::uint32_t r = 0; r < (std::min)(total, 4u); ++r) masked |= ((g_vifMask >> (r * 8)) & 0xFF) != 0;
    if (!masked) {
      for (std::uint32_t j = 0; j < total; ++j)
        memcpy(g_vu1Data + ((dest + j) & 0x3FF) * 16, d.data() + in + static_cast<std::size_t>(j) * 16, 16);
      pos += static_cast<std::size_t>(total) * 16;
      return;
    }
  }
  auto fetch = [&](std::uint32_t bitOffset, std::uint32_t width) -> std::uint32_t {  // one element, sign/zero extended
    std::uint32_t v = 0;
    const std::size_t at = in + bitOffset / 8;
    if (at + width / 8 <= d.size()) memcpy(&v, d.data() + at, width / 8);  // (little-endian: the low bytes)
    else
      for (std::uint32_t i = 0; i < width / 8 && at + i < d.size(); ++i) v |= static_cast<std::uint32_t>(d[at + i]) << (8 * i);
    if (!usn && width < 32) v = static_cast<std::uint32_t>(static_cast<std::int32_t>(v << (32 - width)) >> (32 - width));
    return v;
  };
  std::uint32_t consumed = 0;  // input vectors read so far
  const std::uint32_t wlz = wl ? wl : 1;
  for (std::uint32_t j = 0; j < total; ++j) {
    std::uint32_t slot = j;
    bool real = true;
    if (wl > cl) real = (j % wl) < cl;  // fill-write: cycles beyond CL write only mask/row/col values
    else if (cl > wl) slot = (j / wlz) * cl + (j % wlz);
    std::uint32_t e[4] = {0, 0, 0, 0};
    if (real) {
      const std::uint32_t o = consumed * bits;
      if (vn == 3 && vl == 3) {  // V4-5: RGBA5551
        const std::uint32_t p = fetch(o, 16) & 0xFFFF;
        e[0] = (p & 31) << 3; e[1] = ((p >> 5) & 31) << 3; e[2] = ((p >> 10) & 31) << 3; e[3] = ((p >> 15) & 1) << 7;
      } else {
        const std::uint32_t width = 32u >> vl;
        for (std::uint32_t k = 0; k <= vn; ++k) e[k] = fetch(o + k * width, width);
        if (vn == 0) e[1] = e[2] = e[3] = e[0];  // S: replicated
      }
      ++consumed;
    }
    const std::uint32_t addr = ((dest + slot) & 0x3FF) * 16;
    const std::uint32_t mi = (std::min)(j % wlz, 3u);
    for (std::uint32_t k = 0; k < 4; ++k) {
      const std::uint32_t m = (g_vifMask >> ((mi * 4 + k) * 2)) & 3;  // 0 data, 1 row, 2 col, 3 write-protected
      if (m == 3) continue;
      std::uint32_t value = e[k];
      if (m == 1) value = g_vifRow[k];
      else if (m == 2) value = g_vifCol[mi];
      else if (g_vifMode == 1) value += g_vifRow[k];
      else if (g_vifMode == 2) { value += g_vifRow[k]; g_vifRow[k] = value; }
      memcpy(g_vu1Data + addr + k * 4, &value, 4);
    }
  }
  pos += (static_cast<std::size_t>(consumed) * bits + 31) / 32 * 4;
}

// Bytes a VIF command takes in the stream, its code word included. The stream is continuous: a command whose data is
// not all there yet (the DMA packet ended) waits in g_vifCarry for the next transfer.
std::vector<std::uint8_t> g_vifCarry;
std::uint64_t g_vifCarried = 0;
std::size_t VifCommandBytes(std::uint32_t code) {
  const std::uint32_t cmd = (code >> 24) & 0x7F, num = (code >> 16) & 0xFF, imm = code & 0xFFFF;
  if (cmd == 0x20) return 8;                                                   // STMASK
  if (cmd == 0x30 || cmd == 0x31) return 20;                                   // STROW, STCOL
  if (cmd == 0x4A) return 4 + static_cast<std::size_t>(num ? num : 256) * 8;   // MPG
  if (cmd == 0x50 || cmd == 0x51) return 4 + static_cast<std::size_t>(imm ? imm : 0x10000) * 16;  // DIRECT(HL)
  if (cmd >= 0x60) {                                                           // UNPACK
    const std::uint32_t cl = g_vifCycle & 0xFF, wl = (g_vifCycle >> 8) & 0xFF, vn = (cmd >> 2) & 3, vl = cmd & 3;
    const std::uint32_t total = num ? num : 256;
    const std::uint32_t read = (wl > cl && wl) ? (total / wl) * cl + (std::min)(total % wl, cl) : total;  // vectors taken from the stream
    const std::uint32_t bits = (vn == 3 && vl == 3) ? 16 : (32u >> vl) * (vn + 1);
    return 4 + (static_cast<std::size_t>(read) * bits + 31) / 32 * 4;
  }
  return 4;
}

// A byte buffer reused from call to call (its capacity stays: a transfer a frame no longer allocates and frees one each time).
// A nested use (the buffer is already taken) gets a buffer of its own.
struct Scratch {
  std::vector<std::uint8_t> own;
  std::vector<std::uint8_t>& buffer;
  bool& taken;
  bool owner;
  Scratch(std::vector<std::uint8_t>& shared, bool& busy) : buffer(busy ? own : shared), taken(busy), owner(!busy) {
    if (owner) { busy = true; shared.clear(); }
  }
  ~Scratch() { if (owner) taken = false; }
  Scratch(const Scratch&) = delete;
  Scratch& operator=(const Scratch&) = delete;
};

void ParseVif1(const std::vector<std::uint8_t>& incoming) {
  static std::vector<std::uint8_t> sharedJoined;
  static bool joinedBusy = false;
  Scratch scratch(sharedJoined, joinedBusy);
  std::vector<std::uint8_t>& joined = scratch.buffer;
  if (!g_vifCarry.empty()) {  // continue the command that was cut at the end of the previous transfer
    joined.insert(joined.end(), g_vifCarry.begin(), g_vifCarry.end());
    g_vifCarry.clear();
    joined.insert(joined.end(), incoming.begin(), incoming.end());
    ++g_vifCarried;
  }
  const std::vector<std::uint8_t>& d = joined.empty() ? incoming : joined;
  std::size_t pos = 0;
  auto word = [&](std::size_t at) { std::uint32_t v = 0; if (at + 4 <= d.size()) memcpy(&v, d.data() + at, 4); return v; };
  while (pos + 4 <= d.size()) {
    const std::uint32_t code = word(pos);
    const std::uint32_t cmd = (code >> 24) & 0x7F, num = (code >> 16) & 0xFF, imm = code & 0xFFFF;
    if (pos + VifCommandBytes(code) > d.size()) {  // incomplete: keep it (no side effect yet) for the next transfer
      g_vifCarry.assign(d.begin() + static_cast<std::ptrdiff_t>(pos), d.end());
      return;
    }
    pos += 4;
    ++g_vifCodes;
    if ((code & 0x80000000u) && cmd != 0x07) {  // the interrupt bit (MARK excepted)
      ++g_vifInterrupts;
      g_intcPending |= 1u << 5;
      g_intcStat |= 1u << 5;
    }
    static int unknown = 0;
    if (!(cmd <= 0x07 || cmd == 0x10 || cmd == 0x11 || cmd == 0x13 || cmd == 0x14 || cmd == 0x15 || cmd == 0x17 || cmd == 0x20 ||
          cmd == 0x30 || cmd == 0x31 || cmd == 0x4A || cmd == 0x50 || cmd == 0x51 || cmd >= 0x60) && unknown++ < 20)
      Log("hw: VIF1 stream: unknown code %08X at byte %zu of %zu", code, pos - 4, d.size());
    if (cmd == 0x07) g_vifMark = imm;                                    // MARK: the game polls VIF1_MARK for it
    else if (cmd == 0x01) g_vifCycle = imm;
    else if (cmd == 0x02) { g_vifOfst = imm & 0x3FF; g_vifDbf = 0; g_vifTops = g_vifBase; }  // OFFSET
    else if (cmd == 0x03) g_vifBase = imm & 0x3FF;                       // BASE
    else if (cmd == 0x04) g_vifItops = imm & 0x3FF;                      // ITOP
    else if (cmd == 0x05) g_vifMode = imm & 3;                           // STMOD
    else if (cmd == 0x14 || cmd == 0x15 || cmd == 0x17) {                // MSCAL, MSCALF, MSCNT: run the microprogram now
      ++g_vifStarts;
      g_vifItop = g_vifItops;
      g_vifTop = g_vifTops;
      g_vifTops = g_vifDbf ? g_vifBase : g_vifBase + g_vifOfst;
      g_vifDbf ^= 1;
      RunVu1(cmd == 0x17 ? g_vu1.pc : imm * 8);
    }
    else if (cmd == 0x20) { g_vifMask = word(pos); pos += 4; }          // STMASK
    else if (cmd == 0x30 || cmd == 0x31) {                               // STROW, STCOL
      for (int k = 0; k < 4; ++k) (cmd == 0x30 ? g_vifRow : g_vifCol)[k] = word(pos + k * 4);
      pos += 16;
    }
    else if (cmd == 0x4A) {                                                // MPG: microprogram into VU1 code memory
      const std::size_t bytes = static_cast<std::size_t>(num ? num : 256) * 8;
      for (std::size_t i = 0; i < bytes && pos + i < d.size(); ++i) g_vu1Micro[(imm * 8 + i) & 0x3FFF] = d[pos + i];
      std::fill(g_vuImageState.begin(), g_vuImageState.end(), 0);
      pos += bytes;
    } else if (cmd == 0x50 || cmd == 0x51) {                             // DIRECT(HL): GIF packets (path 2)
      const std::size_t bytes = static_cast<std::size_t>(imm ? imm : 0x10000) * 16;
      if (pos < d.size()) GifFeed(1, d.data() + pos, (std::min)(bytes, d.size() - pos));
      pos += bytes;
    } else if (cmd >= 0x60) VifUnpack(cmd, num, imm, d, pos);          // UNPACK
  }
}

void RunDma(std::uint32_t channel, std::uint32_t base, std::uint32_t chcr) {
  if (channel == 1 && (chcr & 1) == 0) {  // VIF1 towards memory: the GS's local-to-host transfer (the race's sun test)
    const std::uint32_t madr = g_hw[base + 0x10], bytes = (g_hw[base + 0x20] & 0xFFFF) * 16;
    LogOnce("gsread", "hw: GS local-to-host transfer read by DMA (%u bytes to %08X)", bytes, madr);
    if (madr & 0x80000000u) {
      if ((madr & 0x3FFF) + bytes <= 0x4000) gs::LocalToHost(g_spr + (madr & 0x3FFF), bytes);
    } else if (InRam(madr, bytes)) {
      gs::LocalToHost(g_ram + Phys(madr), bytes);
    }
    return;
  }
  // VIF1 / GIF: where the game draws a new screen's first frame before the refresh, its name goes ahead of the drawing
  // (screenstate::DrawsAtOnce, report 101)
  if (channel == 1 || channel == 2) SendScreenName(channel);
  static std::vector<std::uint8_t> sharedData;
  static bool dataBusy = false;
  Scratch gathered(sharedData, dataBusy);
  std::vector<std::uint8_t>& data = gathered.buffer;
  auto take = [&](std::uint32_t address, std::uint32_t qwc) {
    const bool spr = (address & 0x80000000u) != 0;
    const std::uint32_t a0 = address & 0x7FFFFFFFu, n = qwc * 16;
    if (!spr && InRam(a0, n)) {  // one contiguous copy (was 16 bytes at a time)
      const std::uint8_t* src = g_ram + Phys(a0);
      data.insert(data.end(), src, src + n);
      return;
    }
    if (spr && (a0 & 0x3FFF) + n <= 0x4000) {
      const std::uint8_t* src = g_spr + (a0 & 0x3FFF);
      data.insert(data.end(), src, src + n);
      return;
    }
    for (std::uint32_t i = 0; i < qwc; ++i) {
      const std::uint32_t a = (address & 0x7FFFFFFFu) + i * 16;
      const std::uint8_t* src = spr ? g_spr + (a & 0x3FFF) : g_ram + (InRam(a, 16) ? Phys(a) : 0);
      data.insert(data.end(), src, src + 16);
    }
  };
  if (((chcr >> 2) & 3) == 0) {
    take(g_hw[base + 0x10], g_hw[base + 0x20] & 0xFFFF);
  } else {
    std::uint32_t tadr = g_hw[base + 0x30];
    std::uint32_t asr[2] = {0, 0};  // address stack (CALL/RET), two levels
    unsigned asp = 0;
    for (int guard = 0; guard < 100000; ++guard) {
      const bool inSpr = (tadr & 0x80000000u) != 0;  // tag in scratchpad (bit 31 of the tag address)
      const std::uint8_t* tp = inSpr ? g_spr + (tadr & 0x3FF0) : (InRam(tadr, 16) ? g_ram + Phys(tadr) : nullptr);
      if (!tp) { LogOnce("dmatag" + std::to_string(tadr), "hw: DMA tag address %08X outside memory: chain stopped", tadr); break; }
      std::uint64_t tag;
      memcpy(&tag, tp, 8);
      const std::uint32_t id = (tag >> 28) & 7, qwc = tag & 0xFFFF, addr = static_cast<std::uint32_t>(tag >> 32);
      if (chcr & 0x40) data.insert(data.end(), tp + 8, tp + 16);  // TTE: the tag's upper half (two VIF codes) goes along
      // ids: 0 refe, 1 cnt, 2 next, 3 ref, 4 refs, 5 call, 6 ret, 7 end
      const bool afterTag = id == 1 || id == 2 || id == 5 || id == 6 || id == 7;
      take(afterTag ? tadr + 16 : addr, qwc);
      if ((chcr & 0x80) && (tag >> 31 & 1)) break;  // TIE with the tag's IRQ bit: the transfer stops after this tag's data
      if (id == 0 || id == 7) break;
      if (id == 5) {  // CALL: push the address of the packet after this one's data
        if (asp >= 2) { LogOnce("dmaasr", "hw: DMA CALL with the address stack full: chain stopped"); break; }
        asr[asp++] = tadr + 16 + qwc * 16;
        tadr = addr;
      } else if (id == 6) {  // RET
        if (asp == 0) { LogOnce("dmaasr0", "hw: DMA RET with the address stack empty: chain ends"); break; }
        tadr = asr[--asp];
      } else if (id == 2) tadr = addr;
      else tadr += 16 + (id == 1 ? qwc * 16 : 0);
    }
  }
  if (channel == 1) ParseVif1(data);
  else if (channel == 2) GifFeed(2, data.data(), data.size());
}

// ---- hardware registers (slow path of the translated code) -----------------------
std::uint64_t HwRead(std::uint8_t*, std::uint32_t address, std::uint32_t size) {
  const std::uint32_t a = Phys(address);
  if (a >= 0x1FC00000 && a < 0x20000000) return 0;  // boot ROM area
  if (std::uint8_t* p = VuMemory(a)) {  // vector unit code/data memories are plain memory to the CPU
    std::uint64_t v = 0;
    memcpy(&v, p, size > 8 ? 8 : size);
    return v;
  }
  switch (a) {
    case 0x1000F000: return g_intcStat;
    case 0x1000F010: return g_intcMask;
    case 0x1000E010: return g_dmacStat;
    case 0x1000F230: return 0x00060000;  // SIF: the I/O side reports itself initialised
    case 0x12001000: case 0x12001010: case 0x12001080: return gs::PrivRead(a, static_cast<std::uint32_t>(g_vblanks & 1));  // GS CSR, IMR, SIGLBLID
    case 0x10003020: return 0;  // GIF_STAT: idle
    case 0x10003C00: return 0;  // VIF1_STAT: idle
    case 0x10003C30: return g_vifMark;  // VIF1_MARK
    case 0x10003800: return 0;  // VIF0_STAT
    case 0x1000F520: return g_hw[0x1000F590];  // D_ENABLER
    default: break;
  }
  if (a >= 0x10000000 && a < 0x10002000) {  // timers: Tn_COUNT from host time
    if ((a & 0xFF) == 0x00) {
      ++g_events;  // (time moves: a loop reading it is not idle; other registers change only through events)
#ifdef HP2_AUTOPILOT
      if (g_lockstep) {
        g_vclock.Consume(replay::kReadCycles);
        return g_vclock.Timer();
      }
#endif
      const LONGLONG now = NowQpc();
      return static_cast<std::uint32_t>(now * 9765 / g_qpf.QuadPart * 16) & 0xFFFF;  // ~bus clock / 256
    }
    return g_hw[a];
  }
  if ((a >= 0x10008000 && a < 0x1000E000)) return g_hw[a] & ~0x100u;  // DMA channels: transfers end at once
  LogOnce("r" + std::to_string(a), "hw: read of %08X (size %u) - not implemented, 0 returned", address, size);
  return g_hw.count(a) ? g_hw[a] : 0;
}

void HwWrite(std::uint8_t*, std::uint32_t address, std::uint64_t value, std::uint32_t size) {
  ++g_events;
  const std::uint32_t a = Phys(address);
  const std::uint32_t v = static_cast<std::uint32_t>(value);
  if (std::uint8_t* p = VuMemory(a)) {
    memcpy(p, &value, size > 8 ? 8 : size);
    return;
  }
  if (a >= 0x12000000 && a < 0x12001100) gs::PrivWrite(a, value, size >= 8 ? 8 : 4);
  switch (a) {
    case 0x1000F000: g_intcStat &= ~v; return;
    case 0x1000F010: g_intcMask ^= v; return;
    case 0x1000E010: g_dmacStat = (g_dmacStat & ~(v & 0xFFFF)) ^ (v & 0xFFFF0000); return;
    case 0x12001000: case 0x12001010: case 0x12001080: return;  // GS CSR/IMR/SIGLBLID: handled by gs::PrivWrite
    default: break;
  }
  if (a >= 0x10008000 && a < 0x1000E000 && (a & 0xFF) == 0 && (v & 0x100)) {
    // DMA transfer started. Nothing consumes the data yet (graphics and sound
    // come later): it completes at once and the channel's interrupt is raised.
    static const std::uint32_t bases[10] = {0x10008000, 0x10009000, 0x1000A000, 0x1000B000, 0x1000B400,
                                            0x1000C000, 0x1000C400, 0x1000C800, 0x1000D000, 0x1000D400};
    for (std::uint32_t ch = 0; ch < 10; ++ch)
      if (bases[ch] == a) {
        RunDma(ch, a, v);
        g_dmacStat |= 1u << ch;
        g_pendingDmac.emplace_back(ch, 0);
        LogOnce("dma" + std::to_string(ch), "hw: first DMA transfer on channel %u (data not consumed yet)", ch);
      }
    g_hw[a] = v & ~0x100u;
    return;
  }
  if (!((a >= 0x10000000 && a < 0x10002000) || (a >= 0x10008000 && a < 0x1000E100) || (a >= 0x12000000 && a < 0x12002000) ||
        a == 0x1000F590 || a == 0x1000F200 || a == 0x1000F220 || a == 0x1000F240 || a == 0x1000F260))
    LogOnce("w" + std::to_string(a), "hw: write of %08X = %08X (size %u) - not implemented, stored", address, v, size);
  g_hw[a] = v;
}

// ei, di, mfc0, mtc0 (translated code calls this for them).
// Camera hook (ADR 0041): the game's view set-up is about to run; a0 = view record, +56 = the camera record. The player's drive
// camera (view 1) is turned about its look-at target by the orbit offset (right stick); everything else is left alone.
constexpr std::uint32_t kPlayerView = 0x002C9630;
float g_camStickX = 0, g_camStickY = 0;  // the right stick, -1..1 (right +, up +); written by the pad code
bool g_camRecenter = false;              // R3 pressed this poll
int g_camMode = 0;                       // tests (HP2_CAM_STEPS "...m1"): 0 all, 1 matrix only, 2 position and forward only

camorbit::Config CameraConfig() {
  camorbit::Config c;
  const std::wstring ini = userdata::IniPath().wstring();
  c.enabled = GetPrivateProfileIntW(L"camera", L"orbit", 0, ini.c_str()) != 0;
  c.invertY = GetPrivateProfileIntW(L"camera", L"orbit_invert_y", 0, ini.c_str()) != 0;
  c.yawSpeed = static_cast<float>(std::clamp<int>(GetPrivateProfileIntW(L"camera", L"orbit_speed", 140, ini.c_str()), 30, 360)) * camorbit::kDeg;
  c.pitchSpeed = c.yawSpeed * 0.6f;
  c.recenterDelay = static_cast<float>(std::clamp<int>(GetPrivateProfileIntW(L"camera", L"recenter_delay_tenths", 20, ini.c_str()), 0, 100)) / 10.0f;
  if (const char* e = std::getenv("HP2_CAM_ORBIT")) c.enabled = std::atoi(e) != 0;
  return c;
}

void CameraViewSetup(NativeState& s) {
  static const bool log = std::getenv("HP2_CAM_LOG") != nullptr;
  if (!log) return;
  const std::uint32_t view = static_cast<std::uint32_t>(s.gpr[4][0]), cam = Rd<std::uint32_t>(view + 56);
  {
    static int n = 0;
    if (++n <= 12 || n % 240 == 0) {
      Log("cam: call %d view %08X cam %08X ra %08X", n, view, cam, static_cast<std::uint32_t>(s.gpr[31][0]));
      if (InRam(cam, 0x90))
        for (std::uint32_t o = 0; o < 0x90; o += 16)
          Log("cam:  +%03u %9.3f %9.3f %9.3f %9.3f | %08X %08X %08X %08X", o, Rd<float>(cam + o), Rd<float>(cam + o + 4), Rd<float>(cam + o + 8), Rd<float>(cam + o + 12),
              Rd<std::uint32_t>(cam + o), Rd<std::uint32_t>(cam + o + 4), Rd<std::uint32_t>(cam + o + 8), Rd<std::uint32_t>(cam + o + 12));
    }
  }
}

// Entry of the per-frame render function (hp2::patches::kEntryRender): visibility, view set-up and drawing all follow it, so the
// orbited camera is what they see. (At the view set-up alone, the world's visible set had been chosen from the game's own pose.)
void CameraApply() {
  static const camorbit::Config cfg = CameraConfig();
  static camorbit::State st;
  static std::uint64_t lastV = ~0ull;
  static std::uint8_t orig[0x70] = {}, written[0x70] = {};
  static bool saved = false;
  static float testYaw = 0, testPitch = 0;
  static const bool testOffset = [] {
    const char* e = std::getenv("HP2_CAM_TEST");
    return e && sscanf_s(e, "%f,%f", &testYaw, &testPitch) >= 1;
  }();
  static const bool testSteps = std::getenv("HP2_CAM_STEPS") != nullptr;
  const std::uint32_t view = kPlayerView, cam = Rd<std::uint32_t>(view + 56);
  if (cam < 0x100000 || !InRam(cam, 0x70) || !(cfg.enabled || testOffset || testSteps)) return;
  std::uint8_t* rec = g_ram + Phys(cam);
  if (saved && std::memcmp(rec, written, sizeof written) == 0) std::memcpy(rec, orig, sizeof orig);  // the game did not rewrite it: undo ours
  saved = false;
  if (lastV != g_vblanks) {  // one step per refresh (the view set-up may run more than once)
    const double dt = lastV == ~0ull ? 0.0 : std::min<double>(0.1, static_cast<double>(g_vblanks - lastV) * 1001.0 / 60000.0);
    lastV = g_vblanks;
    if (testSteps) {  // HP2_CAM_STEPS="50:0,0;56:45,0": from game second N (script time) the offset is yaw,pitch degrees
      std::uint64_t t = 0;
      if (ScriptTime(t)) {
        float yaw = 0, pitch = 0;
        const char* q = std::getenv("HP2_CAM_STEPS");
        for (float sec, y, p; q && *q && sscanf_s(q, "%f:%f,%f", &sec, &y, &p) == 3;) {
          if (static_cast<double>(t) / 59.94 >= sec) { yaw = y; pitch = p; const char* m = std::strchr(q, 'm'); const char* nx = std::strchr(q, ';'); g_camMode = m && (!nx || m < nx) ? std::atoi(m + 1) : 0; }
          q = std::strchr(q, ';');
          if (q) ++q;
        }
        st.yaw = camorbit::WrapPi(yaw * camorbit::kDeg); st.pitch = pitch * camorbit::kDeg;
      }
    } else if (testOffset) { st.yaw = testYaw * camorbit::kDeg; st.pitch = testPitch * camorbit::kDeg; }
    else camorbit::Step(st, cfg, g_camStickX, g_camStickY, static_cast<float>(dt), g_camRecenter);
    g_camRecenter = false;
  }
  if (!st.active()) return;
  auto f = [&](std::uint32_t o) { return Rd<float>(cam + o); };
  camorbit::Pose p;
  p.right = {f(0), f(16), f(32)};
  p.down = {f(4), f(20), f(36)};
  p.fwd = {f(8), f(24), f(40)};
  p.pos = {f(64), f(68), f(72)};
  p.target = {f(96), f(100), f(104)};
  const camorbit::Pose o = camorbit::Orbit(p, st.yaw, st.pitch, cfg);
  std::memcpy(orig, rec, sizeof orig);
  float m[4][3];
  camorbit::MatrixRows(o, m);
  if (g_camMode != 2)
    for (int r = 0; r < 4; ++r)
      for (int k = 0; k < 3; ++k) Wr<float>(cam + r * 16 + k * 4, m[r][k]);
  if (g_camMode != 1) {
    Wr<float>(cam + 64, o.pos.x); Wr<float>(cam + 68, o.pos.y); Wr<float>(cam + 72, o.pos.z);
    Wr<float>(cam + 80, o.fwd.x); Wr<float>(cam + 84, o.fwd.y); Wr<float>(cam + 88, o.fwd.z);
  }
  std::memcpy(written, rec, sizeof written);
  saved = true;
}

void System(std::uint8_t* state, std::uint32_t raw) {
  auto& s = *reinterpret_cast<NativeState*>(state);
  if (raw == hp2::patches::kEntryViewSetup) { CameraViewSetup(s); return; }
  if (raw == hp2::patches::kEntryRender) { CameraApply(); return; }
  if ((raw >> 26) != 0x10) {  // not a COP0 instruction: a function entry (package built with HP2_TRACE_ENTRIES)
    if (++g_funcCount[raw] == 1) g_funcOrder.push_back(raw);
    return;
  }
  const unsigned rt = (raw >> 16) & 31, rd = (raw >> 11) & 31;
  if (((raw >> 21) & 31) != 0 || rd == 9) ++g_events;  // (ei, di, mtc0 and Count reads; other mfc0 reads are plain state)
  if (raw == 0x42000038) { g_status |= 0x10000; return; }   // ei
  if (raw == 0x42000039) { g_status &= ~0x10000u; return; }  // di
  if (((raw >> 21) & 31) == 0) {  // mfc0
    std::uint32_t v = rd == 12 ? g_status : rd == 15 ? 0x2E20 /* processor id */ : s.cop0[rd];
    if (rd == 9) {  // Count: CPU cycles at 294.912 MHz, from the host clock
      const LONGLONG now = NowQpc();
      const std::uint64_t whole = static_cast<std::uint64_t>(now / g_qpf.QuadPart);
      const std::uint64_t rest = static_cast<std::uint64_t>(now % g_qpf.QuadPart);
      v = static_cast<std::uint32_t>(whole * 294912000ull + rest * 294912000ull / static_cast<std::uint64_t>(g_qpf.QuadPart));
#ifdef HP2_AUTOPILOT
      if (g_lockstep) {
        g_vclock.Consume(replay::kReadCycles);
        v = g_vclock.Count();
      }
#endif
    }
    if (rt) s.gpr[rt][0] = static_cast<std::uint64_t>(static_cast<std::int64_t>(static_cast<std::int32_t>(v)));
  } else {  // mtc0
    if (rd == 12) g_status = static_cast<std::uint32_t>(s.gpr[rt][0]);
    else s.cop0[rd] = static_cast<std::uint32_t>(s.gpr[rt][0]);
  }
}

struct NativeRuntimeTable {
  std::uint64_t (*read)(std::uint8_t*, std::uint32_t, std::uint32_t);
  void (*write)(std::uint8_t*, std::uint32_t, std::uint64_t, std::uint32_t);
  void (*system)(std::uint8_t*, std::uint32_t);
};
const NativeRuntimeTable g_runtime{&HwRead, &HwWrite, &System};

// ---- scheduling ------------------------------------------------------------------
void WakeFromSema(Sema& sm) {
  if (sm.waiters.empty()) return;
  Thread* t = g_threads[sm.waiters.front()];
  sm.waiters.pop_front();
  t->wait_sema = -1;
  t->status = kReady;
  g_resched = true;
}
// The running thread gives up the processor (blocked, or a pass of a waiting loop).
void GiveUp() {
  if (g_inHandler || !g_current) return;
  SwitchToFiber(g_mainFiber);
}

// VU0 is one unit shared by every thread: the console's kernel saves the CPU and FPU registers on a thread switch, not
// COP2 (vf/vi registers, ACC, Q, flags and their pipelines), so whatever one thread or handler leaves in VU0 the next
// one sees. Each NativeState carries its own copy; the state about to run takes over the current contents first.
NativeState* g_vu0Owner = nullptr;
void Vu0TakeOver(NativeState& to) {
  if (g_vu0Owner && g_vu0Owner != &to) {
    constexpr std::size_t from = offsetof(NativeState, vf), size = offsetof(NativeState, saved_next_index) - from;
    memcpy(reinterpret_cast<std::uint8_t*>(&to) + from, reinterpret_cast<const std::uint8_t*>(g_vu0Owner) + from, size);
  }
  g_vu0Owner = &to;
}

void Step(NativeState& s);
void CallGuest(NativeState& s, std::uint32_t function, std::uint32_t a0, std::uint32_t a1) {
  Vu0TakeOver(s);
  s.pc = function;
  s.gpr[4][0] = a0;
  s.gpr[5][0] = a1;
  s.gpr[31][0] = kReturn;
  while (s.pc != kReturn && !g_stop) Step(s);
}

NativeState g_handlerState;
void RunHandlers(std::vector<Handler>& list, std::uint32_t cause) {
  ++g_events;
  g_inHandler = true;
  for (const Handler& h : std::vector<Handler>(list))
    if (h.cause == cause) {
      g_handlerState.gpr[29][0] = g_threads[1]->stack - 0x100;  // the handlers' own stack: the gap below the main stack
      g_handlerState.gpr[28][0] = g_threads.size() > 1 ? g_threads[1]->gp : 0;
      CallGuest(g_handlerState, h.function, cause, h.arg);
    }
  g_inHandler = false;
}

void RaiseGsInterrupt() {
  g_intcPending |= 1u;
  g_intcStat |= 1u;
}

// Widescreen 16:9 (ADR 0015): the game patches of hp2/game_patches.h, written every refresh (as PCSX2 applies its patches: the
// game may write the data itself). The game lays its HUD out and squeezes its 2D front end into the middle of the frame
// from them early on, so the mode is chosen once, at the first refresh: switching between 16:9 and 4:3 needs a restart.
// The two HUD constants are the low halves of `lui` words the translation reads from memory.
// 60 frames per second: the frame loop's constant (hp2::patches::kFrameRate), written every refresh from the setting, which
// applies at once.
// Speed units (units.h, hp2/game_patches.h kSpeedUnitWords): [game] speed_units in hp2native.ini (HP2_UNITS overrides it). The
// translated code reads two instruction words from guest memory (the profile's default units, the saved profile's): `addiu a2,
// zero, K` makes K the default (Auto: only the default, so saved profiles keep their choice; the system's region decides K) or, for an
// explicit km/h / mph, the choice itself, and the options record's byte is written every refresh like the widescreen words.
bool g_unitsExplicit = false;
std::uint8_t g_unitsByte = 1;
// Guards (hp2/patch_guard.h): every fixed-address write below and every feature that reads fixed guest addresses runs only for
// the known executable (g_knownElf, set from the ELF's SHA-256 at load) and, per patch, only when the word there is the known
// original or the patched value. A mismatch skips that patch and logs once (fail safe = no patch).
bool g_knownElf = false;
bool g_dataPatchOk[std::size(hp2::patches::kWidescreenWords)] = {};
template <class T>
bool GuardedStore(const char* what, std::uint32_t address, T expected, T patched, T value) {
  if (!g_knownElf) return false;
  if (!hp2::patches::PatchFits(address, sizeof(T), kNativeRamSize)) {
    LogOnce(std::format("patchfit{:08X}", address), "patch %s skipped: address 0x%08X does not fit", what, address);
    return false;
  }
  T* at = reinterpret_cast<T*>(g_ram + Phys(address));
  if (!hp2::patches::CanApply(*at, expected, patched)) {
    LogOnce(std::format("patchword{:08X}", address), "patch %s skipped: unexpected word 0x%X at 0x%08X", what, static_cast<unsigned>(*at), address);
    return false;
  }
  *at = value;
  return true;
}
// The widescreen data words are also written by the game (the camera), so they are verified once against the freshly loaded image.
void ValidateDataPatches() {
  const hp2::patches::DataWord* words = hp2::patches::kWidescreenWords;
  for (std::size_t i = 0; i < std::size(hp2::patches::kWidescreenWords); ++i) {
    const std::uint32_t a = words[i].address;
    g_dataPatchOk[i] = g_knownElf && hp2::patches::PatchFits(a, 4, kNativeRamSize) &&
                       hp2::patches::CanApply(*reinterpret_cast<const std::uint32_t*>(g_ram + Phys(a)), words[i].original, words[i].widescreen);
    if (g_knownElf && !g_dataPatchOk[i])
      LogOnce(std::format("patchword{:08X}", a), "patch widescreen word %zu skipped: unexpected word 0x%X at 0x%08X", i,
              hp2::patches::PatchFits(a, 4, kNativeRamSize) ? *reinterpret_cast<const std::uint32_t*>(g_ram + Phys(a)) : 0u, a);
  }
}
void PatchSpeedUnits() {
  if (!g_knownElf) {
    Log("Speed units: not patched (unknown executable)");
    return;
  }
  units::SpeedUnits mode = units::SpeedUnits::Auto;
  if (const char* e = std::getenv("HP2_UNITS")) {
    mode = units::ParseSpeedUnits(e);
  } else {
    wchar_t v[16] = {};
    GetPrivateProfileStringW(L"game", L"speed_units", L"auto", v, 16, userdata::IniPath().c_str());
    mode = units::ParseSpeedUnits(std::wstring(v));
  }
  const units::SpeedUnits resolved = units::Resolve(mode);
  const unsigned k = resolved == units::SpeedUnits::Kph ? 1u : 0u;
  g_unitsExplicit = mode != units::SpeedUnits::Auto;
  g_unitsByte = static_cast<std::uint8_t>(k);
  int patched = 0, wanted = 0;
  for (const hp2::patches::Word32& w : hp2::patches::kSpeedUnitWords) {
    if (!g_unitsExplicit && &w == &hp2::patches::kSpeedUnitWords[1]) continue;  // (the saved profile's path is left alone in Auto)
    ++wanted;
    if (GuardedStore<std::uint32_t>("speed units", w.address, w.original, hp2::patches::WordWith(w, k), hp2::patches::WordWith(w, k))) ++patched;
  }
  g_unitsExplicit = g_unitsExplicit && patched == wanted;  // (the byte follows only when its words took)
  Log("Speed units: setting %ls -> %ls%s; %d of %d code word(s) patched%s", units::IniName(mode), units::Label(resolved),
      mode == units::SpeedUnits::Auto ? " (this PC's region; saved profiles keep their choice)" : " (explicit choice)", patched, wanted,
      g_unitsExplicit ? ", options byte written each refresh" : "");
}

bool RaceInputActive();  // (defined with the pad code below)

// The saved settings record's autosave word, logged at the first refresh and whenever it changes.
void LogAutosaveFlag() {
  if (!g_knownElf) return;
  static std::uint32_t shown = ~0u;
  const std::uint32_t flag = Rd<std::uint32_t>(autosave::kFlagAddress);
  if (flag == shown) return;
  shown = flag;
  Log("save: autosave flag %u (vblank %llu)", flag, static_cast<unsigned long long>(g_vblanks));
}
// Memory card commands that can change the card (make a folder, open for writing, write, close, delete), each with its
// result: always logged, outside the limit of the general card lines. Card paths only, never the PC's.
void LogCardChange(std::uint32_t fn, const std::vector<std::uint32_t>& send, std::int32_t result) {
  const std::uint32_t cmd = fn & 0xFF;
  const char* path = send.size() > 5 ? reinterpret_cast<const char*>(send.data() + 5) : "";
  const int length = send.size() > 5 ? static_cast<int>(strnlen(path, std::min<std::size_t>((send.size() - 5) * 4, 64))) : 0;
  if ((cmd == 0x02 || cmd == 0x71) && send.size() > 2 && (send[2] & 0x642))
    Log("save: %s %.*s -> %d", send[2] == 0x40 ? "Mkdir" : "Open for writing", length, path, result);
  else if ((cmd == 0x06 || cmd == 0x74) && send.size() > 5)
    Log("save: Write handle %u, %u bytes -> %d", send[0], send[3] + std::min<std::uint32_t>(send[5], 16), result);
  else if (cmd == 0x03 || cmd == 0x72)
    Log("save: Close handle %u -> %d", send[0], result);
  else if (cmd == 0x0F || cmd == 0x79)
    Log("save: Delete %.*s -> %d", length, path, result);
}
// [launcher] profile of launcher.ini in the data root ("ps2", "enhanced" or empty).
std::wstring LauncherProfile() {
  wchar_t profile[16] = {};
  GetPrivateProfileStringW(L"launcher", L"profile", L"", profile, 16, (userdata::Root() / L"launcher.ini").c_str());
  return profile;
}
// Autosave overwrites without asking (autosave_default.h).
void AutosaveOverwrite(std::uint32_t fn) {
  static const bool asks = autosave::AsksBeforeOverwrite(std::getenv("HP2_AUTOSAVE_ASK"), LauncherProfile().c_str());
  if (!g_knownElf || asks) return;
  if (autosave::SkipOverwriteQuestion(
          fn, [](std::uint32_t a) { return Rd<std::uint32_t>(a); }, [](std::uint32_t a, std::uint32_t v) { Wr<std::uint32_t>(a, v); },
          [](std::uint32_t a, std::uint32_t n) { return InRam(a, n); }))
    Log("save: autosave overwrites the save without asking (the older one is kept)");
}
// The game's own overwrite question, when a saver starts showing it.
void LogOverwriteQuestion() {
  if (!g_knownElf) return;
  static autosave::Question shown = autosave::Question::None;
  const autosave::Question now = autosave::QuestionShown([](std::uint32_t a) { return Rd<std::uint32_t>(a); },
                                                         [](std::uint32_t a, std::uint32_t n) { return InRam(a, n); });
  if (now == shown) return;
  shown = now;
  if (now != autosave::Question::None)
    Log("save: the game asks before overwriting (%s)", now == autosave::Question::Autosave ? "autosave" : "manual save");
}
// Autosave on when the card holds no save (autosave_default.h).
void DefaultAutosave(std::uint32_t fn, const std::vector<std::uint32_t>& send, std::int32_t result) {
  static autosave::FirstLook look;
  if (!g_knownElf || !look.NoSave(fn, send.data(), send.size(), result)) return;
  if (!autosave::Allowed(std::getenv("HP2_AUTOSAVE"), LauncherProfile().c_str())) {
    Log("save: no save on the card; autosave left as the game has it (HP2_AUTOSAVE=0 or PS2 profile)");
    return;
  }
  Wr<std::uint32_t>(autosave::kFlagAddress, 1u);
  Log("save: no save on the card; autosave turned on (Options > Save/Load turns it off)");
}

void ApplyGamePatches() {
  if (static const bool carLog = std::getenv("HP2_CARSEL_LOG") != nullptr; carLog) {  // the camera words, only when they or the width word changed; 300 lines at most
    static int lines = 0;
    static std::uint32_t lastWords[10] = {};
    static bool first = true;
    static const std::uint32_t kAddrs[10] = {0x32F6E0, 0x32F6E4, 0x32F6E8, 0x32F6EC, 0x32F6F0, 0x32F6F4, 0x32F6F8, 0x32F6FC, 0x32F700, 0x32F850};
    std::uint32_t words[10];
    for (int i = 0; i < 10; ++i) {
      float v;
      std::memcpy(&v, g_ram + kAddrs[i], 4);
      // Compare as floats rounded to 3 decimals so sub-bit jitter does not count; NaN/inf map to a fixed sentinel.
      words[i] = std::isfinite(v) && std::fabs(v) < 1.0e6f ? static_cast<std::uint32_t>(static_cast<std::int32_t>(std::lround(v * 1000.0f))) : 0x7FC00000u;
    }
    const std::uint32_t scr = gpu::ScreenHash();
    const bool changed = first || std::memcmp(words, lastWords, sizeof words) != 0;
    if (g_vblanks > 7000 && changed && lines < 300) {
      first = false;
      std::memcpy(lastWords, words, sizeof words);
      ++lines;
      const auto f = [](std::uint32_t a) { float v; std::memcpy(&v, g_ram + a, 4); return static_cast<double>(v); };
      Log("carsel: screen %08x vblank %llu race %d cam[32F6E0..32F700] %g %g %g %g %g %g %g %g %g width[32F850] %g", static_cast<unsigned>(scr), static_cast<unsigned long long>(g_vblanks), RaceInputActive() ? 1 : 0, f(0x32F6E0), f(0x32F6E4),
          f(0x32F6E8), f(0x32F6EC), f(0x32F6F0), f(0x32F6F4), f(0x32F6F8), f(0x32F6FC), f(0x32F700), f(0x32F850));
    }
  }
  if (g_unitsExplicit) g_ram[hp2::patches::kSpeedUnitByte] = g_unitsByte;
  static const bool wide = [] {
    const bool w = gs::Widescreen() && g_knownElf;  // (no 16:9 without its patches: an unknown executable stays 4:3)
    gs::SetWidePicture(w);
    Log("Display: %s", w ? "widescreen 16:9 (game patches on)" : g_knownElf ? "4:3" : "4:3 (unknown executable: game patches off)");
    return w;
  }();
  // HP2_MENU_43_CAM=1 (default off): outside a race the two camera words (entries 0 and 1: 1.0 -> 0.75 and 0.5 -> 2/3) keep the
  // game's own 4:3 values, to test whether the 3D scenes of the menus (car select) sit better that way. RaceInputActive is false in
  // the intro camera and countdown too, so those frames get the 4:3 camera as well.
  static const bool menu43 = std::getenv("HP2_MENU_43_CAM") != nullptr && std::atoi(std::getenv("HP2_MENU_43_CAM")) != 0;
  if (wide) {
    const bool cam43 = menu43 && !RaceInputActive();
    for (const hp2::patches::DataWord& d : hp2::patches::kWidescreenWords) {
      const std::size_t n = static_cast<std::size_t>(&d - hp2::patches::kWidescreenWords);
      if (!g_dataPatchOk[n]) continue;  // (verified against the loaded image: ValidateDataPatches)
      const bool camera = n == 0 || n == 1;
      *reinterpret_cast<std::uint32_t*>(g_ram + d.address) = cam43 && camera ? d.original : d.widescreen;
    }
    for (const hp2::patches::Immediate& i : hp2::patches::kRuntimeImmediates)
      GuardedStore<std::uint16_t>("hud immediate", i.address, i.original, i.patched, i.patched);
  }
  const bool fast = gs::FrameRate60();
  static int shown = -1;
  if (shown != (fast ? 1 : 0)) {
    shown = fast ? 1 : 0;
    Log("Frame rate: %s", fast ? "60 (game patch on)" : "30");
  }
  constexpr hp2::patches::Immediate f = hp2::patches::kFrameRate;
  GuardedStore<std::uint16_t>("frame rate", f.address, f.original, f.patched, fast ? f.patched : f.original);
}

void DeliverInterrupts() {
  const bool enabled = (g_status & 0x10000) != 0;  // the game can disable interrupts: handlers wait, time does not
  while (enabled && !g_pendingDmac.empty() && !g_stop) {
    const std::uint32_t ch = g_pendingDmac.front().first;
    g_pendingDmac.pop_front();
    if (g_dmacStat & (0x10000u << ch)) RunHandlers(g_dmac, ch);
  }
  LARGE_INTEGER now;
  now.QuadPart = NowQpc();
#ifdef HP2_AUTOPILOT
  if (g_lockstep) {  // the guest's time decides which refresh is due; the real one is then waited for (normal speed)
    if (!g_vclock.Due(g_vblanks)) now.QuadPart = g_nextVblank.QuadPart - 1;
    else {
      if (!g_turboMax) WaitUntilQpc(g_nextVblank.QuadPart);
      now.QuadPart = std::max(NowQpc(), g_nextVblank.QuadPart);
    }
  }
#endif
  if (now.QuadPart >= g_nextVblank.QuadPart) {
    AnchorClock();
    {  // the real time between refreshes (ms): the pacing the player sees, logged with the perf lines
      static LONGLONG lastRefresh = 0;
      if (lastRefresh && !g_turboMax) {
        const double dt = static_cast<double>(g_anchorQpc - lastRefresh) * 1000.0 / static_cast<double>(g_qpf.QuadPart) * g_turbo;
        ++g_ivN;
        g_ivSum += dt;
        g_ivSq += dt * dt;
        g_ivMax = std::max(g_ivMax, dt);
        if (dt > 20.0) ++g_ivSlow;
        if (dt < 12.0) ++g_ivFast;
      }
      lastRefresh = g_anchorQpc;
    }
    if (g_turbo == 1.0 && !g_turboMax) {
      if (!g_tickGridOn) {  // (re)start the grid at this refresh
        g_tickGridOn = true;
        g_tickStart = static_cast<std::uint64_t>(now.QuadPart);
        g_tickN = 0;
      }
      const pacing::Next nx = pacing::NextDeadline(g_tickStart, g_tickN, static_cast<std::uint64_t>(now.QuadPart),
                                                    static_cast<std::uint64_t>(g_qpf.QuadPart), 4);
      g_ticksLostTotal += nx.ticksLost;
      if (nx.ticksLost) perf::Add(perf::g.ticksLost, nx.ticksLost);
      g_nextVblank.QuadPart = static_cast<LONGLONG>(pacing::TickDeadline(g_tickStart, g_tickN, static_cast<std::uint64_t>(g_qpf.QuadPart)));
    } else {
      g_tickGridOn = false;
      g_nextVblank.QuadPart += static_cast<LONGLONG>(static_cast<double>(g_qpf.QuadPart) * 1001.0 / 60000.0 / g_turbo);
      if (now.QuadPart > g_nextVblank.QuadPart) g_nextVblank.QuadPart = now.QuadPart;
    }
    perf::turbo.store(g_turbo != 1.0 || g_turboMax, std::memory_order_relaxed);
    ++g_vblanks;
    ++g_events;  // (the refresh writes the pad, the vsync flags and the patches)
#ifdef HP2_AUTOPILOT
    if (g_lockstep) g_vvoices->Refresh();
#endif
    ApplyGamePatches();
    LogAutosaveFlag();
    LogOverwriteQuestion();
    if (stall::g_on)
      if (const std::string times = mc::TakeSaveTimes(g_vblanks); !times.empty()) Log("%s", times.c_str());
    if (g_turboUntil == ~0ull && g_menuMusic && g_turbo != 1.0) g_turboUntil = g_vblanks;  // HP2_TURBO_UNTIL=menu
    if (g_turboUntil && g_vblanks == g_turboUntil) {
      g_turbo = 1.0;
      g_turboMax = false;
      Log("Turbo: real time from game second %.0f", static_cast<double>(g_vblanks) * 1001.0 / 60000.0);
      // sound from here on (tests: HP2_AUDIO_SILENT plays it at volume 0, HP2_AUDIO_DUMP records it)
      if (!std::getenv("HP2_MUTE") && !audio::Available()) StartAudio();
      StartPendingMenuMusic();
    }
    std::uint64_t scriptTime = 0;
    {  // HP2_BENCH_AT=<script s>: from then on refreshes come 4x faster than real time, so the perf lines' refreshes/s is
       // how fast the runtime can go (60 = full speed at the 60 Hz cap)
      static const std::uint64_t benchAt = [] { const char* e = std::getenv("HP2_BENCH_AT"); return e ? static_cast<std::uint64_t>(atof(e) * 60000.0 / 1001.0) : 0ull; }();
      static bool benching = false;
      std::uint64_t t = 0;
      static const std::uint64_t sampleAt = [] { const char* e = std::getenv("HP2_SAMPLE"); return e ? static_cast<std::uint64_t>(atof(e) * 60000.0 / 1001.0) : 0ull; }();
      if (sampleAt && !g_sampleOn && ScriptTime(t) && t >= sampleAt) g_sampleOn = true;
      if (benchAt && !benching && ScriptTime(t) && t >= benchAt) {
        benching = true;
        g_turbo = 4.0;
        Log("Bench: refreshes 4x faster than real time from script second %.0f", static_cast<double>(t) * 1001.0 / 60000.0);
      }
    }
    if (g_untilVblank && ScriptTime(scriptTime) && scriptTime >= g_untilVblank) Stop("game time limit of the run (%.0f s of game time) reached", static_cast<double>(g_untilVblank) * 1001.0 / 60000.0);
    gs::VBlankStart();
    gs::Present();
    if (const char* line = gs::TakeDisplayLine()) Log("%s", line);
    StutterTick();
    PadPoll();
    if (gs::WindowClosed()) Stop("the window was closed");
    CheckDeviceLost();
    if (g_vsyncFlag1) Wr<std::uint32_t>(g_vsyncFlag1, 1);
    if (g_vsyncFlag2) Wr<std::uint64_t>(g_vsyncFlag2, (g_vblanks & 1) << 13);
    for (std::uint32_t cause : {2u, 3u}) {  // vertical blank start, end
      g_intcStat |= 1u << cause;
      if (enabled && (g_intcMask & (1u << cause))) RunHandlers(g_intc, cause);
    }
  }
  for (std::uint32_t cause = 0; cause < 16 && enabled && !g_stop; ++cause)  // raised by devices (VIF1 ...)
    if ((g_intcPending & (1u << cause)) && (g_intcMask & (1u << cause))) {
      g_intcPending &= ~(1u << cause);
      RunHandlers(g_intc, cause);
    }
}

// ---- kernel services ---------------------------------------------------------------
int NewThread() {
  for (std::size_t i = 1; i < g_threads.size(); ++i)
    if (!g_threads[i]->used) return static_cast<int>(i);
  g_threads.push_back(new Thread());
  g_threads.back()->id = static_cast<int>(g_threads.size() - 1);
  return g_threads.back()->id;
}
void CALLBACK ThreadFiber(void* param);

void Syscall(NativeState& s) {
  const std::int32_t raw = static_cast<std::int32_t>(s.gpr[3][0]);
  const int n = raw < 0 ? -raw : raw;
  ++g_syscalls;
  ++g_events;
  s.pc += 4;
  if (g_verbose && g_syscalls < 2000)
    Log("  syscall %d at %08X (a0 %08X a1 %08X a2 %08X) from %08X", raw, s.pc - 4, A(s, 0), A(s, 1), A(s, 2),
        static_cast<std::uint32_t>(s.gpr[31][0]));
  // The kernel's syscall table lives at 0x80002000 (one word per number, as on the console): entries the
  // game installed itself - or patched there, it searches kernel memory for them - are game functions.
  if (const std::uint32_t handler = n < 256 ? Rd<std::uint32_t>(0x80002000u + 4u * n) : 0) {
    const std::uint32_t resume = s.pc, saved_ra = static_cast<std::uint32_t>(s.gpr[31][0]);
    s.pc = handler;
    s.gpr[31][0] = kReturn;
    while (s.pc != kReturn && !g_stop) Step(s);
    s.pc = resume;
    s.gpr[31][0] = saved_ra;
    return;
  }
  auto thread = [&](std::uint32_t id) -> Thread* {
    return id < g_threads.size() && id > 0 && g_threads[id]->used ? g_threads[id] : nullptr;
  };
  auto sema = [&](std::uint32_t id) -> Sema* { return id < g_semas.size() && id > 0 && g_semas[id].used ? &g_semas[id] : nullptr; };
  switch (n) {
    case 0x02: Log("kernel: SetGsCrt(interlace %u, mode %u, field %u)", A(s, 0), A(s, 1), A(s, 2)); return;
    case 0x04: Stop("the game called Exit(%d)", static_cast<int>(A(s, 0))); return;
    case 0x10: case 0x12: {  // AddIntcHandler / AddDmacHandler(cause, handler, next, arg)
      auto& list = n == 0x10 ? g_intc : g_dmac;
      list.push_back({g_nextHandler, A(s, 0), A(s, 1), A(s, 3)});
      Log("kernel: %s handler %08X for cause %u", n == 0x10 ? "interrupt" : "DMA", A(s, 1), A(s, 0));
      Ret(s, g_nextHandler++);
      return;
    }
    case 0x11: case 0x13: {
      auto& list = n == 0x11 ? g_intc : g_dmac;
      list.erase(std::remove_if(list.begin(), list.end(), [&](const Handler& h) { return h.id == static_cast<int>(A(s, 1)); }), list.end());
      Ret(s, 0);
      return;
    }
    case 0x14: case 0x1A: g_intcMask |= 1u << A(s, 0); Ret(s, 1); return;      // EnableIntc
    case 0x15: case 0x1B: g_intcMask &= ~(1u << A(s, 0)); Ret(s, 1); return;   // DisableIntc
    case 0x16: case 0x1C: g_dmacStat |= 0x10000u << A(s, 0); Ret(s, 1); return;     // EnableDmac
    case 0x17: case 0x1D: g_dmacStat &= ~(0x10000u << A(s, 0)); Ret(s, 1); return;  // DisableDmac
    case 0x20: {  // CreateThread(param)
      const std::uint32_t p = A(s, 0);
      const int id = NewThread();
      Thread& t = *g_threads[id];
      t.used = true;
      t.status = kDormant;
      t.entry = Rd<std::uint32_t>(p + 4);
      t.stack = Rd<std::uint32_t>(p + 8);
      t.stack_size = Rd<std::uint32_t>(p + 12);
      t.gp = Rd<std::uint32_t>(p + 16);
      t.priority = static_cast<int>(Rd<std::uint32_t>(p + 20));
      Log("kernel: thread %d created (entry %08X, priority %d)", id, t.entry, t.priority);
      Ret(s, id);
      return;
    }
    case 0x21: if (Thread* t = thread(A(s, 0))) t->used = false; Ret(s, 0); return;
    case 0x22: {  // StartThread(id, arg)
      Thread* t = thread(A(s, 0));
      if (!t) { Ret(s, -1); return; }
      t->s = NativeState();
      t->s.pc = t->entry;
      t->s.gpr[4][0] = A(s, 1);
      t->s.gpr[28][0] = t->gp;
      t->s.gpr[29][0] = t->stack + t->stack_size - 0x20;
      t->s.gpr[31][0] = kReturn;
      t->status = kReady;
      t->wakeups = 0;
      if (!t->fiber) t->fiber = CreateFiber(1 << 20, &ThreadFiber, t);
      Ret(s, static_cast<int>(A(s, 0)));
      g_resched = true;
      return;
    }
    case 0x23: case 0x24:  // ExitThread / ExitDeleteThread
      if (g_current) {
        g_current->status = kDormant;
        if (n == 0x24) g_current->used = false;
        GiveUp();
      }
      return;
    case 0x29: case 0x2A: if (Thread* t = thread(A(s, 0) ? A(s, 0) : (g_current ? g_current->id : 0))) t->priority = static_cast<int>(A(s, 1)); Ret(s, 0); g_resched = true; return;
    case 0x2B: case 0x2C: Ret(s, 0); g_resched = true; return;  // RotateThreadReadyQueue
    case 0x2F: Ret(s, g_current ? g_current->id : 1); return;
    case 0x30: case 0x31: {  // ReferThreadStatus(id, info)
      Thread* t = thread(A(s, 0) ? A(s, 0) : (g_current ? g_current->id : 1));
      if (!t) { Ret(s, -1); return; }
      const int status = t == g_current ? kRun : t->status;
      if (const std::uint32_t p = A(s, 1)) {
        Wr<std::uint32_t>(p + 0, status);
        Wr<std::uint32_t>(p + 4, t->entry);
        Wr<std::uint32_t>(p + 8, t->stack);
        Wr<std::uint32_t>(p + 12, t->stack_size);
        Wr<std::uint32_t>(p + 16, t->gp);
        Wr<std::uint32_t>(p + 20, t->priority);
        Wr<std::uint32_t>(p + 24, t->priority);
      }
      Ret(s, status);
      return;
    }
    case 0x32:  // SleepThread
      Ret(s, g_current ? g_current->id : 0);
      if (g_current) {
        if (g_current->wakeups > 0) { --g_current->wakeups; return; }
        g_current->status = kWait;
        g_current->sleeping = true;
        GiveUp();
      }
      return;
    case 0x33: case 0x34: {  // WakeupThread
      Thread* t = thread(A(s, 0));
      if (!t) { Ret(s, -1); return; }
      if (t->status == kWait && t->sleeping) { t->sleeping = false; t->status = kReady; g_resched = true; }
      else ++t->wakeups;
      Ret(s, static_cast<int>(A(s, 0)));
      return;
    }
    case 0x37: case 0x38: if (Thread* t = thread(A(s, 0))) { t->status = kSuspend; if (t == g_current) GiveUp(); } Ret(s, 0); return;
    case 0x39: case 0x3A: if (Thread* t = thread(A(s, 0))) { if (t->status == kSuspend) t->status = kReady; g_resched = true; } Ret(s, 0); return;
    case 0x3C: {  // SetupThread(gp, stack, stack_size, args, root)
      std::uint32_t stack = A(s, 1), size = A(s, 2);
      if (stack == 0xFFFFFFFFu) stack = kNativeRamSize - size;  // at the top of memory, as on the console
      Thread& t = *g_threads[1];
      t.stack = stack;
      t.stack_size = size;
      t.gp = A(s, 0);
      Log("kernel: main thread set up (stack %08X + %X, gp %08X)", stack, size, t.gp);
      Ret(s, static_cast<std::int32_t>(stack + size));
      return;
    }
    case 0x3D: {  // SetupHeap(start, size)
      g_heapStart = A(s, 0);
      g_heapEnd = A(s, 1) == 0xFFFFFFFFu ? g_threads[1]->stack : A(s, 0) + A(s, 1);
      Log("kernel: heap %08X-%08X", g_heapStart, g_heapEnd);
      Ret(s, static_cast<std::int32_t>(g_heapEnd));
      return;
    }
    case 0x3E: Ret(s, static_cast<std::int32_t>(g_heapEnd)); return;  // EndOfHeap: the limit the game's sbrk (0028BA48) compares with
    case 0x40: {  // CreateSema(param)
      const std::uint32_t p = A(s, 0);
      int id = 0;
      for (std::size_t i = 1; i < g_semas.size(); ++i)
        if (!g_semas[i].used) id = static_cast<int>(i);
      if (!id) { g_semas.emplace_back(); id = static_cast<int>(g_semas.size() - 1); }
      g_semas[id] = Sema{true, static_cast<int>(Rd<std::uint32_t>(p + 8)), static_cast<int>(Rd<std::uint32_t>(p + 4)), {}};
      Ret(s, id);
      return;
    }
    case 0x41: if (Sema* sm = sema(A(s, 0))) { while (!sm->waiters.empty()) WakeFromSema(*sm); sm->used = false; } Ret(s, static_cast<int>(A(s, 0))); return;
    case 0x42: case 0x43: {  // SignalSema
      Sema* sm = sema(A(s, 0));
      if (!sm) { Ret(s, -1); return; }
      if (!sm->waiters.empty()) WakeFromSema(*sm);
      else ++sm->count;
      Ret(s, static_cast<int>(A(s, 0)));
      return;
    }
    case 0x44: {  // WaitSema
      Sema* sm = sema(A(s, 0));
      if (!sm) { Ret(s, -1); return; }
      Ret(s, static_cast<int>(A(s, 0)));
      if (sm->count > 0) { --sm->count; return; }
      if (!g_current) { LogOnce("waithandler", "kernel: WaitSema from a handler ignored"); return; }
      sm->waiters.push_back(g_current->id);
      g_current->wait_sema = static_cast<int>(A(s, 0));
      g_current->status = kWait;
      GiveUp();
      return;
    }
    case 0x45: case 0x46: {  // PollSema
      Sema* sm = sema(A(s, 0));
      if (!sm || sm->count <= 0) { Ret(s, -1); return; }
      --sm->count;
      Ret(s, static_cast<int>(A(s, 0)));
      return;
    }
    case 0x47: case 0x48: {  // ReferSemaStatus(id, info)
      Sema* sm = sema(A(s, 0));
      if (!sm) { Ret(s, -1); return; }
      Wr<std::uint32_t>(A(s, 1) + 0, sm->count);
      Wr<std::uint32_t>(A(s, 1) + 4, sm->max);
      Wr<std::uint32_t>(A(s, 1) + 12, static_cast<std::uint32_t>(sm->waiters.size()));
      Ret(s, 0);
      return;
    }
    case 0x74: {  // SetSyscall(number, function): the game's own system call
      const int num = static_cast<int>(A(s, 0));
      const std::uint32_t slot = 0x80002000u + 4u * static_cast<std::uint32_t>(num & 255);
      Ret(s, static_cast<std::int32_t>(Rd<std::uint32_t>(slot)));
      Wr<std::uint32_t>(slot, A(s, 1));
      Log("kernel: game system call %d installed at %08X", num, A(s, 1));
      return;
    }
    case 0x6F: {  // GetOsdConfigParam2(out, bytes, offset): all zero (no daylight saving, so the clock above holds)
      for (std::uint32_t k = 0, at = A(s, 0); k < A(s, 1) && k < 8; ++k, ++at) {  // (usually on the stack: maybe the scratchpad)
        if ((at >> 28) == 7) g_spr[at & 0x3FFF] = 0;
        else if (InRam(at, 1)) g_ram[Phys(at)] = 0;
      }
      Ret(s, 0);
      return;
    }
    case 0x4A: case 0x4B: {  // SetOsdConfigParam(in) / GetOsdConfigParam(out): the console's settings word
      // bits: 0 SPDIF, 1-2 screen type, 3 video output, 4 "Japanese language" flag (1 = not Japanese), 5-12 PS1 driver,
      // 13-15 version, 16-20 language (0 ja, 1 en, 2 fr, 3 es, 4 de, 5 it, 6 nl, 7 pt), 21-31 time zone.
      // Kept like a console's kernel keeps it: the game's library (0028B2D0) writes version 1 and reads it back to tell
      // an old console (whose kernel then needs a patch at 0x80074000) from a newer one. English. (This North American
      // game does not take its text language from here: its loader 0021E0D0 picks LANGUAGES\FE_*.BIN from the table at
      // 0031C168 - 0 en, 1 fr, 2 de, 3 it, 4 es, 5 sv - by an index it keeps itself; what sets it is not found yet.)
      static std::uint32_t config = (1u << 16) | (1u << 13) | (1u << 4);
      if (InRam(A(s, 0), 4)) {
        if (n == 0x4A) config = Rd<std::uint32_t>(A(s, 0));
        else Wr<std::uint32_t>(A(s, 0), config);
      }
      Ret(s, 0);
      return;
    }
    case 0x7C: Ret(s, -1); return;  // Deci2Call: no debugger attached
    case 0x64: case 0x68: Ret(s, 0); return;  // FlushCache: nothing to flush in translated code
    case 0x70: Ret(s, static_cast<std::int32_t>(g_hw[0x12001010])); return;  // GsGetIMR
    case 0x71: g_hw[0x12001010] = A(s, 0); Ret(s, 0); return;                 // GsPutIMR
    case 0x73: g_vsyncFlag1 = A(s, 0); g_vsyncFlag2 = A(s, 1); return;        // SetVSyncFlag
    case 0x76: Ret(s, -1); return;  // SifDmaStat: transfer finished
    case 0x77: {  // SifSetDma(list of {EE source, IOP destination, bytes, attributes}, count): accepted
      for (std::uint32_t k = 0, list = A(s, 0); k < A(s, 1) && k < 32; ++k)  // (libpad's actuator data travels this way)
      {
        const std::uint32_t at = list + k * 16;  // (the list is on the scratchpad stack or in main memory)
        if ((at >> 28) == 7) PadActDma(*reinterpret_cast<const std::uint32_t*>(g_spr + (at & 0x3FF0)));
        else if (InRam(at, 16)) PadActDma(Rd<std::uint32_t>(at));
      }
      static const bool sifLog = std::getenv("HP2_SIF_LOG") != nullptr;  // development: every transfer
      if (sifLog)
        for (std::uint32_t k = 0, list = A(s, 0); k < A(s, 1) && k < 32; ++k) {
          const std::uint32_t at = list + k * 16;  // main memory or scratchpad
          const std::uint32_t* t = reinterpret_cast<const std::uint32_t*>(
              (at >> 28) == 7 ? g_spr + (at & 0x3FF0) : Phys(at) + 16 <= kNativeRamSize ? g_ram + Phys(at) : nullptr);
          if (!t) break;
          Log("sif: vblank %llu dma %08X -> IOP %08X, %u bytes, attr %X", static_cast<unsigned long long>(g_vblanks), t[0], t[1], t[2], t[3]);
        }
      Ret(s, 1);
      return;
    }
    case 0x78: return;              // SifSetDChain
    case 0x79: g_hw[0xF0000000u + A(s, 0)] = A(s, 1); Ret(s, 0); return;  // SifSetReg
    case 0x7A: Ret(s, A(s, 0) == 4 ? 0x00060000 : static_cast<std::int32_t>(g_hw[0xF0000000u + A(s, 0)])); return;  // SifGetReg
    case 0x7F: Ret(s, kNativeRamSize); return;  // GetMemorySize
    default:
      LogOnce("sys" + std::to_string(n), "kernel: service %d (0x%02X) is not implemented yet (a0 %08X a1 %08X); 0 returned", raw,
              n, A(s, 0), A(s, 1));
      Ret(s, 0);
      return;
  }
}

// ---- I/O processor services (host services at the library's RPC functions, ADR 0011) ----
bool g_profile = true;

// ---- the disc (R2b): the owner's ROM folder as an ISO 9660 disc, read through the project's own virtual disc ----
std::shared_ptr<hp2::VirtualDisc> g_disc;
bool DiscRead(std::uint64_t offset, void* out, std::uint64_t count) {
  if (!g_disc) return false;
  const stall::Scope hold(stall::Site::GameDisc, t_gameThread);
  const std::uint64_t t0 = __rdtsc();
  struct Timer {  // (the audio feeder thread reads too: its time counts as well, it is a different thread's wait)
    std::uint64_t t0;
    ~Timer() { perf::Add(perf::g.discBlocked, __rdtsc() - t0); }
  } timer{t0};
  try {
    return g_disc->Read(offset, out, count) == count;
  } catch (const std::exception&) {
    return false;
  }
}
// ---- movie sound -------------------------------------------------------------------------------------------------------
// The game decodes its AVI movies (video "mv30", sound in "##wb" chunks) on the EE and hands the sound to its IOP sound
// library through a callback object the I/O side calls back into; the native streamer has no such side. Instead, when the
// game starts a movie's sound (stream 0 opened on sector 0 with size 0x7FFFFFFF, then command 01), the runtime plays the
// sound chunks of the AVI the game last started reading: PS-ADPCM, stereo, left and right alternating in 0x8000-byte blocks
// (the EA logo's track is 5 x 0x10000 bytes), at the pitch the game sets.
std::uint32_t g_aviLsn = 0;
bool g_musicIsMovie = false;  // the music channel plays a movie's sound
std::uint32_t g_movieLsn = 0;  // the AVI of the movie playing, latched when it starts (a later read of another AVI does not change it)
int g_movieCount = 0;         // movies started (each one's number tells the window a new picture to fit)  // first sector of the AVI file the game last read the start of (game thread)
std::mutex g_movieMutex;
std::vector<std::pair<std::uint64_t, std::uint32_t>> g_movieChunks;  // disc offset and size of each sound chunk, in order
std::vector<std::uint64_t> g_movieStarts;                            // offset of each chunk in the joined sound
// C3: which track and cars the game reads, by the first sector of their files on the disc (race_log.h).
racelog::Tracker g_race;
struct DiscName {
  std::uint32_t end = 0;  // first sector after the file
  bool car = false;
  std::string name;
};
std::map<std::uint32_t, DiscName> g_discNames;
void NoteDiscName(std::uint32_t lsn) {
  auto it = g_discNames.upper_bound(lsn);
  if (it != g_discNames.begin() && lsn < (--it)->second.end) g_race.File(it->second.car, it->second.name);
}
void NoteDiscRead(std::uint32_t lsn, const std::uint8_t* data) {
  NoteDiscName(lsn);
  if (std::memcmp(data, "RIFF", 4) == 0 && std::memcmp(data + 8, "AVI ", 4) == 0) {
    g_aviLsn = lsn;
    std::uint32_t w = 0, h = 0;
    if (std::memcmp(data + 12, "LIST", 4) == 0 && std::memcmp(data + 20, "hdrl", 4) == 0 && std::memcmp(data + 24, "avih", 4) == 0) {
      std::memcpy(&w, data + 64, 4);
      std::memcpy(&h, data + 68, 4);
    }
    Log("avi: sector %u video %ux%u", lsn, w, h);
  }
}
// Reads the joined sound of the current movie (the mixer's reader: its feeder thread).
bool MovieRead(std::uint64_t offset, void* out, std::uint64_t count) {
  std::lock_guard<std::mutex> lock(g_movieMutex);
  std::uint8_t* dst = static_cast<std::uint8_t*>(out);
  auto it = std::upper_bound(g_movieStarts.begin(), g_movieStarts.end(), offset);
  if (it == g_movieStarts.begin()) return false;
  for (std::size_t k = static_cast<std::size_t>(it - g_movieStarts.begin()) - 1; count > 0 && k < g_movieChunks.size(); ++k) {
    const std::uint64_t within = offset - g_movieStarts[k];
    const std::uint64_t n = std::min<std::uint64_t>(count, g_movieChunks[k].second - within);
    if (!DiscRead(g_movieChunks[k].first + within, dst, n)) return false;
    dst += n;
    offset += n;
    count -= n;
  }
  if (count > 0) std::memset(dst, 0, count);  // past the end: silence
  return true;
}
// Indexes the sound chunks of the AVI at `lsn` (from its idx1 index). Returns the joined sound's size, 0 if none.
std::uint32_t MovieIndex(std::uint32_t lsn) {
  const std::uint64_t base = lsn * 2048ull;
  std::uint8_t head[12] = {};
  if (!lsn || !DiscRead(base, head, 12) || std::memcmp(head, "RIFF", 4) != 0) return 0;
  std::uint32_t riff = 0;
  std::memcpy(&riff, head + 4, 4);
  // top-level chunks after "AVI ": LIST hdrl, LIST movi, idx1
  std::uint64_t at = 12, movi = 0, idx = 0;
  std::uint32_t idxSize = 0;
  while (at + 12 <= riff + 8ull) {
    std::uint8_t h[12] = {};
    if (!DiscRead(base + at, h, 12)) return 0;
    std::uint32_t size = 0;
    std::memcpy(&size, h + 4, 4);
    if (std::memcmp(h, "LIST", 4) == 0 && std::memcmp(h + 8, "movi", 4) == 0) movi = at + 8;  // idx1 offsets count from here
    if (std::memcmp(h, "idx1", 4) == 0) {
      idx = at + 8;
      idxSize = size;
    }
    at += 8ull + size + (size & 1);
  }
  if (!movi || !idx || idxSize < 16 || idxSize > 0x1000000) return 0;
  std::vector<std::uint8_t> entries(idxSize);
  if (!DiscRead(base + idx, entries.data(), idxSize)) return 0;
  std::vector<std::pair<std::uint64_t, std::uint32_t>> chunks;
  std::vector<std::uint64_t> starts;
  std::uint64_t total = 0;
  for (std::uint32_t e = 0; e + 16 <= idxSize; e += 16) {
    if (entries[e + 2] != 'w' || entries[e + 3] != 'b') continue;  // "##wb": sound
    std::uint32_t offset = 0, size = 0;
    std::memcpy(&offset, &entries[e + 8], 4);
    std::memcpy(&size, &entries[e + 12], 4);
    if (!size) continue;
    chunks.emplace_back(base + movi + offset + 8, size);  // (an idx1 offset points at the chunk's header)
    starts.push_back(total);
    total += size;
  }
  std::lock_guard<std::mutex> lock(g_movieMutex);
  g_movieChunks = std::move(chunks);
  g_movieStarts = std::move(starts);
  return static_cast<std::uint32_t>(std::min<std::uint64_t>(total, 0x7FFFFFF0u));
}

// Finds a file by its path ("cdrom:\NFSHP2\FILE.BIN;1"): first sector and size.
bool DiscFind(std::string path, std::uint32_t& lsn, std::uint32_t& size) {
  if (const auto colon = path.find(':'); colon != std::string::npos) path.erase(0, colon + 1);
  std::vector<std::string> parts;
  std::string part;
  for (char c : path + "\\") {
    if (c == '\\' || c == '/') {
      if (!part.empty()) {
        if (const auto semi = part.find(';'); semi != std::string::npos) part.erase(semi);
        parts.push_back(part);
        part.clear();
      }
    } else {
      part += c;
    }
  }
  std::uint8_t sector[2048];
  if (!DiscRead(16 * 2048ull, sector, 2048)) return false;
  auto le32 = [](const std::uint8_t* p) { return static_cast<std::uint32_t>(p[0] | p[1] << 8 | p[2] << 16 | static_cast<std::uint32_t>(p[3]) << 24); };
  lsn = le32(sector + 156 + 2);
  size = le32(sector + 156 + 10);
  for (std::size_t k = 0; k < parts.size(); ++k) {
    std::vector<std::uint8_t> dir(size);
    if (!DiscRead(lsn * 2048ull, dir.data(), size)) return false;
    bool found = false;
    for (std::size_t o = 0; o < dir.size();) {
      const std::uint8_t len = dir[o];
      if (len == 0) {  // records do not cross sectors
        o = (o / 2048 + 1) * 2048;
        continue;
      }
      std::string name(reinterpret_cast<const char*>(&dir[o + 33]), dir[o + 32]);
      if (const auto semi = name.find(';'); semi != std::string::npos) name.erase(semi);
      if (name.size() == parts[k].size() &&
          std::equal(name.begin(), name.end(), parts[k].begin(), [](char a, char b) { return toupper(a) == toupper(b); })) {
        lsn = le32(&dir[o + 2]);
        size = le32(&dir[o + 10]);
        found = true;
        break;
      }
      o += len;
    }
    if (!found) return false;
  }
  return !parts.empty();
}
// Finds the track and car files in the disc's Z fileset (NFSHP2\ZDIR.BIN: hash, sector in ZZDATA.BIN, bytes; 12 bytes each).
void IndexDiscNames() {
  std::uint32_t dirLsn = 0, dirSize = 0, dataLsn = 0, dataSize = 0;
  if (!DiscFind("NFSHP2\\ZDIR.BIN", dirLsn, dirSize) || !DiscFind("NFSHP2\\ZZDATA.BIN", dataLsn, dataSize) || dirSize < 12 || dirSize > 0x100000) return;
  std::vector<std::uint8_t> dir(dirSize);
  if (!DiscRead(dirLsn * 2048ull, dir.data(), dirSize)) return;
  std::unordered_map<std::uint32_t, racelog::Named> names;
  for (racelog::Named& n : racelog::NamedFiles()) names.emplace(n.hash, std::move(n));
  for (std::size_t o = 0; o + 12 <= dir.size(); o += 12) {
    std::uint32_t r[3];
    std::memcpy(r, &dir[o], 12);
    const auto it = names.find(r[0]);
    if (it != names.end() && r[2]) g_discNames[dataLsn + r[1]] = {dataLsn + r[1] + (r[2] + 2047) / 2048, it->second.car, it->second.name};
  }
}
struct OpenFile {
  std::uint32_t lsn = 0, size = 0, pos = 0;
};
std::map<int, OpenFile> g_files;
std::uint64_t g_discReads = 0;
int g_nextFd = 3;
int FileOpen(std::uint32_t path_address) {
  const std::string path = GuestString(path_address, 300);
  OpenFile f;
  if (!DiscFind(path, f.lsn, f.size)) {
    Log("io: sceOpen(\"%s\") - not on the disc", path.c_str());
    return -2;
  }
  Log("io: sceOpen(\"%s\") -> fd %d (sector %u, %u bytes)", path.c_str(), g_nextFd, f.lsn, f.size);
  g_files[g_nextFd] = f;
  return g_nextFd++;
}
int FileSeek(int fd, std::int32_t offset, int whence) {
  const auto it = g_files.find(fd);
  if (it == g_files.end()) return -9;
  OpenFile& f = it->second;
  const std::int64_t base = whence == 0 ? 0 : whence == 1 ? f.pos : f.size;
  f.pos = static_cast<std::uint32_t>(std::clamp<std::int64_t>(base + offset, 0, f.size));
  return static_cast<int>(f.pos);
}
int FileRead(int fd, std::uint32_t buffer, std::uint32_t size) {
  const auto it = g_files.find(fd);
  if (it == g_files.end()) return -9;
  OpenFile& f = it->second;
  const std::uint32_t n = std::min(size, f.size - f.pos);
  if (n == 0 || !InRam(buffer, n)) return 0;
  if (!DiscRead(f.lsn * 2048ull + f.pos, g_ram + Phys(buffer), n)) return -5;
  NoteDiscName(f.lsn + f.pos / 2048);
  f.pos += n;
  return static_cast<int>(n);
}

// EA's streamer (IOP server 00012345, function 0): a batch of 16-bit commands [count][id, nargs, args...]... in,
// a status block out. Modelled from the reference core's traffic (docs/recomp-analysis.md section 18) and the game's own
// commands (HP2_STREAMER_LOG=1 logs every one): word 1 counts the batches, word 2 is -1, word 4 holds the result of the last
// command 0x0E ((a0 << 16) | a1) and, once command 0x34 has been seen, words 66-70 describe two buffers.
// Reply: word 0 = N entries, then 6 words each (parsed by the game at 0026B8C0): e1 = volume << 16 | voice << 10 |
// slot << 4 | buffer half << 2 | error, e2 = SPU play address, e3 bit 31 = playing, e4 = link byte, e5 = SPU buffer base,
// e6 = buffer wraps << 16; the words above follow at 6N + 1. The slot indexes the game's table of 48 voice states
// (0x322C20): a slot missing from a reply is free again. Slots 0-1 are the music's channels, 2 the speech channel, and a
// sound effect's slot is its SPU voice: effects missing from the reply were keyed off and restarted every 4 refreshes,
// the radio phrases restarted every 4 refreshes and the music player skipped to the next track every frame.
// Commands (stream = the word after nargs):
//   1E [stream, LSN hi, lo, file size hi, lo, 1, offset hi, lo]  opens a disc file on a stream
//   34 [stream, 0, SPU address hi, lo, bytes hi, lo]              copies the stream file's next bytes into sound memory
//                                                                 (the sound banks: 14 + 44 samples in the menus, ~90 in races)
//   1C [sample, SPU address hi, lo]                               a sample's start in sound memory
//   00 [sample, voice, left, right, pitch, ...]                   sets a voice up (volumes 0..0x3FFF, pitch 0x1000 = 48 kHz)
//   18, 19 [voice]                                                key on (18: effects the game keeps up, 19: one-shots)
//   04 [voice] key off; 03 [voice, pitch]; CB [voice, left, right, 6] volumes
//   29 [stream, offset hi, lo, length hi, lo]                     the part of the file to play
//   01 [stream, voice, volume, ?, pitch, ...]                     plays it: stream 0 = music (PS-ADPCM stereo, left and right
//                                                                 alternate in 0x8000-byte blocks), streams 2-5 = speech
//                                                                 (mono VAG clips, 24 kHz) on channel 2
//   2C [0x100 | stream, voice, ...]                               the music's second voice
//   1B [channel, count, (stream, length hi, lo, offset hi, lo) x count]  clips that follow on the channel (radio phrases)
//   05 [stream]                                                   stops a channel
// audio.cpp plays all of it. Without an audio device music and speech advance in game time and effects are not reported.
struct StreamerChannel {
  bool active = false, audioStarted = false;
  std::uint64_t start = 0, durationVblanks = 0, pausedAt = 0;  // pausedAt: the voices' pitch went to 0 (the pause menu)
  std::uint16_t voice[2] = {0x2E, 0x2F}, volume = 0x3FFF;
  std::uint32_t rate = 32332, bytes = 0;
  // a start skipped for lack of audio (turbo): kept so it can begin once the sound is on
  bool pending = false;
  std::uint64_t pendAddr = 0;
  std::uint32_t pendLength = 0;
  std::uint16_t pendPitch = 0, pendVolume = 0;
} g_music, g_speech;
struct StreamerFile { std::uint32_t lsn = 0, size = 0, pos = 0, offset = 0, length = 0; } g_streamFile[8];
void StartPendingMenuMusic() {
  StreamerChannel& ch = g_music;
  if (!ch.pending || !audio::Available()) return;
  ch.pending = false;
  if (!ch.active) return;
  // from the start of the stream (the menu music begins at the title, so the lost time is small); the game's view is unchanged
  audio::StreamStart(0, &DiscRead, ch.pendAddr, ch.pendLength, 2, 0x8000u, ch.pendPitch, ch.pendVolume, ch.pendVolume);
  ch.audioStarted = true;
  Log("streamer: menu music started late (audio on after turbo)");
}
std::uint32_t g_sampleAddress[512];
std::uint64_t VblanksFor(std::uint32_t bytes, std::uint32_t rate) {  // PS-ADPCM bytes of one channel at `rate` Hz
  return static_cast<std::uint64_t>(bytes) / 16 * 28 * 60000 / 1001 / std::max<std::uint32_t>(rate, 1);
}
void StreamerService(std::uint32_t send, std::uint32_t recv) {
  static std::uint32_t batch = 0, result = 0, buf = 0;
  static bool have34 = false;
  // Speech fixes (29 length fallback, 1B starting speech, empty clips end at once): on by default (the Select Car narrator needs them);
  // HP2_STREAMER_FIX=0 turns them off.
  static const bool streamerFix = !std::getenv("HP2_STREAMER_FIX") || std::atoi(std::getenv("HP2_STREAMER_FIX")) != 0;
  const auto voiceStream = [](std::uint32_t v) {  // voices of the music and speech channels while they play
    return (g_music.active && (v == g_music.voice[0] || v == g_music.voice[1])) || (g_speech.active && v == g_speech.voice[0]);
  };
  const std::uint16_t* c = reinterpret_cast<const std::uint16_t*>(g_ram + Phys(send));
  std::uint32_t i = 1;
  for (std::uint32_t n = c[0]; n > 0 && i + 1 < 4096; --n) {
    const std::uint16_t id = c[i], na = c[i + 1];
    if (i + 2u + na > 4096) break;
    const std::uint16_t s = na > 0 ? c[i + 2] : 0;
    const auto word = [&](std::uint32_t k) { return (static_cast<std::uint32_t>(c[i + k]) << 16) | c[i + k + 1]; };
    switch (id) {
      case 0x0E:
        if (na >= 2) result = word(2);
        break;
      case 0x34:
        if (na >= 6 && s < 8) {  // [stream, 0, SPU address hi, lo, bytes hi, lo]
          if (!have34) {
            have34 = true;
            buf = word(2);
          }
          StreamerFile& f = g_streamFile[s];
          const std::uint32_t bytes = std::min<std::uint32_t>(word(6), 0x200000), at = word(4);
          if (f.lsn && bytes) {
            std::vector<std::uint8_t> data(bytes);
            if (DiscRead(f.lsn * 2048ull + f.pos, data.data(), bytes)) audio::SpuWrite(at, data.data(), bytes);
#ifdef HP2_AUTOPILOT
            if (g_lockstep) g_vvoices->Write(at, data.data(), bytes);
#endif
          }
          f.pos += bytes;
        }
        break;
      case 0x1E:
        if (na >= 8 && s < 8) g_streamFile[s] = {word(3), word(5), word(8), word(8), word(5) > word(8) ? word(5) - word(8) : 0};
        break;
      case 0x29:
        if (na >= 5 && s < 8) {
          StreamerFile& f = g_streamFile[s];
          f.offset = word(3);
          f.length = word(5);
          // no length given (the narrator): the rest of the file command 1E opened, the clip's end flag stops it (streamer_speech.h)
          if (streamerFix) f.length = speech::ClipLength(f.lsn, f.size, f.offset, f.length);
        }
        break;
      case 0x1C:
        if (na >= 3 && s < 512) g_sampleAddress[s] = word(3);
        break;
      case 0x00:
        if (na >= 6 && s < 512 && c[i + 3] < 48) {
          audio::VoiceSetup(c[i + 3], g_sampleAddress[s], c[i + 6], c[i + 4], c[i + 5]);
#ifdef HP2_AUTOPILOT
          if (g_lockstep) g_vvoices->Setup(c[i + 3], g_sampleAddress[s], c[i + 6]);
#endif
        }
        break;
      case 0x18: case 0x19:
        if (na >= 1 && s < 48 && !voiceStream(s)) {
          audio::VoiceKeyOn(s);
#ifdef HP2_AUTOPILOT
          if (g_lockstep) g_vvoices->KeyOn(s);
#endif
        }
        break;
      case 0x04:
        if (na >= 1 && s < 48 && !voiceStream(s)) {
          audio::VoiceKeyOff(s);
#ifdef HP2_AUTOPILOT
          if (g_lockstep) g_vvoices->KeyOff(s);
#endif
        }
        break;
      case 0x03:
        if (na >= 2 && s < 48 && !voiceStream(s)) {
          audio::VoicePitch(s, c[i + 3]);
#ifdef HP2_AUTOPILOT
          if (g_lockstep) g_vvoices->Pitch(s, c[i + 3]);
#endif
        } else if (na >= 2 && s < 48) {  // a stream's voice: the pause menu sets the pitch to 0 and back (the song must
          // stop where it is, or it ends early and the game moves to the next one)
          const bool music = g_music.active && (s == g_music.voice[0] || s == g_music.voice[1]);
          StreamerChannel& ch = music ? g_music : g_speech;
          if (c[i + 3] == 0 && !ch.pausedAt) ch.pausedAt = g_vblanks;
          if (c[i + 3] != 0 && ch.pausedAt) {
            ch.start += g_vblanks - ch.pausedAt;  // (the game-time duration of a stream without audio stops too)
            ch.pausedAt = 0;
          }
          audio::StreamPitch(music ? 0 : 2, c[i + 3]);
        }
        break;
      case 0xCB:
        if (na >= 3 && s < 48 && !voiceStream(s)) {
          audio::VoiceVolume(s, c[i + 3], c[i + 4]);
        } else if (na >= 3 && s < 48) {  // a stream's voice: the music's left voice sets its left side (the game pans it hard
          // left: [volume, 4]), the right voice its right side ([4, volume]); the speech voice both sides
          if (g_music.active && s == g_music.voice[0]) audio::StreamVolume(0, c[i + 3], -1);
          else if (g_music.active && s == g_music.voice[1]) audio::StreamVolume(0, -1, c[i + 4]);
          else audio::StreamVolume(2, c[i + 3], c[i + 4]);
        }
        break;
      case 0x01:
        if (na >= 5 && s < 8) {
          const StreamerFile& f = g_streamFile[s];
          StreamerChannel& ch = s == 0 ? g_music : g_speech;
          ch.active = true;
          ch.start = g_vblanks;
          ch.pausedAt = 0;
          ch.voice[0] = c[i + 3] & 0x3F;
          ch.volume = c[i + 4];
          if (s == 0 && ch.voice[0] == 0x2E) g_menuMusic = true;
          ch.rate = std::max<std::uint32_t>(static_cast<std::uint32_t>(c[i + 6]) * 48000u / 4096u, 4000);
          ch.bytes = f.length;
          ch.durationVblanks = f.length ? VblanksFor(s == 0 ? f.length / 2 : f.length, ch.rate) : ~0ull;
          if (streamerFix && speech::ClipHasNothing(s == 0, f.lsn, f.length)) ch.durationVblanks = 0;  // (never hold the speech channel for ever)
          const bool movie = s == 0 && f.lsn == 0 && f.size == 0x7FFFFFFFu;  // a movie's sound (see MovieRead)
          if (s == 0) g_musicIsMovie = movie;
          if (movie) {
            ++g_movieCount;
            g_movieLsn = g_aviLsn;
          }
          if (movie && audio::Available()) {
            const std::uint32_t bytes = MovieIndex(g_aviLsn);
            Log("streamer: vblank %llu movie sound: AVI at sector %u, %u bytes", static_cast<unsigned long long>(g_vblanks), g_aviLsn, bytes);
            ch.audioStarted = bytes != 0;
#ifdef HP2_AUTOPILOT
            if (g_lockstep && bytes) ch.durationVblanks = VblanksFor(bytes / 2, ch.rate);
#endif
            if (bytes) audio::StreamStart(0, &MovieRead, 0, bytes, 2, 0x8000u, c[i + 6], c[i + 4], c[i + 4]);
            break;
          }
          ch.audioStarted = audio::Available() && f.lsn && f.length;
          if (ch.audioStarted)
            audio::StreamStart(s == 0 ? 0 : 2, &DiscRead, f.lsn * 2048ull + f.offset, f.length, s == 0 ? 2 : 1, 0x8000u, c[i + 6],
                               c[i + 4], s == 0 ? c[i + 4] : c[i + 5]);
          ch.pending = false;
          if (s == 0 && ch.voice[0] == 0x2E && !ch.audioStarted) {
            Log("streamer: menu music not started: audio=%d lsn=%u length=%u turbo=%.1f", audio::Available() ? 1 : 0, f.lsn, f.length, g_turbo);
            if (!audio::Available() && f.lsn && f.length) {
              ch.pending = true;
              ch.pendAddr = f.lsn * 2048ull + f.offset;
              ch.pendLength = f.length;
              ch.pendPitch = static_cast<std::uint16_t>(c[i + 6]);
              ch.pendVolume = static_cast<std::uint16_t>(c[i + 4]);
            }
          }
        }
        break;
      case 0x2C:
        if (na >= 2 && (s & 0xFF) == 0) g_music.voice[1] = c[i + 3] & 0x3F;
        break;
      case 0x1B:
        if (na >= 2 && s == 2 && g_speech.active) {
          speech::Clip clips[16];
          for (int k = 0, m = speech::ParseClips(c + i, na, clips, 16); k < m; ++k) {
            const std::uint32_t st = clips[k].stream, len = clips[k].length, off = clips[k].offset;
            if (g_speech.audioStarted && g_streamFile[st].lsn) audio::StreamQueue(2, g_streamFile[st].lsn * 2048ull + off, len);
            g_speech.durationVblanks += VblanksFor(len, g_speech.rate);
          }
        } else if (streamerFix && na >= 2 && s >= 2 && s <= 5 && !g_speech.active && audio::Available()) {
          // HP2_STREAMER_FIX=1: a phrase queued while no speech plays (vehicle select's narrator): the first clip starts channel 2
          // (24 kHz mono, its own voice marker 0x3F: never a music voice), the others follow it
          bool first = true;
          speech::Clip clips[16];
          for (int k = 0, m = speech::ParseClips(c + i, na, clips, 16); k < m; ++k) {
            const std::uint32_t st = clips[k].stream, len = clips[k].length, off = clips[k].offset;
            if (!g_streamFile[st].lsn || !len) continue;
            const std::uint64_t base = g_streamFile[st].lsn * 2048ull + off;
            if (first) {
              first = false;
              g_speech.active = true;
              g_speech.start = g_vblanks;
              g_speech.pausedAt = 0;
              g_speech.voice[0] = 0x3F;
              g_speech.rate = 24000;
              g_speech.durationVblanks = 0;
              g_speech.audioStarted = true;
              audio::StreamStart(2, &DiscRead, base, len, 1, 0x8000u, 2048, g_speech.volume, g_speech.volume);
            } else {
              audio::StreamQueue(2, base, len);
            }
            g_speech.durationVblanks += VblanksFor(len, g_speech.rate);
          }
        }
        break;
      case 0x05:
        if (na >= 1 && (s == 0 || s == 2 || (s >= 3 && s <= 5))) {  // (3..5: the other speech streams, which share channel 2)
          StreamerChannel& ch = s == 0 ? g_music : g_speech;
          ch.active = false;
          audio::StreamStop(s >= 3 ? 2 : s);
        }
        break;
      default: {
        static bool seen[65536];  // every command id nothing handles, logged once (whatever HP2_STREAMER_LOG says)
        if (!seen[id]) {
          seen[id] = true;
          Log("streamer: unhandled cmd %02X stream %u nargs %u", id, s, na);
        }
        break;
      }
    }
    static const int allCommands = std::getenv("HP2_STREAMER_LOG") ? std::atoi(std::getenv("HP2_STREAMER_LOG")) : 0;  // development: 1 every command but the frequent 09 and 0E, 2 all
    // (song starts and the music's pauses are always logged: a skipped song late in a session must still show)
    const bool always = id == 0x01 || (id == 0x03 && na >= 2 && (s == g_music.voice[0] || s == g_music.voice[1]));
    if (allCommands ? (allCommands > 1 || (id != 0x0E && id != 0x09)) : (always || id == 0x05 || id == 0x1E || id == 0x29 || id == 0x2C || id == 0x1B)) {
      static int logged = 0, loggedAlways = 0;
      if (always && !allCommands ? loggedAlways++ < 20000 : logged++ < (allCommands ? 200000 : 400)) {
        char args[128] = {};
        for (std::uint32_t k = 1, p = 0; k < na && k < 16 && p + 6 < sizeof args; ++k) p += static_cast<std::uint32_t>(snprintf(args + p, sizeof args - p, " %04X", c[i + 2 + k]));
        Log("streamer: vblank %llu cmd %02X stream %u args%s", static_cast<unsigned long long>(g_vblanks), id, s, args);
      }
    }
    i += 2u + na;
  }
  gs::SetFullScreenMovie(g_music.active && g_musicIsMovie ? g_movieCount : 0, g_movieLsn);  // (the window fills the screen with it)
  std::uint32_t* w = reinterpret_cast<std::uint32_t*>(g_ram + Phys(recv));
  std::uint32_t entries = 0;
  const auto entry = [&](std::uint32_t slot, std::uint32_t voice, std::uint32_t pos, std::uint32_t wraps, std::uint32_t base,
                         std::uint32_t at, bool first) {
    std::uint32_t* e = w + 1 + entries * 6;
    e[0] = 0x7FFF0000u | ((voice & 0x3F) << 10) | ((slot & 0x3F) << 4) | (pos >= 0x8000 ? 4u : 0u);
    e[1] = at;
    e[2] = first ? 0x80000000u : 0;
    e[3] = 0;
    e[4] = base;
    e[5] = first ? wraps << 16 : 0;
    ++entries;
  };
  for (int k = 0; k < 2; ++k) {  // music (slots 0 and 1) and speech (slot 2)
    StreamerChannel& ch = k == 0 ? g_music : g_speech;
    if (ch.active && !ch.pausedAt &&
        (ch.audioStarted && !g_lockstep ? !audio::StreamPlaying(k == 0 ? 0 : 2) : g_vblanks - ch.start >= ch.durationVblanks)) {
      ch.active = false;  // it ended: the slot leaves the reply
      static int logged = 0;
      if (logged++ < 20000) Log("streamer: vblank %llu %s ended", static_cast<unsigned long long>(g_vblanks), k == 0 ? "music" : "speech");
    }
    if (!ch.active) continue;
    const std::uint64_t bytes = ch.audioStarted && !g_lockstep ? audio::StreamFramesPlayed(k == 0 ? 0 : 2) * 16 / 28  // per voice, PS-ADPCM bytes
                                                : ((ch.pausedAt ? ch.pausedAt : g_vblanks) - ch.start) * ch.rate * 16 / 28 * 1001 / 60000;
    const std::uint32_t pos = static_cast<std::uint32_t>(bytes & 0xFFFF), wraps = static_cast<std::uint32_t>(bytes >> 16);
    if (k == 0) {
      for (std::uint32_t c2 = 0; c2 < 2; ++c2) {
        const std::uint32_t base = 0x5010u + c2 * 0x10000u;
        entry(c2, ch.voice[c2], pos, wraps, base, base + pos, c2 == 0);
      }
    } else {
      entry(2, ch.voice[0], pos, wraps, 0x25010u, 0x25010u + pos, true);
    }
  }
  for (std::uint32_t v = 0; v < 48 && entries < 60; ++v) {  // sound effects: slot = voice
    std::uint32_t at = 0, start = 0;
    bool playing = !voiceStream(v) && audio::VoicePlaying(static_cast<int>(v), &at, &start);
#ifdef HP2_AUTOPILOT
    if (g_lockstep) playing = !voiceStream(v) && g_vvoices->Playing(static_cast<int>(v), &at, &start);
#endif
    if (playing) entry(v, v, 0, 0, start, at, true);
  }
  w[0] = entries;
  const std::uint32_t t = 1 + entries * 6;  // first word after the entries
  w[t] = ++batch;
  w[t + 1] = 0xFFFFFFFFu;
  w[t + 3] = result;
  if (have34) {
    w[t + 65] = 2;
    w[t + 66] = 3;
    w[t + 67] = buf;
    w[t + 69] = buf + 0x20000;
  }
}
// ---- pad (libpad's RPC server 80000100): the I/O side keeps a pad data area in the game's memory up to date -------------
struct PadPort { std::uint32_t address = 0; int type = 0; } g_pad[2];  // type 0: 0x40-byte structs, 1: 0x80-byte structs, 2: extended layout
std::uint16_t g_padButtons = 0xFFFF;                                   // 0 = pressed
std::uint16_t g_padButtons2 = 0xFFFF;                                  // the same for the second port (pad_ports.h)
std::uint8_t g_padAxes[4] = {0x7F, 0x7F, 0x7F, 0x7F};                  // right x, right y, left x, left y
std::uint8_t g_padPressure[16] = {};                                    // per bit of g_padButtons: 0..255 while pressed
std::uint64_t g_padOpens = 0;
// Actuators (vibration). libpad (padman 4.3 era) asks the pad area: scePadInfoAct (0x002824C8) needs the "ok" byte 1, byte 0x64 >= 2 and
// answers byte 0x6A (actuator count, -1 = all) or the per-actuator info at 0x30 + 4 * n. scePadSetActAlign is RPC 8 on the pad service
// (bytes 12..17 = which actuator each data byte drives), scePadSetActDirect writes six bytes at +12 of its 32-byte command block
// (0x00336C40 + port * 128 + slot * 32, flag at +4 = 1, length at +8 = 6) and DMAs the block to the I/O side (SifSetDma, syscall 0x77).
std::uint8_t g_padActAlign[2][6] = {{0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF}, {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF}};
std::uint8_t g_padActData[2][6] = {};
constexpr std::uint32_t kPadCmdBlocks = 0x00336C40;
void PadActDma(std::uint32_t src) {  // an EE -> IOP DMA whose source may be a pad command block: remember the actuator data
  if (src < kPadCmdBlocks || src >= kPadCmdBlocks + 0x100) return;
  const std::uint32_t port = (src - kPadCmdBlocks) >> 7, slot = ((src - kPadCmdBlocks) >> 5) & 3;
  if (slot != 0 || port > 1 || !InRam(src, 32)) return;
  const std::uint8_t* b = g_ram + Phys(src);
  std::uint32_t flag, len;
  memcpy(&flag, b + 4, 4);
  memcpy(&len, b + 8, 4);
  if (flag != 1 || len != 6) return;
  static const bool log = std::getenv("HP2_RUMBLE_LOG") != nullptr;
  if (log) {
    static int n = 0;
    if (n++ < 200 && memcmp(g_padActData[port], b + 12, 6) != 0)
      Log("rumble: act direct port %u: %02X %02X %02X %02X %02X %02X (vblank %llu)", port, b[12], b[13], b[14], b[15], b[16], b[17],
          static_cast<unsigned long long>(g_vblanks));
  }
  memcpy(g_padActData[port], b + 12, 6);
}

void PadWrite(const PadPort& p, int index, std::uint16_t buttons) {  // fill struct `index` of the pad area; buttons: 0 = pressed
  if (!p.address || !InRam(p.address, 0x100)) return;
  std::uint8_t* b = g_ram + Phys(p.address) + static_cast<std::size_t>(index) * (p.type == 0 ? 0x40 : 0x80);
  const std::size_t data = p.type == 2 ? 0 : 8;
  b[data + 0] = 0;
  b[data + 1] = 0x79;  // DualShock 2 in pressure mode: id 7, 9 halfwords (buttons, 4 axes, 12 pressures), as the real padman reports
  // libpad reads bytes 2-3 as a little-endian u16 in its own bit order (0x0008 START ... 0x4000 CROSS), the order of g_padButtons:
  // byte 2 = select, L3, R3, start, up, right, down, left; byte 3 = L2, R2, L1, R1, triangle, circle, cross, square
  b[data + 2] = static_cast<std::uint8_t>(buttons);
  b[data + 3] = static_cast<std::uint8_t>(buttons >> 8);
  for (int i = 0; i < 4; ++i) b[data + 4 + i] = g_padAxes[i];
  {  // pressure bytes (DualShock): right, left, up, down, triangle, circle, cross, square, L1, R1, L2, R2: 0xFF while pressed
    static const std::uint16_t order[12] = {0x20, 0x80, 0x10, 0x40, 0x1000, 0x2000, 0x4000, 0x8000, 0x400, 0x800, 0x100, 0x200};
    for (int i = 0; i < 12; ++i) {
      int bit = 0;
      while ((1u << bit) != order[i]) ++bit;
      b[data + 8 + i] = (buttons & order[i]) ? 0x00 : (g_padPressure[bit] ? g_padPressure[bit] : 0xFF);
    }
  }
  const std::size_t state = p.type == 2 ? 0x70 : 4;
  b[state] = 6;      // stable
  b[state + 1] = 0;  // no request pending
  b[state + 2] = 1;  // ok
}
void PadOpen(int port, std::uint32_t address) {
  if (port < 0 || port > 1 || !InRam(address, 0x100)) return;
  const std::uint8_t* a = g_ram + Phys(address);
  int type = 0;
  if (a[0x08] == 0xFF && a[0x88] == 0xFF) type = 1;
  if (a[0x00] == 0xFF && a[0x80] == 0xFF) type = 2;
  g_pad[port] = {address, type};
  ++g_padOpens;
  Log("io: pad port %d opened, data area %08X, layout %d", port, address, type);
  for (int i = 0; i < 2; ++i) {  // both structs start as stable, ok, length 32, sticks centred
    std::uint8_t* b = g_ram + Phys(address) + static_cast<std::size_t>(i) * (type == 0 ? 0x40 : 0x80);
    const std::size_t len = type == 2 ? 0x60 : 0x28;
    const std::uint32_t frame = static_cast<std::uint32_t>(i), n = 32;
    memcpy(b + (type == 2 ? 0x58 : 0), &frame, 4);
    memcpy(b + len, &n, 4);
    if (type == 2) {  // mode info as the real padman leaves it (reference RAM): current id 0x79, modes {4 digital, 7 DualShock}, current offset 1
      b[0x65] = 0x79; b[0x68] = 2; b[0x69] = 1;
      b[0x64] = 2; b[0x6A] = 2;  // actuators present (g_padActAlign): scePadInfoAct answers 2
      b[0x30] = 0; b[0x31] = 1; b[0x32] = 2; b[0x33] = 0;  // actuator 0: the small motor; ASSUMPTION: the game reads only the count
      b[0x34] = 0; b[0x35] = 1; b[0x36] = 2; b[0x37] = 0;  // actuator 1: the large motor
      const std::uint16_t m[2] = {4, 7};
      memcpy(b + 0x50, m, 4);
    }
  }
  for (int i = 0; i < 2; ++i) PadWrite(g_pad[port], i, port == 0 ? g_padButtons : g_padButtons2);
}
void PadService(const std::uint32_t* args, std::uint32_t recv, std::uint32_t rsize) {  // args: the call's first eight send words
  std::uint32_t ret[8] = {};
  if (std::getenv("HP2_PAD_CMD_LOG")) {
    static int n = 0;
    if (n++ < 400) Log("padcmd: %08X %08X %08X %08X %08X %08X %08X %08X", args[0], args[1], args[2], args[3], args[4], args[5], args[6], args[7]);
  }
  switch (args[0]) {
    case 0x00000001: case 0x80000100: PadOpen(static_cast<int>(args[1]), args[4]); ret[3] = 1; break;
    case 0x80000105: ret[3] = 1; break;                      // set main mode
    case 0x8000010D:  // close
      if (args[1] < 2) {
        g_pad[args[1]].address = 0;
        memset(g_padActData[args[1]], 0, 6);
        memset(g_padActAlign[args[1]], 0xFF, 6);
      }
      ret[3] = 1;
      break;
    case 0x00000008:                                         // scePadSetActAlign: bytes 12..17 = the actuator each data byte drives
      if (args[1] < 2) {
        memcpy(g_padActAlign[args[1]], reinterpret_cast<const std::uint8_t*>(args) + 12, 6);
        if (std::getenv("HP2_RUMBLE_LOG")) {
          const std::uint8_t* a = g_padActAlign[args[1]];
          Log("rumble: act align port %u: %02X %02X %02X %02X %02X %02X (vblank %llu)", args[1], a[0], a[1], a[2], a[3], a[4], a[5],
              static_cast<unsigned long long>(g_vblanks));
        }
      }
      ret[5] = 1;
      break;
    case 0x00000010: ret[3] = 1; break;                      // init
    case 0x00000012: ret[3] = 0x400; break;                  // module version
    default: LogOnce("padfn" + std::to_string(args[0]), "io: pad server: unknown method %08X", args[0]); break;
  }
  if (recv && rsize >= 32 && InRam(recv, 32)) memcpy(g_ram + Phys(recv), ret, 32);
}
// True while a race is running and not paused. Two game globals found by diffing RAM across the phases of a scripted run: both are
// 1 only while racing (0 in the menus, car select, the intro camera and countdown, the pause menu and its dialogs; they flip at the
// pause and resume), so the Modern controller layout can keep A as "accept" there and drop it as "accelerate" in the race.
bool RaceInputActive() { return g_knownElf && Rd<std::uint32_t>(0x002C9734) != 0 && Rd<std::uint32_t>(0x002D0228) != 0; }
// The game's current front-end screen as the controls see it (set where the screen name is read): 0 no name, 1 any screen, 2 a pause
// screen ("Pause...", screen_state.h), 3 "Select Car" (a name seen in the logs). ASSUMPTION: no movie screen name is known (boot movies
// have no front-end screen, so they count as kPreRace below).
std::atomic<int> g_padScreenKind{0};
// Where the game is for the Modern controller scheme (controls.h). The race flag is authoritative; an empty screen name for about half a
// second (no front-end screen: loading, intro camera, countdown, movies) is kPreRace; shorter gaps between two screens keep the context.
// HP2_PAD_LOG=1 logs each change (capped).
int CurrentPadContext(bool racing) {
  static int last = ctl::kFrontendMenu, noName = 0, logs = 0;
  static const bool padLog = std::getenv("HP2_PAD_LOG") != nullptr;
  const int kind = g_padScreenKind;
  noName = kind == 0 ? noName + 1 : 0;
  int ctx = last;
  if (racing) ctx = ctl::kRace;
  else if (kind == 2) ctx = ctl::kPauseMenu;
  else if (kind == 3) ctx = ctl::kCarSelect;
  else if (kind == 1) ctx = ctl::kFrontendMenu;
  else if (noName >= 30) ctx = ctl::kPreRace;
  else if (last == ctl::kRace) ctx = ctl::kPreRace;  // (the race flag dropped and no screen yet)
  if (ctx != last && padLog && logs++ < 64)
    Log("pad: context %d -> %d (race %d screen kind %d vblank %llu)", last, ctx, racing ? 1 : 0, kind, static_cast<unsigned long long>(g_vblanks));
  last = ctx;
  return ctx;
}
// Vibration: the game's actuator data (g_padActData, set through libpad) -> the motors of the XInput controller in use (pad_device.h).
// `active` is false in menus, the pause screen, the F1 overlay and when the window lost focus: the motors stop there.
// [controls] rumble (percent, launcher Settings) / HP2_RUMBLE scale them; HP2_RUMBLE_LOG=1 logs each change of the computed values.
void RumbleStopAtExit() { paddev::Pad().StopRumble(); }
void RumbleUpdate(bool active) {
  static const int filePercent = rumble::Load(userdata::IniPath().wstring());
  const int live = rumble::Live().load(std::memory_order_relaxed);  // (the F1 menu's Rumble row changes it at once)
  const int percent = live >= 0 ? live : filePercent;
  static const bool log = std::getenv("HP2_RUMBLE_LOG") != nullptr;
  static const bool atExit = std::atexit(RumbleStopAtExit) == 0;
  (void)atExit;
  if (log) {  // the game's side: pad ids it stored (gp-21920) and the per-player Vibration option byte (player record + 1605); logged on change
    static std::uint32_t seen = ~0u;
    const std::uint32_t now = Rd<std::uint8_t>(0x00330350) | Rd<std::uint8_t>(0x00330351) << 8 | Rd<std::uint8_t>(0x0030CDCD) << 16 |
                              static_cast<std::uint32_t>(Rd<std::uint8_t>(0x0030CDCD + 1744)) << 24;
    static int n = 0;
    const std::uint32_t gate = Rd<std::uint32_t>(0x00330540), ptr = Rd<std::uint32_t>(0x00330228), mode = InRam(ptr) ? Rd<std::uint32_t>(ptr) : 99;
    static std::uint32_t seenGate = ~0u, seenMode = ~0u;
    if ((now != seen || gate != seenGate || mode != seenMode) && n++ < 100)
      Log("rumble: game pad ids %02X %02X, Vibration option p1 %u p2 %u, effects gate %u game mode %u (vblank %llu)", now & 0xFF, (now >> 8) & 0xFF,
          (now >> 16) & 0xFF, now >> 24, gate, mode, static_cast<unsigned long long>(g_vblanks));
    seen = now; seenGate = gate; seenMode = mode;
  }
  static rumble::XInputSpeeds last;
  const rumble::Motors m = rumble::Pick(g_padActData[0], g_padActAlign[0]);
  const rumble::XInputSpeeds sp = rumble::ToXInput(m, percent, active);
  paddev::Pad().Rumble(sp);  // (pad_device.h: sent on change, to the slot in use)
  if (sp.left == last.left && sp.right == last.right) return;
  last = sp;
  if (log) {
    static int n = 0;
    if (n++ < 3000)
      Log("rumble: light %u heavy %u strength %d%% active %d -> xinput left %u right %u (vblank %llu)", m.light, m.heavy, percent, active ? 1 : 0,
          sp.left, sp.right, static_cast<unsigned long long>(g_vblanks));
  }
}
#ifdef HP2_AUTOPILOT
const autopilot::Host& TestHost() {  // what the test-only code may do besides reading guest memory
  static const autopilot::Host host{[](const std::string& line) { Log("%s", line.c_str()); },
                                    [](const std::string& file) { gs::RequestWindowShot(file.c_str()); }, userdata::Root(),
                                    [] { gs::TestAltEnter(); }};
  return host;
}
#endif
screenstate::Where ReadScreenName(char (&name)[screenstate::kNameSize]) {
  if (g_knownElf) return screenstate::ReadName(g_ram, kNativeRamSize, name);
  name[0] = 0;
  return {0, 0};
}

// The screen name to the renderer, in order with the drawing (`channel`: the DMA channel about to draw, 0 at the refresh).
void SendScreenName([[maybe_unused]] std::uint32_t channel) {
  char name[screenstate::kNameSize];
  ReadScreenName(name);
  [[maybe_unused]] const bool changed = gs::ScreenName(name, channel != 0);
#ifdef HP2_AUTOPILOT
  // (autotest builds: where the name was handed on: a drawing DMA (channel 1 / 2) or the refresh (0) - report 101)
  if (static int noted = 0; changed && noted < 100) {
    ++noted;
    Log("screen-kick: vblank %llu channel %u \"%s\"", static_cast<unsigned long long>(g_vblanks), channel, name);
  }
#endif
}

// HP2_CARINFO_LOG=1: Select Car's info view (Square), found through port 0's listener for event 33: its fade, the fade's target and
// whether it is open, a line per change (400 at most).
void CarInfoLog() {
  static const bool on = [] { const char* e = std::getenv("HP2_CARINFO_LOG"); return e && std::atoi(e) != 0; }();
  static int lines = 0;
  if (!on || lines >= 400) return;
  constexpr std::uint32_t kHead = 0x002F9530;  // (a ring: the last node points back to it)
  std::uint32_t object = 0, node = Rd<std::uint32_t>(kHead);
  for (int i = 0; i < 128 && node && node != kHead && node % 4 == 0 && InRam(node, 24); ++i, node = Rd<std::uint32_t>(node))
    if (Rd<std::uint32_t>(node + 8) == 33) { object = Rd<std::uint32_t>(node + 20); break; }
  if (object % 4 != 0 || !object || !InRam(object, 108)) object = 0;
  struct View { std::uint32_t object = 0, open = 0; float fade = 0, target = 0; bool operator==(const View&) const = default; } now;
  if (object) now = {object, Rd<std::uint32_t>(object + 104), Rd<float>(object + 96), Rd<float>(object + 100)};
  static View last;
  if (now == last) return;
  last = now;
  ++lines;
  Log("carinfo: vblank %llu clock %08X object %08X open %u fade %.3f -> %.3f", static_cast<unsigned long long>(g_vblanks), Rd<std::uint32_t>(0x00330C60), now.object, now.open,
      now.fade, now.target);
}

// Keyboard and the XInput controller in use (pad_device.h), read at every vertical blank.
void PadPoll() {

  // HP2_NO_INPUT=1 (test runs): the real keyboard and controller are ignored; HP2_PRESS / HP2_MENU_KEYS still work.
  static const bool noInput = std::getenv("HP2_NO_INPUT") != nullptr;
  // The layouts (controls.h, hp2native.ini next to the executable): read once; the F1 menu switches the controller's.
  static const ctl::Config controls = [] {
    return ctl::Load(userdata::IniPath().wstring());
  }();
  std::uint16_t pressed = 0;  // 1 = pressed, in the PS2 bit order
  std::uint8_t pressure[16] = {};  // per PS2 bit position: how far it is pressed (keys and buttons 255; triggers by travel)
  std::uint8_t axes[4] = {0x7F, 0x7F, 0x7F, 0x7F};  // right x, right y, left x, left y (0 = left / up)
  auto press = [&](int action, int amount) {
    const std::uint16_t bit = ctl::Ps2Bit(action);
    pressed = static_cast<std::uint16_t>(pressed | bit);
    for (int b = 0; b < 16; ++b)
      if (bit == (1u << b)) pressure[b] = static_cast<std::uint8_t>(std::max<int>(pressure[b], amount));
  };
  auto key = [&](int vk) { return vk && (GetAsyncKeyState(vk) & 0x8000) != 0; };
  const bool focused = !noInput && gs::WindowFocused();
  if (focused) {
    const auto keys = controls.Keys();
    for (int a = 0; a < ctl::kActionCount; ++a)
      if (key(keys[a][0]) || key(keys[a][1])) press(a, 255);
  }
  const bool racing = RaceInputActive();
  static const std::string keySteerScript = [] { const char* e = getenv("HP2_KEY_STEER"); return std::string(e ? e : ""); }();
  {  // keyboard steering on the left stick (key_steer.h, E4); the controller's stick overrides it below
    static keysteer::Ramp ramp;
    std::uint64_t scriptTime = 0;
    if (!keySteerScript.empty() && ScriptTime(scriptTime)) pressed |= keysteer::ScriptedKeys(keySteerScript, static_cast<double>(scriptTime) / 59.94);
    if ((!noInput && !focused) || gs::OverlayVisible()) ramp.value = 0;  // (focus lost: released; the F1 menu's arrows do not wind it up)
    keysteer::Apply(controls.keySteering, racing, 1001.0f / 60000.0f, ramp, pressed, axes[2]);  // (one refresh of game time)
  }
  const int padContext = CurrentPadContext(racing);
  // (the context defaults to the front-end menu before any screen name was read: that is not a menu seen, so it stays "unknown" for the phases)
  g_phaseCtx.store(padContext == ctl::kFrontendMenu && g_padScreenKind == 0 ? ctl::kMovie : padContext, std::memory_order_relaxed);
  {
    static int lastRacing = -1, racingLogs = 0;
    if (static_cast<int>(racing) != lastRacing) {  // (the Modern layout's A depends on it)
      lastRacing = racing;
      if (racingLogs++ < 12) Log("pad: race input %s (vblank %llu)", racing ? "active" : "inactive", static_cast<unsigned long long>(g_vblanks));
    }
  }
  {
    ctl::PadState ps;
    if (paddev::Pad().Read(ps)) {
      static padgate::FocusGate gate;
      ps = gate.Filter(ps, gs::WindowFocused());  // (E2; scripted input is added below and needs no focus)
      ctl::Config c = controls;
      if (ctl::ActivePadLayout() >= 0) c.padLayout = ctl::ActivePadLayout();
      if (ctl::ActiveModernMenuConfirm() >= 0) c.modernMenuConfirm = ctl::ActiveModernMenuConfirm();
      static ctl::TranslatorState translator;  // (the Modern scheme's boundary latch)
      ctl::PadFrame frame;  // the keyboard's part so far, then the controller's (controls.h TranslatePad)
      frame.pressed = pressed;
      std::memcpy(frame.pressure, pressure, sizeof pressure);
      std::memcpy(frame.axes, axes, sizeof axes);
      ctl::TranslatePad(c, ps, padContext, translator, frame);
      {  // the orbit camera's right stick (host side, ADR 0041): only in a race, never while the F1 menu is open
        static bool r3Was = false;
        const bool live = racing && !gs::OverlayVisible() && (noInput || gs::WindowFocused());
        const bool r3 = (ps.buttons & 0x0080) != 0;  // XINPUT_GAMEPAD_RIGHT_THUMB
        g_camStickX = live ? std::clamp(static_cast<float>(ps.rx) / 32767.0f, -1.0f, 1.0f) : 0.0f;
        g_camStickY = live ? std::clamp(static_cast<float>(ps.ry) / 32767.0f, -1.0f, 1.0f) : 0.0f;
        if (live && r3 && !r3Was) g_camRecenter = true;
        r3Was = r3;
      }
      pressed = frame.pressed;
      std::memcpy(pressure, frame.pressure, sizeof pressure);
      std::memcpy(axes, frame.axes, sizeof axes);
    }
  }
  {  // The settings menu's controller and keyboard are polled by the window thread (gs.cpp PollMenuDevices: real-clock repeat).
     // ui::Input values: 0 up, 1 down, 2 left, 3 right, 4 accept, 5 back, 6 apply.
    const bool menuOpen = gs::OverlayVisible();
    // development: HP2_MENU_KEYS="down@12,right@13,back@14" feeds menu inputs directly at those seconds of the run (with HP2_MENU=1)
    static const std::string keys = [] { const char* e = getenv("HP2_MENU_KEYS"); return std::string(e ? e : ""); }();
    static std::vector<std::string> done;
    std::uint64_t scriptTime = 0;
    if (!keys.empty() && menuOpen && ScriptTime(scriptTime)) {
      static const char* const names[7] = {"up", "down", "left", "right", "accept", "back", "apply"};
      const double now = static_cast<double>(scriptTime) / 59.94;
      for (std::size_t i = 0; i < keys.size();) {
        const std::size_t end = keys.find(',', i), stop = end == std::string::npos ? keys.size() : end;
        const std::string item = keys.substr(i, stop - i);
        const std::size_t at = item.find('@');
        if (at != std::string::npos && now >= atof(item.c_str() + at + 1) && std::find(done.begin(), done.end(), item) == done.end()) {
          done.push_back(item);
          for (int n = 0; n < 7; ++n)
            if (item.compare(0, at, names[n]) == 0) gs::MenuPad(n);
          break;  // one input per vblank
        }
        i = stop + 1;
      }
    }
  }
  {  // development: HP2_PRESS="start@10-11,cross@14-15" presses buttons at given seconds of the run (no keyboard needed);
     // with HP2_FAST_BOOT the seconds count from the arrival at the main menu
    static const std::string spec = [] { const char* e = getenv("HP2_PRESS"); return std::string(e ? e : ""); }();
    std::uint64_t scriptTime = 0;
    if (!spec.empty() && ScriptTime(scriptTime)) {
      struct NamedBit { const char* name; unsigned bit; };
      static const NamedBit names[] = {{"select", 1}, {"l3", 2}, {"r3", 4}, {"start", 8}, {"up", 0x10}, {"right", 0x20}, {"down", 0x40}, {"left", 0x80}, {"l2", 0x100}, {"r2", 0x200},
                                                                    {"l1", 0x400}, {"r1", 0x800}, {"triangle", 0x1000}, {"circle", 0x2000}, {"cross", 0x4000}, {"square", 0x8000}};
      const double now = static_cast<double>(scriptTime) / 59.94;
      for (std::size_t i = 0; i < spec.size();) {
        const std::size_t end = spec.find(',', i), stop = end == std::string::npos ? spec.size() : end;
        const std::string item = spec.substr(i, stop - i);
        const std::size_t at = item.find('@'), dash = item.find('-');
        if (at != std::string::npos && dash != std::string::npos) {
          const double from = atof(item.c_str() + at + 1), to = atof(item.c_str() + dash + 1);
          if (now >= from && now < to) {
            for (const NamedBit& nb : names)
              if (item.compare(0, at, nb.name) == 0) {
                pressed = static_cast<std::uint16_t>(pressed | nb.bit);
                static const int force = [] { const char* e = getenv("HP2_PRESS_PRESSURE"); return e ? atoi(e) : 0; }();
                for (int b = 0; b < 16; ++b)  // tests: how hard the scripted presses push (pressure-sensitive buttons)
                  if (force > 0 && nb.bit == (1u << b)) pressure[b] = static_cast<std::uint8_t>(std::min(force, 255));
              }
          }
        }
        i = stop + 1;
      }
    }
    static const int dumpEvery = [] { const char* e = getenv("HP2_DUMP_EVERY"); return e ? atoi(e) : 0; }();
    if (dumpEvery > 0 && g_vblanks % static_cast<std::uint64_t>(dumpEvery * 60) == 0) gs::DumpFrame((".cache/native/frame_" + std::to_string(g_vblanks / 60) + ".bmp").c_str());
  }
  {  // tests: HP2_LOWRES_DUST_WINDOWS="105-110,125-130": low-resolution dust on inside those game seconds, off outside
    static const char* windows = std::getenv("HP2_LOWRES_DUST_WINDOWS");
    std::uint64_t t = 0;
    if (windows && ScriptTime(t)) {
      const double now = static_cast<double>(t) * 1001.0 / 60000.0;
      bool on = false;
      for (const char* e = windows; e && *e; e = std::strchr(e, ','), e = e ? e + 1 : nullptr) {
        double from = 0, to = 0;
        if (std::sscanf(e, "%lf-%lf", &from, &to) == 2 && now >= from && now < to) on = true;
      }
      gs::OverrideLowResDust(on ? 1 : 0);
    }
  }
  {  // tests: HP2_DUMP_AT="130,176.5" game frame at those game seconds (at_<s>.bmp); HP2_SHOT_AT: the window picture (shot_<s>.bmp)
    struct At { std::uint64_t vblank; std::string name; bool window; };
    static const std::vector<At> at = [] {
      std::vector<At> list;
      for (const char* var : {"HP2_DUMP_AT", "HP2_SHOT_AT"}) {
        const char* e = getenv(var);
        for (std::string item; e && *e; ++e) {
          if (*e != ',') item += *e;
          if (*e == ',' || !e[1]) {
            if (!item.empty()) list.push_back({static_cast<std::uint64_t>(atof(item.c_str()) * 60000.0 / 1001.0),
                                               std::string(var[4] == 'D' ? ".cache/native/at_" : ".cache/native/shot_") + item + ".bmp", var[4] == 'S'});
            item.clear();
          }
        }
      }
      return list;
    }();
    std::uint64_t now = 0;
    // HP2_PRIMLOG_AT=<s>[,<s>...]: every large primitive of 2 refreshes -> primlog.txt (the file is written after the last one;
    // more times only matter to HP2_TEX_PROBE, which notes every refresh the log runs in)
    static const std::vector<std::uint64_t> primLogAts = [] {
      std::vector<std::uint64_t> list;
      for (const char* e = getenv("HP2_PRIMLOG_AT"); e && *e;) {
        list.push_back(static_cast<std::uint64_t>(atof(e) * 60000.0 / 1001.0));
        e = strchr(e, ',');
        if (e) ++e;
      }
      return list;
    }();
    const std::uint64_t primLogAt = primLogAts.empty() ? 0 : primLogAts.back();
    if (primLogAt && ScriptTime(now)) {
      static const std::uint64_t primLogFor = [] { const char* e = getenv("HP2_PRIMLOG_FRAMES"); return e ? std::max<std::uint64_t>(1, static_cast<std::uint64_t>(atoi(e))) : 2ull; }();
      for (std::size_t k = 0; k + 1 < primLogAts.size(); ++k) {
        if (now == primLogAts[k]) gs::SetPrimLog(true);
        if (now == primLogAts[k] + primLogFor) gs::SetPrimLog(false);
      }
      if (now == primLogAt) gs::SetPrimLog(true);
      if (now == primLogAt + primLogFor) {
        gs::SetPrimLog(false);
        gs::DumpPage(0, 8, 512, 448, 0, ".cache/native/at_page0.bmp");  // the race's two frame buffers as they are now
        gs::DumpPage(128, 8, 512, 448, 0, ".cache/native/at_page128.bmp");
        if (FILE* f = nullptr; fopen_s(&f, ".cache/native/primlog.txt", "w") == 0 && f) {
          const std::string text = gs::PrimLogText();
          fwrite(text.data(), 1, text.size(), f);
          fclose(f);
        }
      }
    }
    if (ScriptTime(now))
      for (const At& a : at)
        if (a.vblank == now) {
        if (a.window) gs::RequestWindowShot(a.name.c_str());
        else gs::DumpFrame(a.name.c_str());
      }
  }
  if (g_vblanks % 600 == 300) {  // menu text: the console-only "Calibrate Display Offset" item opens the graphics settings
    static const struct { const char* from; const char* to; } kText[] = {
        {"Calibrate Display Offset", "Graphics Settings"},
        {"Adjust the picture's alignment", "Display and picture settings."},
    };
    for (const auto& t : kText) {
      const std::size_t n = strlen(t.from);
      std::uint8_t* const end = g_ram + kNativeRamSize - n - 128;
      for (std::uint8_t* p = g_ram; p < end; ++p) {
        p = static_cast<std::uint8_t*>(memchr(p, t.from[0], static_cast<std::size_t>(end - p)));
        if (!p) break;
        if (memcmp(p, t.from, n) != 0) continue;
        std::size_t len = n;  // the whole original string, up to its terminator
        while (len < 128 && p[len]) ++len;
        memset(p, 0, len);
        memcpy(p, t.to, std::min(strlen(t.to), len));
        LogOnce(t.from, "menu text at %08X: \"%s\" -> \"%s\"", static_cast<unsigned>(p - g_ram), t.from, t.to);
      }
    }
  }
  if (const std::string notes = gpu::TakeScaleNotes(); !notes.empty()) {  // (chunks: Log's buffer is 1024 bytes)
    for (std::size_t o = 0; o < notes.size(); o += 900) Log("gpu: %s", notes.substr(o, 900).c_str());
  }  // (a scale fallback, always logged)
  if (const std::string notes = present::TakeNotes(); !notes.empty()) Log("present: %s", notes.c_str());  // (a failed Present, always logged)
  if (g_vblanks % 600 == 0) {  // speed: refreshes per real second over the last 600 (60 = full speed)
    static LARGE_INTEGER last = {};
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    static gs::Stats prev;  // where the time went over these 600 refreshes (ms per refresh)
    static std::uint64_t prevIdle = 0, prevCode = 0, prevVu1 = 0;
    const gs::Stats st = gs::GetStats();
    const double ms = 1000.0 / static_cast<double>(g_qpf.QuadPart) / 600.0;
    static std::uint64_t lastTsc = 0;  // the code and VU1 times are CPU cycles: cycles per QPC tick over these 600 refreshes
    const std::uint64_t tsc = __rdtsc();
    const double msCycles = last.QuadPart && tsc > lastTsc
                                ? ms * static_cast<double>(now.QuadPart - last.QuadPart) / static_cast<double>(tsc - lastTsc) : 0.0;
    lastTsc = tsc;
    if (last.QuadPart)
      Log("perf: vblank %llu, %.1f refreshes/s; per refresh: total %.1f ms, GS set-up %.1f ms (textures %.1f ms, %llu decodes), present %.1f ms, transfers %.1f ms, waiting for GS workers %.1f ms, %llu tris %llu sprites",
          static_cast<unsigned long long>(g_vblanks), 600.0 * static_cast<double>(g_qpf.QuadPart) / static_cast<double>(now.QuadPart - last.QuadPart),
          static_cast<double>(now.QuadPart - last.QuadPart) * ms, static_cast<double>(st.drawTicks - prev.drawTicks) * ms,
          static_cast<double>(st.textureTicks - prev.textureTicks) * ms, static_cast<unsigned long long>(st.textureDecodes - prev.textureDecodes),
          static_cast<double>(st.presentTicks - prev.presentTicks) * ms, static_cast<double>(st.transferTicks - prev.transferTicks) * ms,
          static_cast<double>(st.waitTicks - prev.waitTicks) * ms, static_cast<unsigned long long>((st.triangles - prev.triangles) / 600), static_cast<unsigned long long>((st.sprites - prev.sprites) / 600));
    prev = st;
    if (g_ivN) {
      const double mean = g_ivSum / static_cast<double>(g_ivN), sd = std::sqrt(std::max(0.0, g_ivSq / static_cast<double>(g_ivN) - mean * mean));
      Log("perf:   refresh interval (real ms): mean %.2f, sd %.2f, longest %.1f, over 20 ms %llu, under 12 ms %llu of %llu", mean, sd, g_ivMax,
          static_cast<unsigned long long>(g_ivSlow), static_cast<unsigned long long>(g_ivFast), static_cast<unsigned long long>(g_ivN));
      g_ivN = g_ivSlow = g_ivFast = 0;
      g_ivSum = g_ivSq = g_ivMax = 0;
    }
    const double seconds = last.QuadPart ? static_cast<double>(now.QuadPart - last.QuadPart) / static_cast<double>(g_qpf.QuadPart) : 0.0;
    last = now;
    std::string threads;  // what each game thread is doing (status 1 run, 2 ready, 4 wait, 8 suspended, 16 dormant)
    for (const Thread* t : g_threads)
      if (t && t->used) {
        char one[96];
        snprintf(one, sizeof one, " t%d:%d@%08X%s", t->id, t->status, t->s.pc, t->wait_sema >= 0 && t->status == kWait ? (" s" + std::to_string(t->wait_sema)).c_str() : (t->sleeping ? " sleep" : ""));
        threads += one;
      }
    {
      static std::uint64_t prevFlips = 0;
      static std::uint64_t prevStale = 0, prevSame = 0;
      Log("perf:   game frames: %.1f per second (real time); textures with changed pages %llu, of those unchanged bytes %llu",
          seconds > 0 ? static_cast<double>(st.flips - prevFlips) / seconds : 0.0, static_cast<unsigned long long>(st.textureStale - prevStale),
          static_cast<unsigned long long>(st.textureSame - prevSame));
      {  // why the GS thread waited for its workers (ms per refresh, waits per refresh)
        static gs::Stats prevWait;
        char why[256] = {};
        static const char* const kNames[5] = {"texture", "upload", "palette", "display", "full"};
        for (int r = 0; r < 5; ++r)
          snprintf(why + strlen(why), sizeof why - strlen(why), " %s %.2f ms (%.1f)", kNames[r],
                   static_cast<double>(st.waitByReason[r] - prevWait.waitByReason[r]) * ms,
                   static_cast<double>(st.waitsByReason[r] - prevWait.waitsByReason[r]) / 600.0);
        Log("perf:   GS waits per refresh:%s; shaded %.0f, written %.0f thousand pixels per refresh; direct copies %.1f", why,
            static_cast<double>(st.shaded - prevWait.shaded) / 600e3, static_cast<double>(st.pixels - prevWait.pixels) / 600e3,
            static_cast<double>(st.directTextures - prevWait.directTextures) / 600.0);
        prevWait = st;
      }
      prevFlips = st.flips;
      prevStale = st.textureStale;
      prevSame = st.textureSame;
    }
    Log("perf:   threads%s; idle %.1f ms, in game code %.1f ms, in VU1 %.1f ms per refresh (both with the GS work they start)", threads.c_str(),
        static_cast<double>(g_idleTicks - prevIdle) * ms, static_cast<double>(g_codeTicks - prevCode) * msCycles,
        static_cast<double>(g_vu1Ticks - prevVu1) * msCycles);
    {  // L1/L8 (perf round 3): idle-loop sleeps and scheduler passes per refresh
      static std::uint64_t pSleeps = 0, pSleepTicks = 0, pFast = 0, pSlow = 0;
      Log("perf:   idle loops: %.2f sleeps (%.2f ms), loop passes/slices %.0f kept on the thread, %.0f through the scheduler per refresh%s%s",
          static_cast<double>(g_spinSleeps - pSleeps) / 600.0, static_cast<double>(g_spinSleepTicks - pSleepTicks) * ms,
          static_cast<double>(g_fastSteps - pFast) / 600.0, static_cast<double>(g_slowSteps - pSlow) / 600.0,
          g_idleSleepOn ? "" : " (HP2_IDLE_SLEEP=0)", g_fastStepOn ? "" : " (HP2_FAST_STEP=0)");
      pSleeps = g_spinSleeps;
      pSleepTicks = g_spinSleepTicks;
      pFast = g_fastSteps;
      pSlow = g_slowSteps;
    }
    prevIdle = g_idleTicks;
    prevCode = g_codeTicks;
    prevVu1 = g_vu1Ticks;
    Log("perf:   targets%s", gs::TargetsText().c_str());
    {  // GIF vertices vs vertices that draw (XYZ2/XYZF2), XGKICKs, VU1 runs per refresh
      static std::uint64_t pv = 0, pk = 0, px = 0, pr = 0;
      Log("perf:   gpu: %s", gpu::StatsText().c_str());
      {  // real IDXGISwapChain::Present calls in this window and the spacing of consecutive ones (the two presents of a 120 fps tick)
        static std::uint64_t prevSwaps = 0;
        const std::uint64_t head = perf::swaps.head.load(std::memory_order_acquire);
        const std::uint64_t n = std::min<std::uint64_t>(head, 256);
        LARGE_INTEGER qpf = {};
        QueryPerformanceFrequency(&qpf);
        double evenMs = 0, oddMs = 0, maxMs = 0;
        std::uint64_t evenN = 0, oddN = 0;
        for (std::uint64_t i = 1; i < n; ++i) {
          const std::uint64_t a = perf::swaps.qpc[(head - n + i - 1) & 255].load(std::memory_order_relaxed);
          const std::uint64_t b = perf::swaps.qpc[(head - n + i) & 255].load(std::memory_order_relaxed);
          const double gapMs = static_cast<double>(b - a) * 1000.0 / static_cast<double>(qpf.QuadPart);
          (i & 1 ? oddMs : evenMs) += gapMs;
          (i & 1 ? oddN : evenN) += 1;
          maxMs = std::max(maxMs, gapMs);
        }
        Log("perf:   swaps: %llu real Present calls in this window (%.1f per 59.94 Hz tick); last-%llu gaps alternate %.2f / %.2f ms, longest %.2f ms",
            static_cast<unsigned long long>(head - prevSwaps), static_cast<double>(head - prevSwaps) / 600.0, static_cast<unsigned long long>(n),
            oddN ? oddMs / static_cast<double>(oddN) : 0.0, evenN ? evenMs / static_cast<double>(evenN) : 0.0, maxMs);
        prevSwaps = head;
      }
      if (const std::string pack = texpack::StatsText(); !pack.empty()) Log("perf:   %s", pack.c_str());  // (ADR 0018)
      Log("perf:   per refresh: %llu GIF vertices, %llu drawing kicks, %llu XGKICKs, %llu VU1 runs", static_cast<unsigned long long>((g_gsVertices - pv) / 600),
          static_cast<unsigned long long>((g_gsKicks - pk) / 600), static_cast<unsigned long long>((g_xgkicks - px) / 600),
          static_cast<unsigned long long>((g_vuRuns - pr) / 600));
      pv = g_gsVertices; pk = g_gsKicks; px = g_xgkicks; pr = g_vuRuns;
    }
  }
  {  // tests (HP2_FAST_BOOT=1): Start pulses skip the intro movie and accept the title; the main menu is up at ~50 s of game
    if (g_fastBoot && !g_menuMusic) {  // time instead of ~150 s: pulses every 4 s from 8 s until the menus' music starts
      const double t = static_cast<double>(g_vblanks) * 1001.0 / 60000.0;
      if (t >= 8.0 && t - 4.0 * std::floor(t / 4.0) < 0.3) pressed |= 0x0008;
    }
    if (g_fastBoot && g_menuMusic && !g_timeBase) {
      g_timeBase = g_vblanks;
      Log("fast boot: main menu reached at game second %.1f; scripted times count from here", static_cast<double>(g_vblanks) * 1001.0 / 60000.0);
    }
  }
  char screenName[screenstate::kNameSize] = {};  // (for the mouse control of the menus below)
  {  // the game's current screen name (screen_state.h); HP2_SCREEN_LOG=1 logs the changes
    char name[screenstate::kNameSize] = {};
    const auto [list, cur] = ReadScreenName(name);
    SendScreenName(0);  // (in order: what was drawn so far keeps the old name)
    memcpy(screenName, name, sizeof screenName);
    g_padScreenKind = !name[0] ? 0 : screenstate::IsPause(name) ? 2 : std::strcmp(name, "Select Car") == 0 ? 3 : 1;  // (CurrentPadContext)
    static const bool screenLog = [] { const char* e = getenv("HP2_SCREEN_LOG"); return !e || std::strcmp(e, "0") != 0; }();
    static std::string lastName = "?";
    static int screenLines = 0;
    if (screenLog && lastName != name && name[0] && screenLines++ < 500)
      Log("screen: vblank %llu (game second %.1f) \"%s\" (list %08X cur %08X)", static_cast<unsigned long long>(g_vblanks),
          static_cast<double>(g_vblanks) * 1001.0 / 60000.0, name, list, cur);
    lastName = name;
    if (g_knownElf) {  // C3: the race lines
      const std::string line = g_race.Tick(RaceInputActive(), name, g_vblanks, gs::GetStats().flips, gs::FrameRate60());
      if (!line.empty()) Log("%s", line.c_str());
      if (line.starts_with("race: start")) g_dynresNewRace = true;
    }
  }
  {  // Esc: the game's Back in menus, Start in the race / on the pause menu (escape_key.h); HP2_ESC_AT="s,s" for scripts
    static esckey::Pulse esc;
    bool fire = gs::TakeEscape() && !gs::OverlayVisible();
    static const std::vector<double> at = [] {
      std::vector<double> list;
      for (const char* e = getenv("HP2_ESC_AT"); e && *e;) {
        list.push_back(atof(e));
        e = strchr(e, ',');
        if (e) ++e;
      }
      return list;
    }();
    static std::size_t next = 0;
    std::uint64_t st = 0;
    if (next < at.size() && ScriptTime(st) && static_cast<double>(st) / 59.94 >= at[next]) { ++next; fire = true; }
    const std::uint16_t bit = esc.Tick(fire, esckey::BitFor(screenName, racing));
    if (fire && bit) Log("esc: \"%s\" racing %d -> %s", screenName, racing ? 1 : 0, bit == esckey::kStart ? "Start" : "Triangle");
    pressed = static_cast<decltype(pressed)>(pressed | bit);  // (pressure: unset entries already read as 0xFF)
  }
#ifdef HP2_AUTOPILOT
  {  // test-only autopilot (ADR 0049): all of its input enters here, as a pad's would; it gets guest memory read-only
    autopilot::Apply(TestHost(), {g_ram, kNativeRamSize, g_vblanks, screenName, racing}, pressed, &axes[2]);
    if (autopilot::Finished()) Stop("autopilot: the script has ended");
  }
#endif
  gs::OverlayPad(static_cast<std::uint16_t>(pressed));  // settings overlay (Select+Start opens it); the game gets no input while it is open
  {
    static bool wasVisible = false, pendingConfirm = false;
    static menurep::Swallow swallow;  // only the buttons held when the menu closed stay hidden; a fresh press is never dropped
    static int confirm = 0;  // vblanks of Cross still to send to the calibration screen
    const bool visible = gs::OverlayVisible();
    padgate::CentreWhileMenu(visible, axes);  // (E3; the buttons are cleared below)
    if (wasVisible && !visible) {
      swallow.Begin(pressed);  // the buttons held now (the one that closed the settings) must not reach the game
      if (g_calibrateScreen) pendingConfirm = true;
    }
    wasVisible = visible;
    // Select + Start is the settings menu's chord: the game never gets it (the menu opens a refresh later, on the window thread;
    // the Start that came with it used to accept the main menu's item or pause the race underneath)
    if (visible || (pressed & 0x0009u) == 0x0009u) pressed = 0;
    pressed = swallow.Filter(pressed);
    if (!swallow.mask && pendingConfirm) {  // then a fresh Cross: the calibration screen closes and the game returns to Display
      pendingConfirm = false;
      confirm = 12;
    }
    if (confirm > 0) pressed = (--confirm < 6) ? 0x4000 : 0;
  }
  {  // the mouse in the game's own menus (mouse_nav.h): presses of its own when nothing else is pressed (the keyboard, the
     // controller and the scripts always win), never while the F1 menu is open
    std::uint64_t scriptTime = 0;
    const long long script = ScriptTime(scriptTime) ? static_cast<long long>(scriptTime) : -1;
    pressed = static_cast<std::uint16_t>(pressed | mousenav::Tick(g_vblanks, screenName, pressed, gs::OverlayVisible(), script));
    char line[400];
    while (mousenav::TakeLog(line, sizeof line)) Log("nav: %s", line);
  }
  if (static_cast<std::uint16_t>(~pressed) != g_padButtons) {  // log each change of the button mask (0 = pressed)
    static int logged = 0;
    if (logged++ < 60) Log("pad: vblank %llu buttons %04X -> %04X (ports opened: %llu)", static_cast<unsigned long long>(g_vblanks), g_padButtons, static_cast<std::uint16_t>(~pressed), static_cast<unsigned long long>(g_padOpens));
  }
  if (pressed && g_vblanks % 10 == 0) {  // diagnostic while a button is held: newest ring entry of port 0 and the player's device state
    static int logged = 0;
    const std::uint32_t w = Rd<std::uint32_t>(0x0032FBF0), e = 0x002DE640u + ((w - 1) & 31) * 84;  // gp-23808 = ring write index
    const std::uint32_t replay = Rd<std::uint32_t>(0x00330148);                                      // gp-22440: replay object (pads skipped if +32 != 0)
    if (logged++ < 40)
      Log("pad: vblank %llu ring w %u r %u entry %02X %02X %02X %02X +36 %d; player type %X/%X n %d listeners %08X; replay %08X(+32 %u)",
          static_cast<unsigned long long>(g_vblanks), w, Rd<std::uint32_t>(0x0032FBF4), Rd<std::uint8_t>(e), Rd<std::uint8_t>(e + 1), Rd<std::uint8_t>(e + 2),
          Rd<std::uint8_t>(e + 3), static_cast<int>(Rd<std::uint32_t>(e + 36)), Rd<std::uint32_t>(0x002F95EC), Rd<std::uint32_t>(0x002F95F0),
          static_cast<int>(Rd<std::uint32_t>(0x002F95F4)), Rd<std::uint32_t>(0x002F9530), replay, replay && InRam(replay, 64) ? Rd<std::uint32_t>(replay + 32) : 0u);
  }
  if (g_vblanks % 1800 == 0 && g_pad[0].address && InRam(g_pad[0].address, 0x100)) {  // diagnostic: does the game touch the pad area?
    const std::uint8_t* b = g_ram + Phys(g_pad[0].address);
    char hex[3 * 0x100 + 1] = {};
    for (int i = 0; i < 0x100; ++i) snprintf(hex + i * 3, 4, "%02X ", b[i]);
    Log("pad: vblank %llu game pad-setup states (gp-23776): port0 %d port1 %d", static_cast<unsigned long long>(g_vblanks), static_cast<int>(Rd<std::uint32_t>(0x0032FC10)), static_cast<int>(Rd<std::uint32_t>(0x0032FC14)));
    Log("pad: vblank %llu area of port 0: %s", static_cast<unsigned long long>(g_vblanks), hex);
  }
  if (!keySteerScript.empty()) {  // tests: what the game's left stick is given
    static std::uint8_t lastX = 0x7F;
    static int lines = 0;
    if (axes[2] != lastX && lines++ < 200)
      Log("pad: stick x %02X buttons %04X (vblank %llu, menu %d)", axes[2], pressed, static_cast<unsigned long long>(g_vblanks), gs::OverlayVisible() ? 1 : 0);
    lastX = axes[2];
  }
  {  // E6: closing the window asks first while a driven race has not been followed by a save
    static closeask::Progress progress;
    progress.Tick(racing, mc::CommittedWrites());
    gs::SetProgressAtRisk(progress.AtRisk());
    static const std::vector<double> closeAt = [] {  // tests: HP2_CLOSE_AT="s,s" closes like the title bar's X (game seconds)
      std::vector<double> list;
      for (const char* e = getenv("HP2_CLOSE_AT"); e && *e;) {
        list.push_back(atof(e));
        e = strchr(e, ',');
        if (e) ++e;
      }
      return list;
    }();
    static std::size_t nextClose = 0;
    std::uint64_t scriptTime = 0;
    if (nextClose < closeAt.size() && ScriptTime(scriptTime) && static_cast<double>(scriptTime) / 59.94 >= closeAt[nextClose]) {
      ++nextClose;
      Log("close: scripted close request (vblank %llu, progress at risk %d)", static_cast<unsigned long long>(g_vblanks), progress.AtRisk() ? 1 : 0);
      gs::RequestUserClose();
    }
  }
  RumbleUpdate(racing && !gs::OverlayVisible() && (noInput || gs::WindowFocused()));
#ifdef HP2_AUTOPILOT
  {  // test-only recording and replay (ADR 0050): a replay's pad takes the place of whatever this poll put together
    replay::Pad pad;
    pad.buttons = static_cast<std::uint16_t>(pressed);
    std::memcpy(pad.axes, axes, 4);
    std::memcpy(pad.pressure, pressure, 16);
    const std::string why = replay::Poll(TestHost(), {g_vblanks, g_ram, kNativeRamSize, screenName, gs::FrameRate60(), g_turbo}, pad);
    pressed = static_cast<decltype(pressed)>(pad.buttons);
    std::memcpy(axes, pad.axes, 4);
    std::memcpy(pressure, pad.pressure, 16);
    if (!why.empty()) Stop("%s", why.c_str());
  }
#endif
  g_padButtons = static_cast<std::uint16_t>(~pressed);
  {
    static padports::SecondPort second;
    const bool selectCar = std::strcmp(screenName, "Select Car") == 0;
    g_padButtons2 = static_cast<std::uint16_t>(~second.Buttons(static_cast<std::uint16_t>(pressed), selectCar));
    if (selectCar) CarInfoLog();
  }
  memcpy(g_padAxes, axes, 4);
  for (int b = 0; b < 16; ++b) g_padPressure[b] = pressure[b] ? pressure[b] : 0xFF;
  {  // like the real pad library: every vblank the I/O side fills the other of the two structs and gives it a newer frame number
    static std::uint32_t frame = 2;
    ++frame;
    for (int port = 0; port < 2; ++port) {
      const PadPort& p = g_pad[port];
      if (!p.address || !InRam(p.address, 0x100)) continue;
      const int idx = static_cast<int>(frame & 1);
      PadWrite(p, idx, port == 0 ? g_padButtons : g_padButtons2);
      std::uint8_t* b = g_ram + Phys(p.address) + static_cast<std::size_t>(idx) * (p.type == 0 ? 0x40 : 0x80) + (p.type == 2 ? 0x58 : 0);
      memcpy(b, &frame, 4);
    }
  }
}

std::map<std::uint32_t, std::uint64_t> g_entryCount;  // entry place -> times entered (what is the game doing?)
std::map<std::uint32_t, std::uint32_t> g_rpcServer;  // client structure -> server number
std::map<std::uint64_t, std::uint64_t> g_rpcCount;   // (server, function) -> calls

void Hook(NativeState& s) {
  const std::uint32_t pc = s.pc;
  if (pc == kHookCalibrateScreen) {  // (event, item): the game's results, with the graphics settings instead of centring
    // Events (measured): opening 11 (item), 2, 4; every frame 18 and 19 (19 draws the instructions box: 0021E560 text,
    // 001451E0 box); 6-9 the directional buttons (offsets), 1 Cross and 14 cancel (item+12 = 5 closes the screen), 17 kind.
    const std::uint32_t ev = A(s, 0), item = A(s, 1), gp = static_cast<std::uint32_t>(s.gpr[28][0]);
    Wr<std::uint32_t>(item + 12, 0);
    Ret(s, 0);
    switch (ev) {
      case 11:  // the screen opens: the graphics settings instead of the centring
        Wr<std::uint32_t>(gp - 13356, Rd<std::uint32_t>(item));
        if (!g_calibrateScreen) {
          g_calibrateScreen = true;
          gs::OpenSettings();
          Log("menu: Options > Display > Graphics Settings opened (vblank %llu)", static_cast<unsigned long long>(g_vblanks));
        }
        break;
      case 1:  // Cross (sent by the runtime when the settings close): the game's "back" (00170320(1)), as a tail call
        Wr<std::uint32_t>(item + 12, 5);
        g_calibrateScreen = false;
        Log("menu: Graphics Settings closed, back to Display (vblank %llu)", static_cast<unsigned long long>(g_vblanks));
        s.gpr[4][0] = 1;
        s.pc = 0x00170320;  // returns straight to the caller of the handler
        return;
      case 14:  // cancel (the frontend goes back by itself)
        Wr<std::uint32_t>(item + 12, 5);
        g_calibrateScreen = false;
        break;
      case 17: Wr<std::uint32_t>(item + 12, 6); break;
      default: break;  // 19: no instructions box; 6-9: the display offsets stay as they are
    }
    s.pc = static_cast<std::uint32_t>(s.gpr[31][0]);
    return;
  }
  if (pc == kHookVu1Start) {  // the EE starts VU1 at a0 (CMSAR1): run it now, like an MSCAL
    static std::uint64_t calls = 0;
    if (++calls <= 5 || calls % 10000 == 0)
      Log("vu1: started by the EE at %04X (call %llu, vblank %llu)", (A(s, 0) & 0xFFFF) * 8, static_cast<unsigned long long>(calls),
          static_cast<unsigned long long>(g_vblanks));
    RunVu1((A(s, 0) & 0xFFFF) * 8);
    s.pc = static_cast<std::uint32_t>(s.gpr[31][0]);
    return;
  }
  if (pc == kHookSifInitRpc || pc == 0x0028511C) {  // sceSifInitRpc(mode)
    Wr<std::uint32_t>(0x00327F7C, 1);
    LogOnce("sifinit", "io: sceSifInitRpc served by the runtime (no I/O processor to wait for)");
    Ret(s, 0);
  } else if (pc == kHookSifBindRpc) {  // sceSifBindRpc(client, server number, mode)
    const std::uint32_t client = A(s, 0);
    g_rpcServer[client] = A(s, 1);
    Wr<std::uint32_t>(client + 0x24, 0x00001000);  // "server" pointer: bound
    Log("io: RPC client %08X bound to server %08X", client, A(s, 1));
    Ret(s, 0);
  } else if (pc == kHookSifCallRpc) {  // sceSifCallRpc(client, function, mode, send, ssize, recv, rsize, end function, end arg)
    const std::uint32_t server = g_rpcServer[A(s, 0)], fn = A(s, 1), recv = A(s, 5), rsize = A(s, 6);
    ++g_rpcCalls;
    if (++g_rpcCount[(static_cast<std::uint64_t>(server) << 32) | fn] == 1)
      Log("io: first call of server %08X function %u (send %u bytes at %08X, receive %u at %08X) - no host service yet, zeros returned",
          server, fn, A(s, 4), A(s, 3), rsize, recv);
    if (g_rpcCount[(static_cast<std::uint64_t>(server) << 32) | fn] == 1 && A(s, 3) && A(s, 4) && InRam(A(s, 3), std::min<std::uint32_t>(A(s, 4), 96))) {
      char hex[400] = {};
      const std::uint32_t n = std::min<std::uint32_t>(A(s, 4), 96);
      for (std::uint32_t i = 0; i < n; ++i) snprintf(hex + i * 3, 4, "%02X ", g_ram[Phys(A(s, 3)) + i]);
      Log("io:   send data of server %08X function %u: %s", server, fn, hex);
    }
    if (server == 0x00012345 && g_rpcCount[(static_cast<std::uint64_t>(server) << 32) | fn] <= 3 && InRam(A(s, 3), 64)) {
      char hex[200] = {};
      for (int i = 0; i < 64; ++i) snprintf(hex + i * 3, 4, "%02X ", g_ram[Phys(A(s, 3)) + i]);
      Log("io:   streamer command #%llu: %s", static_cast<unsigned long long>(g_rpcCount[(static_cast<std::uint64_t>(server) << 32) | fn]), hex);
    }
    std::uint32_t padArgs[8] = {};  // the pad server answers in the buffer it was called with: read the arguments first
    if (server == 0x80000100 && A(s, 3) && InRam(A(s, 3), 32)) memcpy(padArgs, g_ram + Phys(A(s, 3)), 32);
    std::vector<std::uint32_t> mcSend;  // memory card command, copied before the reply buffer is cleared
    if (server == 0x80000400 && fn != 254 && A(s, 3) && A(s, 4) >= 32 && InRam(A(s, 3), A(s, 4))) {
      mcSend.resize((std::min<std::uint32_t>(A(s, 4), 0x1000) + 3) / 4);
      memcpy(mcSend.data(), g_ram + Phys(A(s, 3)), std::min<std::uint32_t>(A(s, 4), 0x1000));
    }
    if (recv && rsize && InRam(recv, rsize)) memset(g_ram + Phys(recv), 0, rsize);
    if (!mcSend.empty() && recv && rsize >= 4 && InRam(recv, rsize)) {
      stall::Scope cardHold(stall::Site::GameCard);
      const std::uint64_t cardT0 = __rdtsc();
      const bool served = mc::Service(fn, mcSend.data(), static_cast<std::uint32_t>(mcSend.size() * 4), reinterpret_cast<std::uint32_t*>(g_ram + Phys(recv)),
                                      rsize, g_ram, kNativeRamSize);
      cardHold.Stop();
      if (stall::g_on && g_qpcPerTsc > 0.0)
        mc::NoteCallTime(static_cast<double>(__rdtsc() - cardT0) * g_qpcPerTsc * 1000.0 / static_cast<double>(g_qpf.QuadPart), g_vblanks);
      if (served) {
        if (const std::string backup = mc::TakeBackupReport(); !backup.empty()) Log("%s", backup.c_str());
        LogCardChange(fn, mcSend, static_cast<std::int32_t>(Rd<std::uint32_t>(recv)));
        DefaultAutosave(fn, mcSend, static_cast<std::int32_t>(Rd<std::uint32_t>(recv)));
        AutosaveOverwrite(fn);
      }
      static int logged = 0;
      if (logged++ < 200) {
        const std::string name = mcSend.size() > 5 ? GuestString(A(s, 3) + 20, 64) : std::string();
        Log("mc: fn %02X %s -> %d%s%s", fn, served ? "served" : "UNKNOWN", static_cast<int>(Rd<std::uint32_t>(recv)), name.empty() ? "" : " ", name.c_str());
        if (fn == 1 && mcSend.size() >= 8)
          Log("mc:   GetInfo want f/free/type %u %u %u buffer %08X: type %u free %u formatted %u", mcSend[3], mcSend[4], mcSend[5], mcSend[7],
              Rd<std::uint32_t>(mcSend[7]), Rd<std::uint32_t>(mcSend[7] + 4), Rd<std::uint32_t>(mcSend[7] + 0x90));
      }
    }
    if (server == 0x80000100 && fn == 1) PadService(padArgs, recv, rsize);
    if (server == 0x80000400 && fn == 254 && recv && rsize >= 12 && InRam(recv, 12)) {
      // The game's file manager (0x0028DD40) checks the I/O side's version words: word 1 >= 522 and word 2 >= 526,
      // otherwise it prints an error and drops the server (every later open returns -100).
      static const std::uint32_t reply[3] = {0, 522, 526};
      memcpy(g_ram + Phys(recv), reply, sizeof reply);
    }
    if (server == 0x80000593 && recv && InRam(recv, 4)) {  // libcdvd system commands
      if (fn == 3) Wr<std::uint32_t>(recv, 0x14);          // sceCdGetDiskType: PS2 DVD
      else if (fn == 4) Wr<std::uint32_t>(recv, 0);        // sceCdGetError: none
      else if (fn == 34) Wr<std::uint32_t>(recv, 1);       // (unidentified command: success)
      else if (fn == 1 && rsize >= rtc::kReplyBytes && InRam(recv, rsize)) {  // sceCdReadClock: the arrest picture's date and time
        rtc::Time now = rtc::Fixed(g_vblanks);             // (recording and replay: never the PC's clock)
        if (!g_lockstep) {
          SYSTEMTIME st;
          GetLocalTime(&st);
          now = {st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond};
        }
        rtc::WriteReply(g_ram + Phys(recv), now);
        // USA edition: "September 28 2026" in place of "Sept 28 2026" (HP2_LONG_DATE=0: the game's own). Every other edition keeps
        // its format. Written here, just before the game formats the date it has asked for.
        static const bool longDate = [] { const char* v = std::getenv("HP2_LONG_DATE"); return !v || strcmp(v, "0") != 0; }();
        if (g_knownElf && longDate) rtc::WriteLongDateFormat(g_ram + rtc::kUsDateFormat, now.month, now.year);
      }
    }
    if (server == 0x80000597 && fn == 0 && A(s, 3) && InRam(A(s, 3), 300) && recv && InRam(recv, 4)) {  // sceCdSearchFile
      const std::uint32_t buffer = A(s, 3);
      const std::string path = GuestString(buffer + 36, 250);
      std::uint32_t lsn = 0, size = 0;
      const bool found = DiscFind(path, lsn, size);
      Log("io: sceCdSearchFile(\"%s\") -> %s (sector %u, %u bytes)", path.c_str(), found ? "found" : "NOT FOUND", lsn, size);
      if (found) {
        Wr<std::uint32_t>(buffer, lsn);
        Wr<std::uint32_t>(buffer + 4, size);
        std::string name = path.substr(path.find_last_of("\\/") + 1);
        if (const auto semi = name.find(';'); semi != std::string::npos) name.erase(semi);
        for (int i = 0; i < 16; ++i) g_ram[Phys(buffer) + 8 + i] = i < static_cast<int>(name.size()) && i < 15 ? static_cast<std::uint8_t>(name[i]) : 0;
        memset(g_ram + Phys(buffer) + 24, 0, 12);
      }
      Wr<std::uint32_t>(recv, found ? 1 : 0);
    }
    if (server == 0x80000595 && fn == 15 && A(s, 3) && InRam(A(s, 3), 788)) {  // sceCdReadChain: (sector, count, address) x n, ended by -1
      const std::uint32_t tags = A(s, 3);
      for (std::uint32_t i = 0; i < 64; ++i) {
        const std::uint32_t lsn = Rd<std::uint32_t>(tags + 12 * i), count = Rd<std::uint32_t>(tags + 12 * i + 4);
        const std::uint32_t address = Rd<std::uint32_t>(tags + 12 * i + 8) & ~1u;
        if (lsn == 0xFFFFFFFFu) break;
        if (static_cast<std::int32_t>(lsn) < 0 || !InRam(address, count * 2048) || !DiscRead(lsn * 2048ull, g_ram + Phys(address), count * 2048ull))
          Log("io: sceCdReadChain entry (sector %d, %u sectors, %08X) not served", static_cast<std::int32_t>(lsn), count, address);
        else {
          ++g_discReads;
          if (count) NoteDiscRead(lsn, g_ram + Phys(address));
        }
      }
    }
    if (server == 0x80000595 && fn == 1 && A(s, 4) >= 12 && InRam(A(s, 3), 12)) {  // sceCdRead(lsn, sectors, buffer, ...)
      const std::uint32_t lsn = Rd<std::uint32_t>(A(s, 3)), sectors = Rd<std::uint32_t>(A(s, 3) + 4), buf = Rd<std::uint32_t>(A(s, 3) + 8);
      if (InRam(buf, sectors * 2048) && DiscRead(lsn * 2048ull, g_ram + Phys(buf), sectors * 2048ull)) {
        ++g_discReads;
        if (sectors) NoteDiscRead(lsn, g_ram + Phys(buf));
      } else
        Log("io: sceCdRead(lsn %u, %u sectors, %08X) failed", lsn, sectors, buf);
    }
    if (server == 0x00012345 && fn == 0 && recv && rsize >= 0x120 && InRam(recv, rsize) && InRam(A(s, 3), 4096)) StreamerService(A(s, 3), recv);
    if (const std::uint32_t endfn = A(s, 7)) {  // asynchronous call: the I/O processor's answer runs the end function
      const std::uint32_t sp = static_cast<std::uint32_t>(s.gpr[29][0]);
      std::uint32_t endarg = 0;  // ninth argument: first stack word (the stack may be in the scratchpad)
      if ((sp >> 28) == 7) memcpy(&endarg, g_spr + (sp & 0x3FFC), 4);
      else if (InRam(sp, 4)) endarg = Rd<std::uint32_t>(sp);
      if (server == 0x80000400 && fn == 1) LogOnce("mcsp", "mc:   RPC caller stack %08X", sp);
      NativeState tmp = s;
      tmp.gpr[29][0] -= 0x80;
      CallGuest(tmp, endfn, endarg, 0);
      Vu0TakeOver(s);  // (tmp is about to go away: the caller keeps what the end function left in VU0)
      if (server == 0x80000400 && fn == 1) {
        static int logged = 0;
        if (logged++ < 6)
          Log("mc:   end function %08X(arg %08X): game variables type %u free %u format %u", endfn, endarg, Rd<std::uint32_t>(Rd<std::uint32_t>(0x0033C0E8)),
              Rd<std::uint32_t>(Rd<std::uint32_t>(0x0033C0EC)), Rd<std::uint32_t>(Rd<std::uint32_t>(0x0033C0F0)));
      }
    }
    Ret(s, 0);
  } else if (pc == kHookOpen) {  // sceOpen(path, flags)
    Ret(s, FileOpen(A(s, 0)));
  } else if (pc == kHookClose) {  // sceClose(fd)
    g_files.erase(static_cast<int>(A(s, 0)));
    Ret(s, 0);
  } else if (pc == kHookLseek) {  // sceLseek(fd, offset, whence)
    Ret(s, FileSeek(static_cast<int>(A(s, 0)), static_cast<std::int32_t>(A(s, 1)), static_cast<int>(A(s, 2))));
  } else if (pc == kHookRead) {  // sceRead(fd, buffer, size)
    Ret(s, FileRead(static_cast<int>(A(s, 0)), A(s, 1), A(s, 2)));
  } else {  // sceSifCheckStatRpc(client): never busy, calls complete at once
    Ret(s, 0);
  }
  s.pc = static_cast<std::uint32_t>(s.gpr[31][0]);
}

// ---- execution -----------------------------------------------------------------------
void Step(NativeState& s) {
  ++g_steps;
  const std::uint32_t pc = s.pc;
  // hooks first: a hooked function may still be in the package as an entry inside a neighbouring function
  for (std::uint32_t hook : kNativeHooks)
    if (pc == hook) {
      ++g_events;
      Hook(s);
      return;
    }
  if (void* code = FindCode(pc)) {
    s.cycle_quota = kSliceQuota;
    g_lastEntry = pc;
    if (g_profile) ++g_entryCount[pc];
    const std::uint64_t events = g_events;
    const std::uint64_t t0 = __rdtsc();
    reinterpret_cast<EeCode>(code)(reinterpret_cast<std::uint8_t*>(&s), g_ram, g_spr, &g_runtime);
    g_codeTicks += __rdtsc() - t0;  // (GS and VU1 work started by the code included)
#ifdef HP2_AUTOPILOT
    if (g_lockstep) g_vclock.Consume(static_cast<std::uint32_t>(std::max(0, kSliceQuota - s.cycle_quota)) + 16);  // (+16: no loop stands still)
#endif
    bool due = false;
    if (++g_sinceCheck >= 64) {
      g_sinceCheck = 0;  // a refresh interrupt is due: let the scheduler deliver it
      due = VblankDue();
    }
    if (s.pc == pc || s.cycle_quota <= 0 || g_resched || due) {  // also: a pass of a waiting loop, time slice used up
      // L1: a pass of a polling loop that changed nothing (idle::SpinDetector) -> the scheduler sleeps to the next event
      constexpr std::size_t kRegs = offsetof(NativeState, gpr);
      // (real time only: in turbo the loops spin as before, so a test run's game-time timeline stays as it was)
      const int spins = g_idleSleepOn && (g_turbo == 1.0 || g_lockstep) && s.pc == pc && !g_inHandler && g_current
                            ? g_spin.Pass(g_current, pc, reinterpret_cast<const std::uint8_t*>(&s) + kRegs, sizeof(NativeState) - kRegs, g_events == events)
                            : 0;
      if (spins >= kSpinPasses) {
        g_spinIdle = true;
        g_spinThread = g_current;
        g_spinEvents = g_events;
      } else if (g_fastStepOn && !g_resched && !due && g_current && !g_inHandler && g_current->status == kRun && g_pendingDmac.empty() &&
                 !(g_intcPending & g_intcMask) && !VblankDue()) {
        // L8: nothing for the scheduler to do (no refresh due, no interrupt pending, no other thread of this or a higher
        // priority ready): the thread goes on without the two fiber switches and the scheduler's pass
        bool other = false;
        for (const Thread* t : g_threads)
          if (t != g_current && t->used && t->status == kReady && t->priority <= g_current->priority) {
            other = true;
            break;
          }
        if (!other) {
          ++g_fastSteps;
          return;
        }
      }
      ++g_slowSteps;
      g_resched = false;
      GiveUp();
    }
    return;
  }
  const auto place = [&] {
    return crashlog::GuestPlace([](std::uint32_t a) { return Rd<std::uint32_t>(a); }, pc, static_cast<std::uint32_t>(s.gpr[31][0]),
                                static_cast<std::uint32_t>(s.gpr[29][0]), kNativeRamSize);
  };
  if (!InRam(pc)) {
    Stop("execution outside memory %s", place().c_str());
    return;
  }
  const std::uint32_t raw = Rd<std::uint32_t>(pc);
  if ((raw & 0xFC00003F) == 0x0000000C) {
    Syscall(s);
    return;
  }
  if (g_knownElf && pc == 0x00250AB0) {  // the "break" its assert routine ends in
    Stop("the game stopped on one of its own checks %s", place().c_str());
    return;
  }
  Stop("no native code %s: %s  (the translator does not cover this instruction yet)", place().c_str(),
       r5900::disassemble(pc, raw).c_str());
}

// The game expects the console's floating-point mode: round toward zero, denormals flushed (MXCSR 0x6000|0x8000|0x0040).
// MXCSR is per fiber and a new fiber starts in the Windows default (0x1F80), so every fiber sets it itself.
void SetGuestFpMode() { _mm_setcsr((_mm_getcsr() & ~0x6000u) | 0x6000u | 0x8040u); }

void CALLBACK ThreadFiber(void* param) {
  Thread* t = static_cast<Thread*>(param);
  crashlog::PrepareStack();
  const unsigned before = _mm_getcsr();
  SetGuestFpMode();
  Log("fp mode: fiber %p mxcsr %08X -> %08X", static_cast<void*>(t), before, _mm_getcsr());
  for (;;) {
    while (t->s.pc != kReturn && !g_stop) Step(t->s);
    t->status = kDormant;  // returned from its entry function
    SwitchToFiber(g_mainFiber);
  }
}

// --check-package (the launcher): does hp2code.dll belong to this runtime and to the executable on the disc? Writes no log.
// 0 yes; 5 the package or the executable is missing; 6 the package is from another version or another executable.
// 7 the package was built for a higher CPU level than this PC has (the launcher's Prepare rebuilds it for this PC).
constexpr int kExitCpuTooOld = 7;

// The CPU gate: the package's cpu level against this PC's (hp2/cpu_level.h). True and `message` set when the PC is below it.
bool CpuBelowPackage(const Hp2CodeTable* table, std::string& message) {
  const std::string cpu(table->cpu, strnlen(table->cpu, sizeof table->cpu));
  const cpulevel::Level host = cpulevel::HostLevel();
  if (cpulevel::HostCanRun(host, cpulevel::ParseLevel(cpu))) return false;
  message = cpulevel::GateMessage(cpu, host);
  return true;
}

// A crash ends the process as before (crash_log.h); the log first gets what happened and where the game was.
void CrashState(char* out, std::size_t size) {
  const Thread* t = g_current;
  snprintf(out, size, "game thread %d, last entered %08X, return address %08X, refresh %llu", t ? t->id : 0, g_lastEntry,
           t ? static_cast<std::uint32_t>(t->s.gpr[31][0]) : 0, static_cast<unsigned long long>(g_vblanks));
}
void CrashWrite(const char* line) {
  fprintf(stderr, "%s\n", line);
  if (g_log) {
    fprintf(g_log, "%s\n", line);
    fflush(g_log);
  }
}

int CheckPackage(const fs::path& rom, const fs::path& dll) {
  if (!fs::exists(dll) || !fs::exists(rom / L"SLUS_203.62")) return 5;
  HMODULE module = LoadLibraryW(dll.c_str());
  if (!module) return 6;
  const auto* table = reinterpret_cast<const Hp2CodeTable*>(GetProcAddress(module, kCodeTableSymbol));
  bool ok = table && table->magic == kCodeTableMagic && table->version == kCodeTableVersion &&
            table->layout_fingerprint == code_layout_fingerprint(native_code_layout());
  if (ok) {
    std::string message;
    if (CpuBelowPackage(table, message)) {
      fprintf(stderr, "%s\n", message.c_str());
      printf("package out of date\n");
      return kExitCpuTooOld;
    }
  }
  if (ok) {
    Sha256 h;
    h.update(read_whole_file(rom / L"SLUS_203.62", 64ull << 20));
    ok = memcmp(h.finish().data(), table->elf_sha256, 32) == 0;
  }
  printf("%s\n", ok ? "package ok" : "package out of date");
  return ok ? 0 : 6;
}

// The disc folder cannot be used: say so in a window (disc_message.h), with the folder and the check's own reason.
void TellDiscProblem(const fs::path& rom, const char* reason, double seconds) {
  if (!discmessage::Show(std::getenv("HP2_NO_MESSAGEBOX"), std::getenv("HP2_NO_ACTIVATE"), seconds, g_untilVblank)) return;
  ui::Load();  // (read only: the player's language)
  std::wstring why = hp2::from_utf8(reason).wstring();
  if (why.size() > 600) why = why.substr(0, 600) + L"...";
  const std::wstring text = std::wstring(i18n::T(discmessage::kText)) + L"\n\n" + rom.wstring() + L"\n\n" + why;
  MessageBoxW(nullptr, text.c_str(), L"Need for Speed Hot Pursuit 2", MB_OK | MB_ICONERROR | MB_SETFOREGROUND);
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
  appid::SetProcessId(appid::kGame);  // before any window: taskbar grouping / pinned shortcut match (installer/hp2.iss)
  try {
    fs::path exe_dir;
    {
      std::wstring buffer(32768, L'\0');
      buffer.resize(GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size())));
      exe_dir = fs::path(buffer).parent_path();
    }
    if (argc >= 2 && std::wstring(argv[1]) == L"--prebuild-textures") {  // the prepared texture cache (ADR 0024); no game, no log
      const wchar_t* dir = _wgetenv(L"HP2_TEX_DIR");
      return texcache::RunCli(argc, argv, 2, dir && *dir ? fs::path(dir) : userdata::Textures());
    }
    fs::path romCli, codeCli;  // --rom / --code; without them the disc and the package are looked for (gamepaths::ResolveDisc / ResolveCode)
    double seconds = 0;
    bool checkOnly = false;
    for (int i = 1; i < argc; ++i) {
      const std::wstring a = argv[i];
      if (a == L"--check-package") checkOnly = true;
      else if (a == L"--rom" && i + 1 < argc) romCli = argv[++i];
      else if (a == L"--code" && i + 1 < argc) codeCli = argv[++i];
      else if (a == L"--seconds" && i + 1 < argc) seconds = _wtof(argv[++i]);
      else if (a == L"--until" && i + 1 < argc) g_untilVblank = static_cast<std::uint64_t>(_wtof(argv[++i]) * 60000.0 / 1001.0);
      else if (a == L"--verbose") g_verbose = true;
      else {
        printf("nfshp2 [--rom <folder>] [--code <hp2code.dll>] [--seconds <real s>] [--until <game s>] [--check-package]\n");
        return 2;
      }
    }
    // the disc: --rom, [game] disc of hp2native.ini, <data>\disc, <exe>\..\rom; the package: --code, <exe dir>, <data> (game_paths.h)
    const gamepaths::DiscChoice discChoice = [&] {
      wchar_t value[4096] = {};
      GetPrivateProfileStringW(L"game", L"disc", L"", value, 4096, userdata::IniPath().c_str());
      return gamepaths::ResolveDisc(romCli, value, userdata::Root(), exe_dir, [](const fs::path& p) {
        std::error_code ec;
        return fs::is_directory(p, ec) && fs::exists(p / L"SLUS_203.62", ec);
      });
    }();
    const gamepaths::CodeChoice codeChoice = gamepaths::ResolveCode(codeCli, exe_dir, userdata::Root(), [](const fs::path& p) {
      std::error_code ec;
      return fs::exists(p, ec);
    });
    const fs::path rom = discChoice.path, dll = codeChoice.path;
    if (checkOnly) return CheckPackage(rom, dll);
    // one game per data folder (instance_lock.h): taken before anything in it is written (log rotation, settings, migration,
    // the card and its backups) and held until the process ends
    static instance::DataLock dataLock;
    if (!dataLock.Take(userdata::Root())) {
      fprintf(stderr, "another copy of the game is using this data folder: %s\n", to_utf8(userdata::Root()).c_str());
      if (!std::getenv("HP2_NO_MESSAGEBOX")) {
        ui::Load();  // (read only: the player's language)
        const std::wstring text = std::wstring(i18n::T(instance::kDataInUseText)) +
                                  L"\n\n" + userdata::Root().wstring();
        MessageBoxW(nullptr, text.c_str(), L"Need for Speed Hot Pursuit 2", MB_OK | MB_ICONWARNING | MB_SETFOREGROUND);
      }
      return instance::kExitDataInUse;
    }
    // the log is named after the executable (a test copy does not overwrite the log of a game being played)
    {
      wchar_t self[MAX_PATH] = {};
      GetModuleFileNameW(nullptr, self, MAX_PATH);
      const std::wstring stem = std::filesystem::path(self).stem().wstring();
      std::error_code dataEc;
      fs::create_directories(userdata::Root(), dataEc);  // the player's data root (userdata.h): logs, settings, saves, screenshots, textures
      const fs::path logFile = userdata::Root() / gamepaths::LogFileName(stem), stutterFile = userdata::Root() / gamepaths::StutterFileName(stem);
      crashlog::KeepPreviousLog(logFile);  // the log of a run that crashed survives the next start
      crashlog::KeepPreviousLog(stutterFile);
      g_log = _wfopen(logFile.c_str(), L"w");
      g_stutter = _wfopen(stutterFile.c_str(), L"w");
      // P7: the stutter recorder also drives dynamic resolution and the frame times, so it runs when its file cannot be written
      const bool noStutterFile = !g_stutter;
      if (noStutterFile) g_stutter = _wfopen(L"NUL", L"w");
      if (g_verbose || std::getenv("HP2_LOG_UNCAPPED")) g_logLimit.limit = SIZE_MAX;
      crashlog::Install(&CrashWrite, &CrashState);
#ifdef HP2_AUTOPILOT
      g_gsWatcher.Start();
#endif
      if (noStutterFile) Log("stutter log: cannot be written; frame timing and automatic resolution go on without it");
    }
    {
      const wchar_t* profile = _wgetenv(L"USERPROFILE");
      g_logRoots = {{to_utf8(userdata::Root()), "<data>"}, {to_utf8(rom), "<disc>"}, {to_utf8(exe_dir), "<exe>"},
                    {to_utf8(dll.parent_path()), "<code>"}, {to_utf8(profile ? fs::path(profile) : fs::path()), "<profile>"}};
    }
    Log("nfshp2 " HP2_VERSION " - native runtime, no emulator code.");
    {
      static const char* const kDiscFrom[] = {"--rom", "hp2native.ini [game] disc", "<data>\\disc", "<exe>\\..\\rom"};
      static const char* const kCodeFrom[] = {"--code", "<exe dir>", "<data>"};
      Log("Disc folder: %s (%s)", to_utf8(rom).c_str(), kDiscFrom[static_cast<int>(discChoice.source)]);
      Log("Code package: %s (%s)", to_utf8(dll).c_str(), kCodeFrom[static_cast<int>(codeChoice.source)]);
    }
    {  // before anything writes hp2native.ini (the first-run block below): a file that exists is never taken over later
      std::string migration;
      userdata::MigrateFirstRun(migration);  // an installed build copies the old folder's saves and settings once (never moves them)
      for (std::size_t from = 0, to; (to = migration.find(char(10), from)) != std::string::npos; from = to + 1) Log("%s", migration.substr(from, to - from).c_str());
    }
    {  // first run without a launcher (no settings in hp2native.ini): the hardware's recommended preset, not the heavy defaults (first_run.h)
      const std::wstring ini = userdata::IniPath().wstring();
      wchar_t keys[64] = {};
      const bool hasSettings = GetPrivateProfileStringW(L"graphics", nullptr, L"", keys, 64, ini.c_str()) > 0;
      hw::HwProfile profile;  // the graphics card the game will draw on, the screen, cores and RAM
      if (!hasSettings) {
        gpuadapter::Card card;
        if (gpuadapter::Read(card)) {
          if (const char* fake = std::getenv("HP2_FAKE_FL")) card.level = std::atoi(fake);  // (as gfx::Device)
          gpuadapter::Apply(card, profile);
          Log("First run: graphics card %s, %llu MB of its own memory, Direct3D %d.%d", to_utf8(fs::path(card.name)).c_str(),
              static_cast<unsigned long long>(card.dedicated >> 20), card.level / 10, card.level % 10);
        }
      }
      profile.screenH = GetSystemMetrics(SM_CYSCREEN);
      profile.physicalCores = hw::PhysicalCores();
      profile.ramBytes = hw::InstalledRam();
      const firstrun::Plan plan = firstrun::Decide(hasSettings, profile);
      if (plan.apply) {
        ui::Settings s = ui::Load();
        s.resolution = plan.resolution;  // automatic, capped by this hardware (auto_scale.h)
        ui::SetAutoHardware(profile);
        if (plan.wholePreset) {
          s.frameRate = plan.values.frameRate;
          s.antialias = plan.values.antialias;
          s.aniso = plan.values.aniso;
          s.sharpen = plan.values.sharpen;
        }
        ui::Save(s);
        if (plan.wholePreset) {
          WritePrivateProfileStringW(L"textures", L"replace", plan.values.pack ? L"1" : L"0", ini.c_str());
          WritePrivateProfileStringW(L"textures", L"mip_skip", std::to_wstring(plan.values.mipSkip).c_str(), ini.c_str());
          if (plan.values.hdVramMb >= 0) WritePrivateProfileStringW(L"memory", L"hd_vram_mb", std::to_wstring(plan.values.hdVramMb).c_str(), ini.c_str());
          if (plan.values.ramCacheMb >= 0) WritePrivateProfileStringW(L"memory", L"ram_cache_mb", std::to_wstring(plan.values.ramCacheMb).c_str(), ini.c_str());
        }
        Log("First run (no settings in hp2native.ini): recommended preset %d applied%s", static_cast<int>(plan.preset), plan.wholePreset ? "" : " (resolution only)");
      }
      // Automatic resolution: the number in the file is refreshed for this screen before the texture pack reads it (mip skip).
      if (ui::LoadResolution(L"graphics", ini, ui::Settings{}.resolution) == autoscale::kIndex) {
        ui::Settings s = ui::Load();  // (the saved monitor)
        s.resolution = autoscale::kIndex;
        ui::SaveResolution(s, L"graphics", ini);
        Log("Internal resolution: automatic, %dx", ui::ResolutionScale(s));
      }
    }
    t_gameThread = true;
    hw::NameThread(L"game");  // (the thread that runs the translated code and the kernel; fibers share it)
    const hw::ProcessHygiene hygiene;  // above-normal priority, no EcoQoS, 1 ms timer resolution until wmain returns (HP2_NO_HYGIENE=1: off)
    Log("Process: %s; %u physical core(s), %u logical CPU(s), %llu MB RAM (texture caches %llu + %llu MB)",
        hygiene.Applied() ? "above-normal priority, EcoQoS off, 1 ms timer" : "hygiene off (HP2_NO_HYGIENE)", hw::PhysicalCores(), hw::LogicalCpus(),
        static_cast<unsigned long long>(hw::InstalledRam() >> 20), static_cast<unsigned long long>(hw::RamCacheBudgets(hw::InstalledRam()).texCache >> 20),
        static_cast<unsigned long long>(hw::RamCacheBudgets(hw::InstalledRam()).content >> 20));

    // ---- the game's executable, from the user's ROM folder ----
    Bytes file;
    try {
      file = read_whole_file(rom / L"SLUS_203.62", 64ull << 20);
    } catch (const std::exception& e) {
      TellDiscProblem(rom, e.what(), seconds);
      throw;
    }
    const ElfImage elf = ElfImage::parse(file);
    g_ram = static_cast<std::uint8_t*>(VirtualAlloc(nullptr, kNativeRamSize + 0x10000, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
    g_spr = static_cast<std::uint8_t*>(VirtualAlloc(nullptr, 0x10000, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
    if (!g_ram || !g_spr) fail("cannot allocate the game's memory");
    gpu::SetGuestRam(g_ram, kNativeRamSize);
    for (const ElfSegment& seg : elf.segments())
      if (seg.loadable() && seg.filesz) memcpy(g_ram + Phys(seg.vaddr), elf.file().data() + seg.offset, seg.filesz);
    Log("Executable loaded: %s (entry %08X)", to_utf8(rom / L"SLUS_203.62").c_str(), elf.entry());
    {  // self-identification: the patches and the fixed-address features are for one executable only (hp2/patch_guard.h)
      Sha256 idh;
      idh.update(file);
      g_knownElf = Sha256::hex(idh.finish()) == hp2::patches::kKnownElfSha256Hex;
      if (g_knownElf) Log("Executable identified: SLUS_203.62 (NTSC-U v1.00)");
      else Log("Executable NOT identified as SLUS_203.62 NTSC-U v1.00: all runtime patches, 16:9, screen detection and pad gating are off");
    }
    ValidateDataPatches();
    PatchSpeedUnits();
    {
      std::string error;
      gs::SetInterruptCallback(&RaiseGsInterrupt);
      g_disc = hp2::VirtualDisc::Open(rom.wstring(), error);
      if (!g_disc) {
        Log("error: cannot open the disc: %s", error.c_str());  // (before the window: the log has it while it is open)
        TellDiscProblem(rom, error.c_str(), seconds);
        fail("cannot open the disc from the ROM folder: {}", error);
      }
      Log("Disc: %s", g_disc->Description().c_str());
      IndexDiscNames();
      {  // memory card: <data root>\saves\mc0 (userdata.h; the executable's folder when portable)
        Log("Data root: %s%s", to_utf8(userdata::Root()).c_str(), userdata::Root() == userdata::ExeDir() ? " (portable)" : "");
        const std::filesystem::path saves = userdata::Saves();
        mc::SetRoot(saves);
        Log("Memory card: %s", to_utf8(saves / L"mc0").c_str());
      }
      if (const char* t = std::getenv("HP2_TURBO")) {  // tests: faster than real time (silent)
        g_turboMax = std::string(t) == "max";
        g_turbo = g_turboMax ? 8.0 : std::max(1.0, atof(t));
        if (const char* u = std::getenv("HP2_TURBO_UNTIL"))  // game seconds, or "menu" (the main menu's arrival)
          g_turboUntil = std::string(u) == "menu" ? ~0ull : static_cast<std::uint64_t>(atof(u) * 60000.0 / 1001.0);
        Log("Turbo: refreshes x%.0f%s (no audio)", g_turbo, g_turboMax ? " and as soon as the game waits" : "");
      }
      if (!std::getenv("HP2_MUTE") && g_turbo == 1.0) StartAudio();
    }

    // ---- the translated code ----
    HMODULE module = LoadLibraryW(dll.c_str());
    if (!module) fail("cannot load the code package '{}' (error {})", to_utf8(dll), GetLastError());
    g_table = reinterpret_cast<const Hp2CodeTable*>(GetProcAddress(module, kCodeTableSymbol));
    if (!g_table || g_table->magic != kCodeTableMagic || g_table->version != kCodeTableVersion)
      fail("'{}' is not a code package of this version", to_utf8(dll));
    if (g_table->layout_fingerprint != code_layout_fingerprint(native_code_layout()))
      fail("the code package was not built for the native runtime (hp2recomp package)");
    if (std::string message; CpuBelowPackage(g_table, message)) {  // before any translated code runs: an AVX2 build on a CPU without it would fault
      Log("error: %s", message.c_str());
      fprintf(stderr, "%s\n", message.c_str());
      if (!std::getenv("HP2_NO_MESSAGEBOX")) {
        const std::wstring text(message.begin(), message.end());
        MessageBoxW(nullptr, text.c_str(), L"Need for Speed Hot Pursuit 2", MB_OK | MB_ICONERROR | MB_SETFOREGROUND);
      }
      audio::Shutdown();
      if (g_log) fclose(g_log);
      return kExitCpuTooOld;
    }
    for (std::uint32_t hook : kNativeHooks)
      if (FindCode(hook)) Log("hook %08X also has translated code in the package (the runtime's version is used)", hook);    {
      Sha256 h;
      h.update(file);
      const auto digest = h.finish();
      if (memcmp(digest.data(), g_table->elf_sha256, 32) != 0) fail("the code package was made from a different executable");
    }
    Log("Code package: %u functions, %u entry places, compiled for %s", g_table->function_count, g_table->entry_count,
        g_table->cpu);

    // ---- run ----
#ifdef HP2_AUTOPILOT
    g_lockstep = replay::Start(TestHost());  // (HP2_RECORD / HP2_REPLAY)
    if (g_lockstep) {
      g_vvoices = std::make_unique<replay::Voices>();
      // the sun test reads depth back from the GPU: the newest finished copy (a frame or two old, by the GPU's speed)
      // reaches guest memory; here the game waits for this frame's
      _putenv_s("HP2_DEPTH_READ_WAIT", "1");
    }
#endif
    SetGuestFpMode();
    Log("fp mode: host thread mxcsr %08X", _mm_getcsr());
    QueryPerformanceFrequency(&g_qpf);
    QueryPerformanceCounter(&g_nextVblank);
    LARGE_INTEGER start = g_nextVblank;
    g_mainFiber = ConvertThreadToFiber(nullptr);
    crashlog::PrepareStack();
    if (std::getenv("HP2_SAMPLE")) StartSampler();
    if (std::getenv("HP2_GS_FILLTEST")) {  // development: GS fill rate, then exit (no game)
      gs::Reset();
      for (int round = 0; round < 2; ++round)  // (the first round warms up)
        Log("fill test%s: flat %.0f, bilinear %.0f, bilinear + blend %.0f million pixels/s", round ? "" : " (warm-up)",
            gs::FillTest(60, false, false), gs::FillTest(60, true, false), gs::FillTest(60, true, true));
      gs::Shutdown();
      audio::Shutdown();
      if (g_log) fclose(g_log);
      return 0;
    }
    g_threads.push_back(new Thread());  // id 0 unused
    g_threads.push_back(new Thread());
    Thread& main_thread = *g_threads[1];
    main_thread.id = 1;
    main_thread.used = true;
    main_thread.status = kReady;
    main_thread.priority = 1;
    main_thread.s.pc = elf.entry();
    main_thread.s.gpr[31][0] = kReturn;
    main_thread.fiber = CreateFiber(1 << 20, &ThreadFiber, &main_thread);

    // Watchdog: if the game code does not come back to the runtime in time, say where it is and end.
    static double watchdog_seconds = seconds;
    if (seconds > 0)
      CreateThread(nullptr, 0, [](void*) -> DWORD {
        Sleep(static_cast<DWORD>((watchdog_seconds + 3) * 1000));
        const Thread* t = g_current;
        Log("---");
        Log("Stopped by the watchdog: game code did not return to the runtime. Thread %d, last entered at %08X, "
            "return address %08X, stack %08X; %llu refreshes, %llu entries, %llu kernel calls",
            t ? t->id : 0, g_lastEntry, t ? static_cast<std::uint32_t>(t->s.gpr[31][0]) : 0,
            t ? static_cast<std::uint32_t>(t->s.gpr[29][0]) : 0, static_cast<unsigned long long>(g_vblanks),
            static_cast<unsigned long long>(g_steps), static_cast<unsigned long long>(g_syscalls));
        ExitProcess(4);
      }, nullptr, 0, nullptr);

    std::size_t rotate = 0;
    while (!g_stop) {
      DeliverInterrupts();
      Thread* best = nullptr;
      for (std::size_t k = 0; k < g_threads.size(); ++k) {
        Thread* t = g_threads[(rotate + k) % g_threads.size()];
        if (t->used && t->status == kReady && (!best || t->priority < best->priority)) best = t;
      }
      if (!best) {
        if (std::none_of(g_threads.begin(), g_threads.end(), [](Thread* t) { return t->used && t->status != kDormant; })) {
          Stop("every game thread has ended");
          break;
        }
#ifdef HP2_AUTOPILOT
        if (g_lockstep) g_vclock.Idle(g_vblanks);  // nothing to run: the guest's time is the next refresh
        else
#endif
        if (g_turboMax) g_nextVblank.QuadPart = 0;  // tests: nothing to run, the next refresh is due now
        else if (g_idleSleepOn) WaitUntilQpc(g_nextVblank.QuadPart);  // all threads wait: until the next refresh (the only timed event)
        else {
          LARGE_INTEGER a, b;
          QueryPerformanceCounter(&a);
          Sleep(1);
          QueryPerformanceCounter(&b);
          g_idleTicks += static_cast<std::uint64_t>(b.QuadPart - a.QuadPart);
        }
      } else if (g_spinIdle && best == g_spinThread && g_events == g_spinEvents &&
                 std::none_of(g_threads.begin(), g_threads.end(), [best](const Thread* t) { return t != best && t->used && t->status == kReady; })) {
        // L1: the only ready thread polls memory nothing but an interrupt can change, and none came since: as if it waited
        // (then it runs again: woken early, it spins out the last margin before the refresh as before)
        g_spinIdle = false;
#ifdef HP2_AUTOPILOT
        if (g_lockstep) {
          g_vclock.Idle(g_vblanks);
          continue;
        }
#endif
        WaitUntilQpc(g_nextVblank.QuadPart);
        continue;
      } else {
        g_spinIdle = false;
        rotate = static_cast<std::size_t>(best->id) + 1;
        g_current = best;
        best->status = kRun;
        Vu0TakeOver(best->s);
        SwitchToFiber(best->fiber);
        if (best->status == kRun) best->status = kReady;
        g_current = nullptr;
      }
      if (seconds > 0 && (NowQpc() - start.QuadPart) > seconds * g_qpf.QuadPart) Stop("time limit of the run (%.0f s) reached", seconds);
    }

    LARGE_INTEGER end;
    QueryPerformanceCounter(&end);
#ifdef HP2_AUTOPILOT
    const int replayExit = replay::Finish(TestHost());  // 0, or why a replay did not pass (autopilot/replay.h)
#endif
    if (const std::string line = g_race.Finish(g_vblanks, gs::GetStats().flips); !line.empty()) Log("%s", line.c_str());
    Log("---");
    Log("Stopped: %s", g_stopReason.c_str());
    Log("Ran %.1f s: %llu refreshes, %llu entries into native game code, %llu kernel calls, %llu I/O calls",
        static_cast<double>(end.QuadPart - start.QuadPart) / g_qpf.QuadPart, static_cast<unsigned long long>(g_vblanks),
        static_cast<unsigned long long>(g_steps), static_cast<unsigned long long>(g_syscalls),
        static_cast<unsigned long long>(g_rpcCalls));
    ReportSamples();
    if (std::getenv("HP2_LOG_WAITS")) Log("%s", gs::WaitNotes().c_str());
    {
      std::vector<std::pair<std::uint64_t, std::uint32_t>> top;
      for (const auto& [pc, n] : g_entryCount) top.emplace_back(n, pc);
      std::sort(top.rbegin(), top.rend());
      if (FILE* f = fopen(".cache/native/entries.txt", "w")) {  // every entry place, for comparisons with the reference traces
        for (const auto& [n, pc] : top) fprintf(f, "%08X\t%llu\n", pc, static_cast<unsigned long long>(n));
        fclose(f);
      }
      if (!g_funcOrder.empty())
        if (FILE* f = fopen(".cache/native/functions.txt", "w")) {  // functions in order of first entry, with entry counts
          for (std::uint32_t fn : g_funcOrder) fprintf(f, "%08X\t%llu\n", fn, static_cast<unsigned long long>(g_funcCount[fn]));
          fclose(f);
        }
      Log("  distinct entry places: %zu; most entered:", top.size());
      for (std::size_t i = 0; i < top.size() && i < 24; ++i)
        Log("    %08X: %llu", top[i].second, static_cast<unsigned long long>(top[i].first));
    }
    Log("  VIF1: %llu codes, %llu interrupts requested, %llu VU1 starts (not run), mark %04X; INTC stat %04X mask %04X pending %04X; disc reads %llu",
        static_cast<unsigned long long>(g_vifCodes), static_cast<unsigned long long>(g_vifInterrupts),
        static_cast<unsigned long long>(g_vifStarts), g_vifMark, g_intcStat, g_intcMask, g_intcPending,
        static_cast<unsigned long long>(g_discReads));
    Log("  VIF1: %llu commands continued across DMA transfers, %zu bytes still waiting", static_cast<unsigned long long>(g_vifCarried), g_vifCarry.size());
    Log("  VU1: %llu runs, %llu translated calls, %llu without translated microcode, %llu XGKICKs", static_cast<unsigned long long>(g_vuRuns),
        static_cast<unsigned long long>(g_vuCalls), static_cast<unsigned long long>(g_vuMissing), static_cast<unsigned long long>(g_xgkicks));
    gs::DumpFrame(".cache/native/frame.bmp");
    {
      const std::string trace = gs::CsrTraceText();
      Log("GS event registers, last activity (F FINISH written, W CSR write, R CSR read, M IMR):");
      for (std::size_t p = 0; p < trace.size();) {
        const std::size_t e = trace.find('\n', p);
        Log("%s", trace.substr(p, e - p).c_str());
        p = e + 1;
      }
    }
    audio::Shutdown();
    if (std::getenv("HP2_DUMP_RAM")) {  // diagnostic: EE RAM at the end of the run, same layout as the reference launcher's ee-ram.bin
      if (FILE* f = nullptr; fopen_s(&f, ".cache/native/ee-ram.bin", "wb") == 0 && f) { fwrite(g_ram, 1, kNativeRamSize, f); fclose(f); }
    }
    { const gs::Stats& g = gs::GetStats(); Log("  GS: %llu frames shown, %llu triangles, %llu sprites, %llu pixels (%llu textured), %llu transfers (%llu bytes), %llu unsupported", static_cast<unsigned long long>(g.frames), static_cast<unsigned long long>(g.triangles), static_cast<unsigned long long>(g.sprites), static_cast<unsigned long long>(g.pixels), static_cast<unsigned long long>(g.textured), static_cast<unsigned long long>(g.transfers), static_cast<unsigned long long>(g.transferBytes), static_cast<unsigned long long>(g.unsupported)); }
    Log("  GIF: %llu tags, %llu image bytes, %llu PRIM writes, %llu vertices (%llu kicks)", static_cast<unsigned long long>(g_gifTags),
        static_cast<unsigned long long>(g_gifImageBytes), static_cast<unsigned long long>(g_gsPrims),
        static_cast<unsigned long long>(g_gsVertices), static_cast<unsigned long long>(g_gsKicks));
    for (std::uint32_t r = 0; r < 0x80; ++r)
      if (g_gsRegCount[r]) Log("    GS reg %02X: %llu writes, last %016llX", r, static_cast<unsigned long long>(g_gsRegCount[r]),
                               static_cast<unsigned long long>(g_gsReg[r]));
    for (const auto& [key, n] : g_rpcCount)
      Log("  rpc server %08X function %u: %llu calls", static_cast<std::uint32_t>(key >> 32), static_cast<std::uint32_t>(key),
          static_cast<unsigned long long>(n));
    for (std::size_t i = 1; i < g_threads.size(); ++i) {
      const Thread& t = *g_threads[i];
      if (t.used)
        Log("  thread %zu: status %d, priority %d, at %08X (called from %08X)%s", i, t.status, t.priority, t.s.pc,
            static_cast<std::uint32_t>(t.s.gpr[31][0]), t.wait_sema >= 0 ? " waiting for a semaphore" : t.sleeping ? " sleeping" : "");
      if (t.used && t.s.pc == 0x00245830) {  // the state loop: show what it is running (diagnostic)
        const std::uint32_t v1 = static_cast<std::uint32_t>(t.s.gpr[3][0]), a3 = static_cast<std::uint32_t>(t.s.gpr[7][0]);
        if (InRam(v1 + 24) && InRam(a3 + 384))
          Log("    loop: v1=%08X target=%08X obj=%08X state292=%u state376=%08X", v1, Rd<std::uint32_t>(v1 + 20), a3,
              Rd<std::uint32_t>(a3 + 292), Rd<std::uint32_t>(a3 + 376));
        if (InRam(a3 + 512)) {
          std::string d = "    obj words:";
          for (std::uint32_t o = 0; o < 400; o += 4) {
            const std::uint32_t w = Rd<std::uint32_t>(a3 + o);
            if (w) d += " +" + std::to_string(o) + "=" + [&] { char b[12]; snprintf(b, sizeof b, "%X", w); return std::string(b); }();
          }
          Log("%s", d.c_str());
          const std::uint32_t o2 = Rd<std::uint32_t>(a3 + 380);
          if (InRam(o2 + 1200)) Log("    obj380=%08X +1160=%08X +1168=%08X", o2, Rd<std::uint32_t>(o2 + 1160), Rd<std::uint32_t>(o2 + 1168));
        }
      }
    }
    {  // the last lines: how often the run met the cases still to be fixed, to compare before and after
      const gs::Stats& g = gs::GetStats();
      std::string kinds;
      for (std::uint32_t k = 0; k < g.depthFogKindCount; ++k) {
        char t[40];
        snprintf(t, sizeof t, "%s%04X/%llX", k ? " " : "", static_cast<std::uint32_t>(g.depthFogKinds[k] >> 32),
                 static_cast<unsigned long long>(g.depthFogKinds[k] & 0xFFFFFFFFull));
        kinds += t;
      }
      Log("counters: K2 unmasked UNPACK with STMASK set %llu of %llu; R5 depth-fog sprites skipped %llu, kinds (CLUT/ALPHA) %u%s [%s]; "
          "R6 HIGHLIGHT2 primitives %llu; N2 vertex-fogged primitives %llu",
          static_cast<unsigned long long>(g_vifUnmaskedWithMask), static_cast<unsigned long long>(g_vifUnpacks),
          static_cast<unsigned long long>(g.depthFogSprites), g.depthFogKindCount, g.depthFogKindCount == 8 ? "+" : "", kinds.c_str(),
          static_cast<unsigned long long>(g.highlight2Prims), static_cast<unsigned long long>(g.foggedPrims));
    }
    FrameStatsFinish();
    gs::Shutdown();
    if (g_log) fclose(g_log);
    if (g_deviceLostStop && !std::getenv("HP2_NO_MESSAGEBOX") && !std::getenv("HP2_NO_ACTIVATE"))  // (test runs keep the log line only)
      MessageBoxW(nullptr, i18n::T(L"The graphics device was lost (the driver stopped or was reset), so the game has closed. The reason is in the game's log."),
                  i18n::T(L"Need for Speed: Hot Pursuit 2 - graphics"), MB_OK | MB_ICONERROR | MB_SETFOREGROUND);
#ifdef HP2_AUTOPILOT
    return replayExit;
#else
    return 0;
#endif
  } catch (const std::exception& e) {
    Log("error: %s", e.what());
    gs::Shutdown();
    return 3;
  }
}
