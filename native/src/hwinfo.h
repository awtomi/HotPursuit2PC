// Hardware facts and the thread registry (low-end plan, docs/research/2026-11-29-opus/lowend-plan.md).
// The thread registry names the process's threads (visible in profilers and debuggers) and reports their CPU time, so the
// stutter log can say which thread burns a core. Shared by the game and the launcher.
#pragma once
#include <cstdint>
#include <string>

namespace hw {

// Names the calling thread (SetThreadDescription, Windows 10 1607+) and registers it for ThreadCpuReport. `name` must be a
// literal or live for the rest of the process. Several threads may share a name (band workers): they are summed.
void NameThread(const wchar_t* name);

// Physical cores usable by this process (GetLogicalProcessorInformationEx, honouring the process affinity), logical CPUs in the
// process's groups/affinity, and installed RAM in bytes. Cached after the first call. HP2_CORES_LOGICAL=1: PhysicalCores()
// answers with the logical count (the behaviour before the low-end work).
unsigned PhysicalCores();
unsigned LogicalCpus();
std::uint64_t InstalledRam();

// L6, process hygiene for the game: ABOVE_NORMAL priority class, EcoQoS / power throttling and the "ignore timer resolution"
// throttling switched off for the process (Windows 11 may otherwise run it on the efficiency cores or stretch Sleep(1) on a
// laptop on battery or with the window in the background), and a 1 ms system timer resolution (timeBeginPeriod) for as long
// as the object lives (timeEndPeriod in the destructor). HP2_NO_HYGIENE=1: none of it (the behaviour before).
class ProcessHygiene {
 public:
  ProcessHygiene();
  ~ProcessHygiene();
  ProcessHygiene(const ProcessHygiene&) = delete;
  ProcessHygiene& operator=(const ProcessHygiene&) = delete;
  bool Applied() const { return m_applied; }

 private:
  bool m_applied = false, m_timer = false;
};

// "game 94%, gs 31%, window 5%, ..." CPU time of each registered thread since the previous call, in percent of one core
// (CPU cycles of the thread over the time-stamp counter's cycles between the calls); "process N%" is the whole process. Empty on
// the first call.
std::string ThreadCpuReport();
// CPU cycles used so far by the first thread registered under `name` (0: none). Any thread.
std::uint64_t ThreadCycles(const wchar_t* name);

}  // namespace hw
