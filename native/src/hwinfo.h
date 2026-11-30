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

// "game 94%, gs 31%, window 5%, ..." CPU time of each registered thread since the previous call, in percent of one core
// (user + kernel time over the wall-clock time between the calls); "process N%" is the whole process. Empty on the first call.
std::string ThreadCpuReport();

}  // namespace hw
